#!/usr/bin/env python3
"""Closed-loop synthetic target acquisition through the actual C replay runner.

The controller is fixed across profiles. It is a reference-trained numerical
controller, not a model validated against a person. No device or radio access.
The Python code generates coherent sensor inputs and measures accepted cursor
reports; orientation, touch, calibration and mapping remain in production C.
"""

from __future__ import annotations

import argparse
from collections import deque
from contextlib import ExitStack
from dataclasses import asdict, dataclass
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import selectors
import shutil
import statistics
import subprocess
import tempfile
import time


PROFILES = ("reference", "precision", "rapid", "steady", "adaptive")
TARGET_WIDTHS = {6: 2, 24: 4, 120: 12, 600: 24}
TARGETS = (-6, 6, -24, 24, -120, 120, -600, 600)
START_US = 1000
BIAS_DPS = (-1.9, 10.3, -0.83)
SCHEMA = (
    "timestamp_us", "ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps",
    *(f"raw{i}" for i in range(1, 8)), "boot", "imu_valid", "touch_valid",
    "report_due", "sink_ready", "phase", "truth_roll_deg", "truth_pitch_deg",
    "target_x", "target_width", "controller_feedback_x", "controller_velocity_x",
    "controller_tilt_command_deg",
)
COLORS = {
    "reference": "#65758b", "precision": "#176fba", "rapid": "#d87816",
    "steady": "#008478", "adaptive": "#9b43b3",
}


@dataclass(frozen=True)
class Model:
    sample_us: int = 4000
    report_us: int = 8000
    startup_us: int = 2000000
    feedback_us: int = 80000
    motor_tau_us: int = 60000
    max_rate_dps: float = 240.0
    position_gain_per_s: float = 4.0
    reference_deadzone_deg: float = 3.0
    reference_max_tilt_deg: float = 35.0
    reference_gain_counts_per_s: float = 900.0
    reference_exponent: float = 1.6
    dwell_us: int = 300000
    deadline_us: int = 10000000

    def validate(self):
        integers = (self.sample_us, self.report_us, self.startup_us,
                    self.motor_tau_us, self.dwell_us, self.deadline_us)
        if any(not isinstance(v, int) or v <= 0 for v in integers):
            raise ValueError("time intervals must be positive integer microseconds")
        if not isinstance(self.feedback_us, int) or self.feedback_us < 0:
            raise ValueError("feedback delay must be nonnegative integer microseconds")
        if any(v % self.sample_us for v in
               (self.report_us, self.startup_us, self.feedback_us, self.deadline_us)):
            raise ValueError("report, startup, feedback and deadline must align to sensor ticks")
        values = (self.max_rate_dps, self.position_gain_per_s,
                  self.reference_max_tilt_deg, self.reference_gain_counts_per_s,
                  self.reference_exponent)
        if any(not math.isfinite(v) or v <= 0 for v in values):
            raise ValueError("controller bounds must be finite and positive")
        if (not math.isfinite(self.reference_deadzone_deg) or
                not 0 <= self.reference_deadzone_deg < self.reference_max_tilt_deg or
                self.dwell_us > self.deadline_us):
            raise ValueError("invalid controller deadzone or acquisition dwell")


def requested_velocity(model, target, width, delayed_cursor):
    """Common outer policy, also used by the separate identification study."""
    error = target - delayed_cursor
    if abs(error) <= width / 2:
        return 0.0
    return max(-model.reference_gain_counts_per_s,
               min(model.reference_gain_counts_per_s, model.position_gain_per_s * error))


def command(model, target, width, delayed_cursor):
    """One controller for every profile; inverse is the original static curve."""
    velocity = requested_velocity(model, target, width, delayed_cursor)
    if velocity == 0:
        return 0.0, 0.0
    span = model.reference_max_tilt_deg - model.reference_deadzone_deg
    angle = model.reference_deadzone_deg + span * (
        abs(velocity) / model.reference_gain_counts_per_s) ** (1 / model.reference_exponent)
    # The preserved physical X mapping is inverted: negative roll moves right.
    return velocity, -math.copysign(angle, velocity)


def motor_step(model, roll, requested_roll):
    alpha = -math.expm1(-model.sample_us / model.motor_tau_us)
    displacement = (requested_roll - roll) * alpha
    limit = model.max_rate_dps * model.sample_us / 1000000
    displacement = max(-limit, min(limit, displacement))
    return roll + displacement, displacement * 1000000 / model.sample_us


def sensor_row(model, index, roll, rate, target, width, phase,
               feedback=0.0, velocity=0.0, requested_roll=0.0):
    """Native frame before the existing bias and (x,-y,-z) transformation."""
    theta = math.radians(roll)
    row = {
        "timestamp_us": START_US + index * model.sample_us,
        "ax_g": 0.0, "ay_g": -math.sin(theta), "az_g": -math.cos(theta),
        "gx_dps": BIAS_DPS[0] + rate, "gy_dps": BIAS_DPS[1], "gz_dps": BIAS_DPS[2],
        **{f"raw{i}": 10000 for i in range(1, 8)},
        "boot": 0, "imu_valid": 1,
        "touch_valid": int(index * model.sample_us % model.report_us == 0),
        "report_due": int(index * model.sample_us % model.report_us == 0),
        "sink_ready": 1, "phase": phase, "truth_roll_deg": roll, "truth_pitch_deg": 0.0,
        "target_x": target, "target_width": width, "controller_feedback_x": feedback,
        "controller_velocity_x": velocity, "controller_tilt_command_deg": requested_roll,
    }
    return row


class StreamReplay:
    """Bounded request/reply adapter; a missing flush is an explicit failure."""

    def __init__(self, runner, profile, timeout_s=5.0):
        self.runner = Path(runner)
        self.profile = profile
        self.timeout_s = timeout_s
        self.process = None
        self.selector = None
        self.stderr = None
        self.buffer = bytearray()

    def __enter__(self):
        self.stderr = tempfile.TemporaryFile()
        try:
            self.process = subprocess.Popen(
                [str(self.runner.resolve()), "--input", "-", "--output", "-",
                 "--profile", self.profile, "--touch", "reference"],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=self.stderr, bufsize=0,
            )
            self.selector = selectors.DefaultSelector()
            self.selector.register(self.process.stdout, selectors.EVENT_READ)
            self.input_header = (",".join(SCHEMA) + "\n").encode("ascii")
            self.process.stdin.write(self.input_header)
            self.output_header = self._line()
            self.fields = next(csv.reader([self.output_header.decode("utf-8")]))
            required = {"timestamp_us", "cursor_x", "cursor_y", "neutral_valid",
                        "bias_ready", "touch_valid", "accepted_dx", "accepted_dy",
                        "accepted_buttons"}
            if len(set(self.fields)) != len(self.fields) or not required <= set(self.fields):
                raise RuntimeError("replay runner returned an incompatible CSV header")
            return self
        except BaseException as error:
            self.__exit__(type(error), error, error.__traceback__)
            raise

    def _line(self):
        deadline = time.monotonic() + self.timeout_s
        while b"\n" not in self.buffer:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not self.selector.select(remaining):
                raise RuntimeError("C replay did not flush a streaming CSV reply within the timeout")
            chunk = os.read(self.process.stdout.fileno(), 8192)
            if not chunk:
                self.stderr.seek(0)
                detail = self.stderr.read(8192).decode("utf-8", errors="replace").strip()
                raise RuntimeError(f"C replay ended before its next CSV reply: {detail}")
            self.buffer.extend(chunk)
            if len(self.buffer) > 65536:
                raise RuntimeError("C replay returned an oversized streaming line")
        end = self.buffer.index(b"\n") + 1
        result = bytes(self.buffer[:end])
        del self.buffer[:end]
        return result

    def exchange(self, row):
        raw = (",".join(str(row[field]) for field in SCHEMA) + "\n").encode("ascii")
        self.process.stdin.write(raw)
        reply = self._line()
        values = next(csv.reader([reply.decode("utf-8")]))
        if len(values) != len(self.fields):
            raise RuntimeError("C replay returned a malformed CSV row")
        result = dict(zip(self.fields, values))
        if int(result["timestamp_us"]) != row["timestamp_us"]:
            raise RuntimeError("C replay input/output timestamps do not match")
        return result, raw, reply

    def __exit__(self, exc_type, exc, traceback):
        if self.process is not None:
            if self.process.stdin is not None and not self.process.stdin.closed:
                self.process.stdin.close()
            try:
                status = self.process.wait(timeout=self.timeout_s)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=self.timeout_s)
                status = -1
            if self.process.stdout is not None:
                self.process.stdout.close()
            if self.selector is not None:
                self.selector.close()
            self.stderr.seek(0)
            detail = self.stderr.read(8192).decode("utf-8", errors="replace").strip()
            self.stderr.close()
            if exc_type is None and status != 0:
                raise RuntimeError(f"C replay exited with status {status}: {detail}")
        elif self.stderr is not None:
            self.stderr.close()
        return False


class Acquisition:
    def __init__(self, target, width, dwell_us, deadline_us):
        if (not math.isfinite(target) or target == 0 or not math.isfinite(width) or
                width <= 0 or width >= 2 * abs(target) or
                dwell_us <= 0 or deadline_us < dwell_us):
            raise ValueError("invalid target, width, dwell or deadline")
        self.target = target
        self.width = width
        self.dwell_us = dwell_us
        self.deadline_us = deadline_us
        self.time_us = 0
        self.cursor = 0
        self.path = 0
        self.reversals = 0
        self.direction = 0
        self.overshoot_center = 0
        self.overshoot_boundary = 0
        self.entries = 0
        self.first_entry_us = None
        self.entered_us = None
        self.acquired_us = None

    def observe(self, time_us, cursor):
        if (not self.time_us < time_us <= self.deadline_us or
                not math.isfinite(cursor) or self.finished):
            raise ValueError("observations must advance within an unfinished trial")
        displacement = cursor - self.cursor
        direction = (displacement > 0) - (displacement < 0)
        if direction:
            self.reversals += int(self.direction != 0 and direction != self.direction)
            self.direction = direction
        self.path += abs(displacement)
        self.cursor = cursor
        self.time_us = time_us
        progress = math.copysign(1, self.target) * cursor
        self.overshoot_center = max(self.overshoot_center, progress - abs(self.target))
        self.overshoot_boundary = max(self.overshoot_boundary,
                                      progress - abs(self.target) - self.width / 2)
        if abs(cursor - self.target) <= self.width / 2:
            if self.entered_us is None:
                self.entered_us = time_us
                self.entries += 1
                if self.first_entry_us is None:
                    self.first_entry_us = time_us
            if time_us - self.entered_us >= self.dwell_us:
                self.acquired_us = time_us
        else:
            self.entered_us = None

    @property
    def finished(self):
        return self.acquired_us is not None or self.time_us >= self.deadline_us

    def result(self):
        return {
            "acquired": self.acquired_us is not None,
            "acquisition_s": None if self.acquired_us is None else self.acquired_us / 1000000,
            "first_entry_s": None if self.first_entry_us is None else self.first_entry_us / 1000000,
            "elapsed_s": self.time_us / 1000000,
            "final_cursor_x": self.cursor,
            "final_error_counts": self.target - self.cursor,
            "path_counts": self.path,
            "overshoot_center_counts": self.overshoot_center,
            "overshoot_boundary_counts": self.overshoot_boundary,
            "direction_reversals": self.reversals,
            "target_entries": self.entries,
        }


def sha256(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def trial_id(profile, feedback_us, target):
    sign = "pos" if target > 0 else "neg"
    return f"{profile}-delay{feedback_us // 1000}ms-{sign}{abs(target)}"


def run_trial(runner, profile, target, width, model, output_dir=None, controller=None):
    model.validate()
    monitor = Acquisition(target, width, model.dwell_us, model.deadline_us)
    identifier = trial_id(profile, model.feedback_us, target)
    files = {}
    first_neutral_us = None
    startup_path = 0
    reason = "deadline"
    warm_steps = model.startup_us // model.sample_us
    policy = command if controller is None else controller
    with ExitStack() as stack:
        replay = stack.enter_context(StreamReplay(runner, profile))
        writers = None
        if output_dir is not None:
            output_dir = Path(output_dir)
            output_dir.mkdir(parents=True, exist_ok=True)
            files = {"input_csv": output_dir / f"{identifier}.input.csv",
                     "output_csv": output_dir / f"{identifier}.output.csv"}
            writers = {name: stack.enter_context(path.open("wb")) for name, path in files.items()}
            writers["input_csv"].write(replay.input_header)
            writers["output_csv"].write(replay.output_header)

        def emit(row):
            observed, raw, processed = replay.exchange(row)
            if writers is not None:
                writers["input_csv"].write(raw)
                writers["output_csv"].write(processed)
            if int(observed["accepted_buttons"]) != 0 or int(observed["cursor_y"]) != 0:
                raise RuntimeError("untouched single-axis fixture emitted a button or Y movement")
            return observed

        for index in range(warm_steps + 1):
            observed = emit(sensor_row(model, index, 0.0, 0.0, target, width, "startup"))
            startup_path += abs(int(observed["accepted_dx"]))
            if first_neutral_us is None and int(observed["neutral_valid"]):
                first_neutral_us = index * model.sample_us
        startup_ready = all(int(observed[field]) for field in
                            ("neutral_valid", "bias_ready", "touch_valid"))
        if not startup_ready or startup_path:
            reason = "startup_not_ready" if not startup_ready else "startup_movement"
        else:
            origin = int(observed["cursor_x"])
            history = deque([0], maxlen=model.feedback_us // model.sample_us + 1)
            roll = 0.0
            for step in range(1, model.deadline_us // model.sample_us + 1):
                feedback = history[0]
                velocity, requested_roll = policy(model, target, width, feedback)
                roll, rate = motor_step(model, roll, requested_roll)
                observed = emit(sensor_row(model, warm_steps + step, roll, rate,
                    target, width, "control", feedback, velocity, requested_roll))
                cursor = int(observed["cursor_x"]) - origin
                history.append(cursor)
                monitor.observe(step * model.sample_us, cursor)
                if not all(int(observed[field]) for field in
                           ("neutral_valid", "bias_ready", "touch_valid")):
                    reason = "lost_readiness"
                    monitor.acquired_us = None
                    break
                if monitor.finished:
                    reason = "acquired" if monitor.acquired_us is not None else "deadline"
                    break
    result = {
        "trial": identifier, "profile": profile, "feedback_ms": model.feedback_us // 1000,
        "target_counts": target, "width_counts": width, "status": reason,
        "startup_ready": startup_ready, "startup_path_counts": startup_path,
        "startup_neutral_s": None if first_neutral_us is None else first_neutral_us / 1000000,
        **monitor.result(),
    }
    for name, path in files.items():
        result[name] = path.name
        result[name.removesuffix("_csv") + "_sha256"] = sha256(path)
    return result


def aggregate(trials, deadline_s):
    groups = []
    for feedback in sorted({trial["feedback_ms"] for trial in trials}):
        for profile in PROFILES:
            selected = [t for t in trials if t["feedback_ms"] == feedback and t["profile"] == profile]
            if not selected:
                continue
            successes = [t for t in selected if t["acquired"]]
            groups.append({
                "profile": profile, "feedback_ms": feedback,
                "trials": len(selected), "acquired": len(successes),
                "acquisition_rate": len(successes) / len(selected),
                "mean_successful_acquisition_s": statistics.mean(
                    t["acquisition_s"] for t in successes) if successes else None,
                "deadline_penalized_mean_s": statistics.mean(
                    t["acquisition_s"] if t["acquired"] else deadline_s for t in selected),
                "mean_path_counts": statistics.mean(t["path_counts"] for t in selected),
                "max_overshoot_boundary_counts": max(t["overshoot_boundary_counts"] for t in selected),
                "mean_direction_reversals": statistics.mean(t["direction_reversals"] for t in selected),
                "failures": [t["trial"] for t in selected if not t["acquired"]],
            })
    return groups


def plot_trials(output_dir, trials, model, controller_label="Fixed reference-trained controller"):
    try:
        import matplotlib
        matplotlib.use("Agg")
        matplotlib.rcParams["svg.hashsalt"] = "tiltmouse-precision-009-targets"
        import matplotlib.pyplot as plt
    except ImportError as error:
        raise RuntimeError("--plots requires matplotlib; CSV and JSON results are already complete") from error
    paths = []
    for feedback in sorted({t["feedback_ms"] for t in trials}):
        targets = [target for target in TARGETS if any(
            t["target_counts"] == target and t["feedback_ms"] == feedback for t in trials)]
        columns = min(4, len(targets))
        rows = math.ceil(len(targets) / columns)
        figure, axes = plt.subplots(rows, columns, figsize=(4 * columns, 3.2 * rows),
                                    squeeze=False, layout="constrained")
        for axis, target in zip(axes.flat, targets):
            width = TARGET_WIDTHS[abs(target)]
            axis.axhspan(target - width / 2, target + width / 2, color="#dcebd7", alpha=0.8)
            axis.axhline(target, color="#52634c", linewidth=0.7, linestyle="--")
            for trial in trials:
                if trial["target_counts"] != target or trial["feedback_ms"] != feedback:
                    continue
                times, cursors = [], []
                with (output_dir / trial["output_csv"]).open(newline="") as source:
                    for row in csv.DictReader(source):
                        elapsed = (int(row["timestamp_us"]) - START_US - model.startup_us) / 1000000
                        if elapsed >= 0:
                            times.append(elapsed)
                            cursors.append(int(row["cursor_x"]))
                axis.plot(times, cursors, label=trial["profile"],
                          color=COLORS[trial["profile"]], linewidth=1.2)
                if trial["acquired"]:
                    axis.plot(times[-1], cursors[-1], "o", color=COLORS[trial["profile"]], markersize=3)
            axis.set_title(f"Target {target:+d} counts; width {width}")
            axis.set_xlabel("Simulated time after target onset (s)")
            axis.set_ylabel("Accepted cursor X (counts)")
            axis.grid(alpha=0.2)
        for axis in list(axes.flat)[len(targets):]:
            axis.set_visible(False)
        axes[0, 0].legend(fontsize=8)
        figure.suptitle(f"{controller_label}: {feedback} ms feedback, "
                        f"{model.motor_tau_us / 1000:g} ms motor lag\n"
                        f"Synthetic closed loop; circle marks completion of {model.dwell_us / 1000:g} ms dwell")
        path = output_dir / f"trajectories-delay{feedback}ms.svg"
        figure.savefig(path, metadata={"Date": None})
        plt.close(figure)
        paths.append(path.name)
    return paths


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--profiles", nargs="+", choices=PROFILES, default=list(PROFILES))
    parser.add_argument("--feedback-ms", nargs="+", type=int, default=[80, 160])
    parser.add_argument("--targets", nargs="+", type=int, choices=TARGETS, default=list(TARGETS))
    parser.add_argument("--plots", action="store_true")
    args = parser.parse_args()
    for values in (args.profiles, args.feedback_ms, args.targets):
        if len(values) != len(set(values)):
            parser.error("duplicate profiles, delays or targets are not allowed")
    models = [Model(feedback_us=value * 1000) for value in args.feedback_ms]
    for model in models:
        model.validate()
    if not args.runner.is_file():
        parser.error("--runner must name the built streaming C replay executable")
    if args.output_dir.exists() and any(args.output_dir.iterdir()):
        parser.error("--output-dir must be new or empty so previous experiments remain intact")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    trials = []
    tool_hash = sha256(Path(__file__))
    # Parent qualification may rebuild its executable concurrently. Freeze a
    # private executable once so every trial in this campaign uses one binary.
    with tempfile.TemporaryDirectory(prefix="tm-target-runner-") as directory:
        frozen_runner = Path(directory) / "tm_replay"
        shutil.copy2(args.runner, frozen_runner)
        frozen_runner.chmod(0o700)
        runner_hash = sha256(frozen_runner)
        for model in models:
            for profile in args.profiles:
                for target in args.targets:
                    result = run_trial(frozen_runner, profile, target, TARGET_WIDTHS[abs(target)],
                                       model, args.output_dir / "trials")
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
        "schema_version": 1,
        "evidence_class": "deterministic_closed_loop_simulation",
        "runner_sha256": runner_hash, "tool_sha256": tool_hash,
        "models": [asdict(model) for model in models],
        "native_gyro_bias_dps": BIAS_DPS,
        "target_widths_counts": TARGET_WIDTHS,
        "controller": "Fixed proportional position control with reference static inverse; "
                      "zero command inside delayed target bounds. Identical for every profile.",
        "limitations": [
            "A numerical controller, not human task time, device latency or Fitts throughput.",
            "Closed-loop sensor trajectories differ after profile-dependent cursor feedback.",
            "No sensor noise, involuntary tremor, translation, contact movement or packet loss.",
            "Acquisition requires 300 ms continuous dwell; tests end on acquisition or at 10 s.",
            "Successful-time means exclude failures; deadline-penalized means retain them.",
        ],
        "aggregate": aggregate(trials, models[0].deadline_us / 1000000),
        "trials": trials,
    }
    summary_path = args.output_dir / "summary.json"
    summary_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")
    if args.plots:
        summary["plots"] = plot_trials(args.output_dir, trials, models[0])
        summary_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
