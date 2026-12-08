#!/usr/bin/env python3
"""Separate closed-loop study using measured stationary C velocity inverses.

The fixed reference-trained experiment remains tools/target_acquisition.py.
This study changes only the static inverse, using the same identification
grid and settle tests for every profile. It does not tune dynamic gains.
"""

from __future__ import annotations

import argparse
from bisect import bisect_left
from contextlib import ExitStack
from dataclasses import asdict
import csv
import json
import math
from pathlib import Path
import shutil
import statistics
import sys
import tempfile

sys.dont_write_bytecode = True
import target_acquisition as base


MAGNITUDES = tuple(n / 4 for n in range(33)) + tuple(float(n) for n in range(9, 36))
GRID = tuple(-a for a in reversed(MAGNITUDES[1:])) + MAGNITUDES
PROBES = (-900, -850, -512, -256, -128, -64, -32, -16, -8, -4,
          4, 8, 16, 32, 64, 128, 256, 512, 850, 900)
HOLD_US = 1536000
WINDOW_US = 256000
RAMP_RATE_DPS = 120.0
SETTLE_ABSOLUTE = 0.02
SETTLE_RELATIVE = 0.0001
ZERO_VELOCITY = 0.0001


class IdentifiedCurve:
    """Monotone directional lookup from measurements, with explicit saturation."""

    def __init__(self, samples):
        self.branches = {}
        for direction in (-1, 1):
            selected = sorted(
                (abs(row["roll_command_deg"]), direction * row["velocity_x"])
                for row in samples if row["roll_command_deg"] * direction <= 0)
            if not selected or selected[0][0] != 0:
                raise ValueError("stationary curve must include zero roll and both directions")
            points = []
            zero_angle = 0.0
            previous = 0.0
            positive_seen = False
            for magnitude, velocity in selected:
                if not math.isfinite(velocity) or velocity < -ZERO_VELOCITY:
                    raise ValueError("stationary velocity has an invalid sign or value")
                if velocity + ZERO_VELOCITY < previous:
                    raise ValueError("measured stationary curve is not monotone")
                angle = -direction * magnitude
                if velocity <= ZERO_VELOCITY:
                    if positive_seen:
                        raise ValueError("stationary curve returns to zero after motion")
                    zero_angle = angle
                else:
                    positive_seen = True
                    if velocity > previous + ZERO_VELOCITY:
                        points.append((velocity, angle))
                previous = velocity
            if not points:
                raise ValueError("stationary curve has no nonzero velocity branch")
            self.branches[direction] = [(0.0, zero_angle), *points]

    def inverse(self, velocity):
        if not math.isfinite(velocity):
            raise ValueError("requested velocity must be finite")
        if velocity == 0:
            return 0.0, False
        direction = 1 if velocity > 0 else -1
        points = self.branches[direction]
        magnitude = abs(velocity)
        if magnitude >= points[-1][0]:
            return points[-1][1], magnitude > points[-1][0] + SETTLE_ABSOLUTE
        index = bisect_left([point[0] for point in points], magnitude)
        low, high = points[index - 1], points[index]
        fraction = (magnitude - low[0]) / (high[0] - low[0])
        return low[1] + fraction * (high[1] - low[1]), False


class IdentifiedPolicy:
    def __init__(self, curve):
        self.curve = curve
        self.saturated_frames = 0
        self.moving_commands = 0

    def __call__(self, model, target, width, feedback):
        velocity = base.requested_velocity(model, target, width, feedback)
        angle, saturated = self.curve.inverse(velocity)
        self.saturated_frames += int(saturated)
        self.moving_commands += int(velocity != 0)
        return velocity, angle


def identify(runner, profile, output_dir, model=None):
    model = base.Model() if model is None else model
    model.validate()
    if HOLD_US % model.sample_us or WINDOW_US % model.report_us:
        raise ValueError("identification windows must align to acquisition/report ticks")
    root = Path(output_dir)
    root.mkdir(parents=True, exist_ok=True)
    input_path = root / f"{profile}.input.csv"
    output_path = root / f"{profile}.output.csv"
    samples, validation = [], []
    with ExitStack() as stack:
        replay = stack.enter_context(base.StreamReplay(runner, profile))
        if "velocity_x" not in replay.fields:
            raise RuntimeError("identified study requires the actual post-filter C velocity observer")
        raw_file = stack.enter_context(input_path.open("wb"))
        processed_file = stack.enter_context(output_path.open("wb"))
        raw_file.write(replay.input_header)
        processed_file.write(replay.output_header)
        index, roll = 0, 0.0

        def emit(phase, rate=0.0, commanded=None):
            row = base.sensor_row(model, index, roll, rate, 0, 0, phase,
                                  requested_roll=roll if commanded is None else commanded)
            observed, raw, processed = replay.exchange(row)
            raw_file.write(raw)
            processed_file.write(processed)
            if int(observed["accepted_buttons"]) or int(observed["cursor_y"]):
                raise RuntimeError("stationary identification emitted a button or Y movement")
            return observed

        for index in range(model.startup_us // model.sample_us + 1):
            observed = emit("startup")
        if not all(int(observed[field]) for field in ("neutral_valid", "bias_ready", "touch_valid")):
            raise RuntimeError(f"{profile} did not qualify after the fixed identification startup")

        def hold(target_angle, phase):
            nonlocal index, roll
            while roll != target_angle:
                maximum = RAMP_RATE_DPS * model.sample_us / 1000000
                difference = target_angle - roll
                next_roll = target_angle if abs(difference) <= maximum else roll + math.copysign(maximum, difference)
                rate = (next_roll - roll) * 1000000 / model.sample_us
                roll = next_roll
                index += 1
                emit(phase + "_ramp", rate, target_angle)
            previous, tail, pose = [], [], []
            for step in range(1, HOLD_US // model.sample_us + 1):
                index += 1
                observed = emit(phase + "_hold", commanded=target_angle)
                if not all(int(observed[field]) for field in ("neutral_valid", "bias_ready", "touch_valid")):
                    raise RuntimeError("identification lost readiness during a stationary hold")
                elapsed = step * model.sample_us
                if elapsed <= HOLD_US - 2 * WINDOW_US or not int(observed["generated"]):
                    continue
                velocity = float(observed["velocity_x"])
                if not math.isfinite(velocity):
                    raise RuntimeError("C velocity observer became non-finite")
                if elapsed > HOLD_US - WINDOW_US:
                    tail.append(velocity)
                    pose.append(float(observed["roll_deg"]))
                else:
                    previous.append(velocity)
            if not previous or not tail:
                raise RuntimeError("identification hold had no generated report samples")
            velocity = statistics.mean(tail)
            difference = abs(velocity - statistics.mean(previous))
            spread = max(tail) - min(tail)
            tolerance = SETTLE_ABSOLUTE + SETTLE_RELATIVE * abs(velocity)
            return {
                "roll_command_deg": target_angle, "velocity_x": velocity,
                "estimated_roll_deg": statistics.mean(pose),
                "pose_error_deg": statistics.mean(pose) - target_angle,
                "settle_mean_change": difference, "tail_velocity_range": spread,
                "settle_tolerance": tolerance, "tail_reports": len(tail),
                "settled": difference <= tolerance and spread <= tolerance,
            }

        for angle in GRID:
            samples.append(hold(angle, "calibration"))
        curve = IdentifiedCurve(samples)
        for requested in PROBES:
            angle, saturated = curve.inverse(requested)
            measurement = hold(angle, "validation")
            measurement.update({
                "requested_velocity": requested, "saturated": saturated,
                "velocity_error": measurement["velocity_x"] - requested,
            })
            validation.append(measurement)
    for name, rows in (("table", samples), ("validation", validation)):
        with (root / f"{profile}.{name}.csv").open("w", newline="") as destination:
            writer = csv.DictWriter(destination, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
    within_range = [row for row in validation if not row["saturated"]]
    report = {
        "profile": profile, "method": "stationary_actual_C_velocity",
        "all_settled": all(row["settled"] for row in [*samples, *validation]),
        "grid_degrees": GRID, "hold_us": HOLD_US, "tail_window_us": WINDOW_US,
        "ramp_rate_dps": RAMP_RATE_DPS,
        "settle_absolute_counts_per_s": SETTLE_ABSOLUTE,
        "settle_relative": SETTLE_RELATIVE,
        "max_positive_velocity": curve.branches[1][-1][0],
        "max_negative_velocity_magnitude": curve.branches[-1][-1][0],
        "max_unsaturated_validation_error": max(abs(row["velocity_error"]) for row in within_range),
        "max_unsaturated_relative_error": max(abs(row["velocity_error"] / row["requested_velocity"])
                                               for row in within_range),
        "saturated_validation_requests": [row["requested_velocity"] for row in validation if row["saturated"]],
        "samples": samples, "validation": validation,
        "files": {name: {"path": path.name, "sha256": base.sha256(path)} for name, path in
                  (("input", input_path), ("output", output_path),
                   ("table", root / f"{profile}.table.csv"),
                   ("validation", root / f"{profile}.validation.csv"))},
    }
    (root / f"{profile}.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    return curve, report


def plot_identification(output_dir, calibrations):
    import matplotlib
    matplotlib.use("Agg")
    matplotlib.rcParams["svg.hashsalt"] = "tiltmouse-precision-009-identified"
    import matplotlib.pyplot as plt
    figure, axes = plt.subplots(1, 2, figsize=(12, 4.5), layout="constrained")
    for report in calibrations:
        color = base.COLORS[report["profile"]]
        axes[0].plot([p["roll_command_deg"] for p in report["samples"]],
                     [p["velocity_x"] for p in report["samples"]],
                     color=color, label=report["profile"])
        for direction in (-1, 1):
            rows = sorted((r for r in report["validation"] if not r["saturated"] and
                           r["requested_velocity"] * direction > 0),
                          key=lambda r: abs(r["requested_velocity"]))
            axes[1].plot([abs(r["requested_velocity"]) for r in rows],
                         [100 * r["velocity_error"] / abs(r["requested_velocity"]) for r in rows],
                         color=color, linestyle="-" if direction > 0 else "--", marker=".")
    axes[0].set_xlabel("Held physical roll (degrees)")
    axes[0].set_ylabel("Measured stationary C velocity X (counts/s)")
    axes[0].legend()
    axes[1].set_xscale("log")
    axes[1].set_xlabel("Requested speed magnitude (counts/s)")
    axes[1].set_ylabel("Measured inverse error / requested speed (%)")
    axes[1].set_title("Unsaturated probes; dashed = negative cursor direction")
    for axis in axes:
        axis.grid(alpha=0.25)
    figure.suptitle("Separate static identification; common grid and settle rule\n"
                    "Unreachable speeds remain recorded in calibration JSON/CSV")
    path = Path(output_dir) / "identified-curves.svg"
    figure.savefig(path, metadata={"Date": None})
    plt.close(figure)
    return path.name


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--profiles", nargs="+", choices=base.PROFILES, default=list(base.PROFILES))
    parser.add_argument("--feedback-ms", nargs="+", type=int, default=[80, 160])
    parser.add_argument("--targets", nargs="+", type=int, choices=base.TARGETS, default=list(base.TARGETS))
    parser.add_argument("--plots", action="store_true")
    args = parser.parse_args()
    for values in (args.profiles, args.feedback_ms, args.targets):
        if len(values) != len(set(values)):
            parser.error("duplicate profiles, feedback delays or targets")
    models = [base.Model(feedback_us=value * 1000) for value in args.feedback_ms]
    for model in models:
        model.validate()
    if not args.runner.is_file():
        parser.error("--runner must name the built production-C stream")
    if args.output_dir.exists() and any(args.output_dir.iterdir()):
        parser.error("--output-dir must be new or empty; the reference-trained campaign stays separate")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    trials, calibrations, curves = [], [], {}
    with tempfile.TemporaryDirectory(prefix="tm-identified-runner-") as directory:
        runner = Path(directory) / "tm_replay"
        shutil.copy2(args.runner, runner)
        runner.chmod(0o700)
        runner_hash = base.sha256(runner)
        for profile in args.profiles:
            curve, report = identify(runner, profile, args.output_dir / "calibration")
            calibrations.append(report)
            curves[profile] = curve
            print(f"{profile}: identified; settled={report['all_settled']}; "
                  f"max probe error={report['max_unsaturated_validation_error']:.6g} counts/s", flush=True)
        if not all(report["all_settled"] for report in calibrations):
            failure = {"status": "calibration_not_settled", "runner_sha256": runner_hash,
                       "calibrations": calibrations}
            (args.output_dir / "summary.json").write_text(json.dumps(failure, indent=2) + "\n")
            return 1
        for model in models:
            for profile in args.profiles:
                for target in args.targets:
                    policy = IdentifiedPolicy(curves[profile])
                    result = base.run_trial(runner, profile, target, base.TARGET_WIDTHS[abs(target)],
                                            model, args.output_dir / "trials", controller=policy)
                    result["controller_saturated_frames"] = policy.saturated_frames
                    result["controller_nonzero_frames"] = policy.moving_commands
                    for field in ("input_csv", "output_csv"):
                        result[field] = "trials/" + result[field]
                    trials.append(result)
                group = [t for t in trials if t["profile"] == profile and
                         t["feedback_ms"] == model.feedback_us // 1000]
                print(f"{profile} / {model.feedback_us // 1000} ms: "
                      f"{sum(t['acquired'] for t in group)}/{len(group)} acquired", flush=True)
    with (args.output_dir / "trials.csv").open("w", newline="") as destination:
        writer = csv.DictWriter(destination, fieldnames=list(trials[0]))
        writer.writeheader()
        writer.writerows(trials)
    summary = {
        "schema_version": 1, "controller_model": "identified_stationary_inverse_v1",
        "evidence_class": "deterministic_closed_loop_system_identification",
        "runner_sha256": runner_hash,
        "tool_sha256": base.sha256(Path(__file__)),
        "shared_instrument_sha256": base.sha256(Path(base.__file__)),
        "models": [asdict(model) for model in models],
        "unused_reference_inverse_fields": ["reference_deadzone_deg", "reference_max_tilt_deg", "reference_exponent"],
        "controller": "Same outer position gain, velocity cap, deadband, delays and plant as "
                      "the reference-trained campaign; inverse interpolates actual stationary C measurements.",
        "limitations": [
            "Separate study; does not replace or erase the reference-trained controller failures.",
            "Not human task performance, device latency or Fitts throughput.",
            "Static interpolation error is measured; dynamic filtering and motor nonlinearities remain.",
            "No profile-specific proportional gain, dwell, target width or dynamic tuning.",
            "Requested speed beyond a measured branch saturates at its largest sampled tilt.",
        ],
        "calibrations": calibrations,
        "aggregate": base.aggregate(trials, models[0].deadline_us / 1000000), "trials": trials,
    }
    summary_path = args.output_dir / "summary.json"
    summary_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")
    if args.plots:
        summary["plots"] = [plot_identification(args.output_dir, calibrations),
                            *base.plot_trials(args.output_dir, trials, models[0],
                                controller_label="Identified static inverse; common outer controller")]
        summary_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
