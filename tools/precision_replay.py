#!/usr/bin/env python3
"""Generate labelled sensor fixtures and analyse the production-C replay runner.

No hardware, serial ports, network, or Python implementation of the estimator.
All generated sensor data are synthetic; archived aggregate observations are
used only by the explicitly named reconstruction fixture.
"""

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import random
import shutil
import statistics
import subprocess
import tempfile


SCHEMA = [
    "timestamp_us", "ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps",
    *[f"raw{i}" for i in range(1, 8)], "boot", "imu_valid", "touch_valid",
    "sink_ready", "phase", "truth_roll_deg", "truth_pitch_deg", "expected_buttons",
]
CASES = {
    "stationary": (65, "Long stationary period with bounded sensor noise."),
    "fine_targeting": (22, "Symmetric 1.6 and 4 degree targeting/return inputs."),
    "rapid_navigation": (18, "Symmetric 25 degree sweeps with fast returns."),
    "tremor": (14, "4 degree intended hold plus 6 Hz, 1.4 degree physical tremor."),
    "translation": (12, "0.35 g horizontal translation without rotation."),
    "unit_norm_translation": (12, "Unit-norm false gravity direction; zero true rotation."),
    "impact": (12, "30 ms acceleration/gyro disturbance followed by rest."),
    "sustained_tilt": (30, "Sustained 12 degree roll; must not silently recenter."),
    "recenter": (16, "Deliberate BOOT recenter while holding 8 degrees."),
    "sensor_fault": (15, "Read failure, recalibration, and later fresh movement."),
    "touch": (18, "Independent/both/GPIO4 contacts and broad common-mode noise."),
    "backpressure": (14, "1.2 second sink outage during sustained movement."),
    "startup_outliers": (8, "Two isolated startup gyro span outliers; bounded offset."),
    "startup_motion": (8, "Continuous initial rocking; calibration must wait for rest."),
    "archived_bias_reconstruction": (12, "Synthetic stationary noise centred on TM-008 archived means."),
    "gyro_disturbance": (28, "40 ms 500 degree/s gyro-only disturbance; gravity remains stationary."),
    "tilted_yaw": (14, "30 degree roll with a coherent yaw turn; tests cross-axis kinematics."),
    "gyro_bias_wander": (120, "Synthetic post-calibration gyro offset ramp to 2.5 degree/s, then recovery."),
    "two_axis_targeting": (20, "Coherent pitch and diagonal targeting with both signs."),
}
COLORS = {
    "reference": "#65758b", "precision": "#176fba", "rapid": "#d87816",
    "steady": "#008478", "adaptive": "#9b43b3",
}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def ramp(t, start, duration, value):
    """Raised cosine, including an analytic derivative in degrees/second."""
    if t <= start:
        return 0.0, 0.0
    if t >= start + duration:
        return value, 0.0
    u = (t - start) / duration
    return value * (1 - math.cos(math.pi * u)) / 2, value * math.pi * math.sin(math.pi * u) / (2 * duration)


def pulse(t, start, end, value, edge=0.2):
    a, da = ramp(t, start, edge, value)
    b, db = ramp(t, end, edge, value)
    return a - b, da - db


def trajectory(case, t):
    roll, rate = 0.0, 0.0
    phase = "startup" if t < 2.5 else "idle"
    if case == "fine_targeting":
        for start, end, amplitude, label in (
            (3, 6, 1.6, "fine_pos"), (8, 11, -1.6, "fine_neg"),
            (13, 16, 4.0, "small_pos"), (18, 21, -4.0, "small_neg"),
        ):
            a, b = pulse(t, start, end, amplitude, 0.15)
            roll, rate = roll + a, rate + b
            if start <= t < end:
                phase = label
            elif end <= t < end + 0.8:
                phase = "return"
    elif case == "rapid_navigation":
        for start, end, amplitude, label in ((3, 6, 25.0, "rapid_pos"), (9, 12, -25.0, "rapid_neg")):
            a, b = pulse(t, start, end, amplitude, 0.12)
            roll, rate = roll + a, rate + b
            if start <= t < end:
                phase = label
            elif end <= t < end + 1.5:
                phase = "return"
    elif case == "tremor":
        roll, rate = pulse(t, 3, 11, 4, 0.3)
        if 3 <= t < 3.3:
            phase = "tremor_onset"
        if 3.3 <= t < 11:
            # A taper keeps the imposed physical tremor finite at both edges.
            amp, damp = pulse(t, 3.3, 10.7, 1.4, 0.3)
            w = 12 * math.pi
            roll += amp * math.sin(w * t)
            rate += damp * math.sin(w * t) + amp * w * math.cos(w * t)
            phase = "tremor_hold"
        elif t >= 11:
            phase = "return"
    elif case in ("sustained_tilt", "backpressure"):
        end = 27 if case == "sustained_tilt" else 10
        roll, rate = pulse(t, 3, end, 12 if case == "sustained_tilt" else 20)
        if 3 <= t < end:
            phase = "sustained"
        elif t >= end:
            phase = "return"
    elif case == "recenter":
        roll, rate = ramp(t, 3, 0.3, 8)
        if t >= 3:
            phase = "before_recenter" if t < 8 else "after_recenter"
    elif case == "sensor_fault":
        a, da = pulse(t, 3, 4.5, 15, 0.2)
        b, db = pulse(t, 10, 12, 15, 0.2)
        roll, rate = a + b, da + db
        if 3 <= t < 4:
            phase = "before_fault"
        elif 4 <= t < 7:
            phase = "fault_recovery"
        elif 10 <= t < 12:
            phase = "fresh_motion"
        elif t >= 12:
            phase = "return"
    elif case == "startup_motion" and t < 3:
        roll = 12 * math.sin(2 * math.pi * t)
        rate = 24 * math.pi * math.cos(2 * math.pi * t)
        phase = "moving_startup"
    elif case == "tilted_yaw":
        roll, rate = pulse(t, 3, 8, 30, 0.3)
        if 4 <= t < 7:
            phase = "yaw_hold"
        elif 3 <= t < 8:
            phase = "tilted_hold"
        elif t >= 8:
            phase = "return"
    return roll, rate, phase


def fixture_rows(case, seconds):
    rng = random.Random(9000 + list(CASES).index(case))
    dt = 0.004
    bias = (-1.9, 10.3, -0.83)
    if case == "archived_bias_reconstruction":
        bias = (-2.499, 11.059, -0.838)
    for i in range(round(seconds / dt)):
        t = (i + 1) * dt
        roll, roll_rate, phase = trajectory(case, t)
        pitch, pitch_rate = 0.0, 0.0
        if case == "two_axis_targeting":
            for start, end, amplitude, label in ((3, 6, 4, "pitch_pos"),
                                                (7, 10, -4, "pitch_neg"),
                                                (11, 14, 6, "diagonal_pos"),
                                                (15, 18, -6, "diagonal_neg")):
                value, derivative = pulse(t, start, end, amplitude, 0.2)
                pitch += value
                pitch_rate += derivative
                if label.startswith("diagonal"):
                    roll += value
                    roll_rate += derivative
                if start <= t < end:
                    phase = label
                elif end <= t < end + 0.8:
                    phase = "return"
        theta = math.radians(roll)
        phi = math.radians(pitch)
        # Native frame is the inverse of the established (x,-y,-z) transform.
        accel = [-math.sin(phi), -math.sin(theta) * math.cos(phi),
                 -math.cos(theta) * math.cos(phi)]
        gyro = [bias[0] + roll_rate, bias[1] - pitch_rate * math.cos(theta),
                bias[2] + pitch_rate * math.sin(theta)]
        if case == "tilted_yaw" and 4 <= t < 7:
            # Fixed roll/pitch under yaw: body rates are parallel to gravity.
            # Native Y/Z are inverted by the established board transform.
            gyro[1] -= 90 * math.sin(theta)
            gyro[2] -= 90 * math.cos(theta)
        for axis in range(3):
            accel[axis] += max(-0.002, min(0.002, rng.gauss(0, 0.0005)))
            gyro[axis] += max(-0.4, min(0.4, rng.gauss(0, 0.08)))
        raw = [10000 + rng.randrange(-2, 3) for _ in range(7)]
        boot, imu_valid, touch_valid, sink_ready, expected = 0, 1, int(i % 2 == 0), 1, 0
        if case == "translation" and 3 <= t < 4:
            accel[0] += 0.35
            phase = "translation"
        if case == "unit_norm_translation" and 3 <= t < 4:
            accel = [0.0, -math.sin(math.radians(16)), -math.cos(math.radians(16))]
            phase = "translation"
        if case in ("translation", "unit_norm_translation") and 4 <= t < 7:
            phase = "return"
        if case == "impact" and 3 <= t < 3.032:
            accel[0] += 2.5
            gyro[0] += 180 if t < 3.016 else -180
            phase = "impact"
        elif case == "impact" and 3.032 <= t < 6:
            phase = "return"
        if case == "gyro_disturbance" and 3 <= t < 3.04:
            gyro[0] += 500
            phase = "gyro_disturbance"
        elif case == "gyro_disturbance" and t >= 3.04:
            phase = "return"
        if case == "recenter":
            boot = int(7 <= t < 8)
        if case == "sensor_fault" and 4 <= t < 4.2:
            imu_valid = -1 if i % 2 == 0 else 0
        if case == "backpressure" and 4 <= t < 5.2:
            sink_ready, phase = 0, "backpressure"
        if case == "startup_outliers" and i in (100, 180):
            gyro[0] += 5.0
        if case == "gyro_bias_wander":
            rise, _ = ramp(t, 10, 40, 2.5)
            fall, _ = ramp(t, 100, 10, 2.5)
            drift = rise - fall
            gyro[0] += drift
            if 10 <= t < 100:
                phase = "bias_wander"
            elif t >= 100:
                phase = "return"
        if case == "touch":
            if 3 <= t < 5:
                raw[4] += 450
                expected, phase = 1, "left"
            elif 6 <= t < 8:
                raw[1] += 450
                expected, phase = 2, "right"
            elif 9 <= t < 11:
                raw[1] += 450
                raw[5] += 450
                expected, phase = 3, "both"
            elif 12 <= t < 13:
                raw[3] += 1000
                phase = "gpio4"
            elif 14 <= t < 16:
                raw = [value + 250 for value in raw]
                phase = "common_mode"
        row = {
            "timestamp_us": round(t * 1_000_000),
            "boot": boot, "imu_valid": imu_valid, "touch_valid": touch_valid,
            "sink_ready": sink_ready, "phase": phase,
            "truth_roll_deg": format(roll, ".9g"), "truth_pitch_deg": format(pitch, ".9g"),
            "expected_buttons": expected,
        }
        row.update(zip(("ax_g", "ay_g", "az_g"), (format(v, ".9g") for v in accel)))
        row.update(zip(("gx_dps", "gy_dps", "gz_dps"), (format(v, ".9g") for v in gyro)))
        row.update({f"raw{j+1}": value for j, value in enumerate(raw)})
        yield row


def generate(out):
    out.mkdir(parents=True, exist_ok=True)
    entries = []
    for name, (seconds, description) in CASES.items():
        path = out / f"{name}.csv"
        with path.open("w", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=SCHEMA, lineterminator="\n")
            writer.writeheader()
            writer.writerows(fixture_rows(name, seconds))
        entries.append({
            "name": name, "file": path.name, "sha256": digest(path),
            "origin": "synthetic_reconstruction" if name == "archived_bias_reconstruction" else "synthetic",
            "duration_seconds": seconds, "sample_interval_us": 4000,
            "description": description,
            "physical_source": "evidence/TM-008/x-sign-stationary-result.json" if name == "archived_bias_reconstruction" else None,
        })
    manifest = {
        "schema": "tiltmouse-replay-fixtures-v1", "generator": "tools/precision_replay.py",
        "generator_sha256": digest(Path(__file__)),
        "seed_policy": "Python Random(9000 + fixed case index); bounded Gaussian noise",
        "interpretation": "Synthetic stimuli only. The reconstruction is not an archived raw trace.",
        "fixtures": entries,
    }
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


def read_csv(path):
    with path.open(newline="") as stream:
        return list(csv.DictReader(stream))


def analyse(stimulus, output):
    if len(stimulus) != len(output):
        raise ValueError("Replay must produce one observation for every input frame")
    initial = int(stimulus[0]["timestamp_us"])
    metrics = {
        "frames": len(output), "first_bias_s": None, "first_neutral_s": None,
        "generated_path_counts": 0, "accepted_path_counts": 0,
        "stationary_path_counts": 0, "stationary_net_x": 0, "stationary_net_y": 0,
        "saturated_reports": 0, "generated_reports": 0,
        "unexpected_button_frames": 0, "button_mismatch_frames": 0,
        "orientation_rmse_deg": None, "phase_counts": {}, "first_output_delay_ms": {},
        "post_return_motion_ms": {},
        "phase_velocity": {}, "directional_symmetry_ratio": None,
    }
    errors = []
    velocities = {}
    phase_start, phase_key, phase_index = initial, None, 0
    for source, result in zip(stimulus, output):
        time = int(result["timestamp_us"])
        if time != int(source["timestamp_us"]):
            raise ValueError("Replay changed the input clock")
        if int(result["bias_ready"]) and metrics["first_bias_s"] is None:
            metrics["first_bias_s"] = (time - initial) / 1e6
        if int(result["neutral_valid"]) and metrics["first_neutral_s"] is None:
            metrics["first_neutral_s"] = (time - initial) / 1e6
        dx, dy = int(result["dx"]), int(result["dy"])
        ax, ay = int(result["accepted_dx"]), int(result["accepted_dy"])
        metrics["generated_path_counts"] += abs(dx) + abs(dy)
        metrics["accepted_path_counts"] += abs(ax) + abs(ay)
        metrics["generated_reports"] += int(result["generated"])
        metrics["saturated_reports"] += int(abs(dx) == 127 or abs(dy) == 127)
        phase = source.get("phase", "unknown")
        if "velocity_x" in result:
            velocities.setdefault(phase, []).append(float(result["velocity_x"]))
        if phase != phase_key:
            phase_start, phase_key, phase_index = time, phase, phase_index + 1
        metrics["phase_counts"][phase] = metrics["phase_counts"].get(phase, 0) + ax
        label = f"{phase}:{phase_index}"
        if phase not in ("idle", "startup", "return") and label not in metrics["first_output_delay_ms"]:
            metrics["first_output_delay_ms"][label] = None
        if ax or ay:
            if label in metrics["first_output_delay_ms"] and metrics["first_output_delay_ms"][label] is None:
                metrics["first_output_delay_ms"][label] = (time - phase_start) / 1000
            if phase == "return":
                metrics["post_return_motion_ms"][label] = (time - phase_start) / 1000
        if phase == "idle" and time - initial >= 2_500_000:
            metrics["stationary_path_counts"] += abs(ax) + abs(ay)
            metrics["stationary_net_x"] += ax
            metrics["stationary_net_y"] += ay
        if int(result["neutral_valid"]) and time - initial >= 2_500_000:
            errors.append((float(result["roll_deg"]) - float(source.get("truth_roll_deg", 0))) ** 2)
            errors.append((float(result["pitch_deg"]) - float(source.get("truth_pitch_deg", 0))) ** 2)
        expected = int(source.get("expected_buttons", 0))
        actual = int(result["accepted_buttons"])
        if time - phase_start >= 64_000:
            metrics["unexpected_button_frames"] += int((actual & ~expected) != 0)
            metrics["button_mismatch_frames"] += int(actual != expected)
    metrics["orientation_rmse_deg"] = math.sqrt(statistics.mean(errors)) if errors else None
    metrics["final_cursor_x"] = int(output[-1]["cursor_x"])
    metrics["final_cursor_y"] = int(output[-1]["cursor_y"])
    metrics["final_bias_rejected"] = int(output[-1]["bias_rejected"])
    for phase, values in velocities.items():
        metrics["phase_velocity"][phase] = {
            "mean_x_counts_per_s": statistics.mean(values),
            "std_x_counts_per_s": statistics.pstdev(values),
            "peak_abs_x_counts_per_s": max(abs(value) for value in values),
        }
    positive = sum(abs(value) for phase, value in metrics["phase_counts"].items() if phase.endswith("_pos"))
    negative = sum(abs(value) for phase, value in metrics["phase_counts"].items() if phase.endswith("_neg"))
    if max(positive, negative):
        metrics["directional_symmetry_ratio"] = min(positive, negative) / max(positive, negative)
    return metrics


def plot_case(case, stimulus, runs, out):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    plt.rcParams.update({"font.size": 10, "axes.spines.top": False, "axes.spines.right": False})
    fig, axes = plt.subplots(2, 2, figsize=(12, 7), constrained_layout=True)
    times = [int(row["timestamp_us"]) / 1e6 for row in stimulus]
    has_buttons = any(int(row.get("expected_buttons", 0)) for row in stimulus)
    two_axis = case == "two_axis_targeting"
    axes[0, 0].plot(times, [float(row["truth_roll_deg"]) for row in stimulus],
                    color="#222", linestyle="--", label="synthetic true roll")
    for profile, rows in runs.items():
        color = COLORS.get(profile, "#333")
        axes[0, 0].plot(times, [float(row["roll_deg"]) for row in rows], label=profile, color=color, alpha=0.8)
        axes[0, 1].plot(times, [int(row["cursor_x"]) for row in rows], label=profile, color=color)
        # 80 ms bins show the output count rate without claiming hardware latency.
        binned_time, rates = [], []
        for start in range(0, len(rows), 20):
            block = rows[start:start + 20]
            if len(block) == 20:
                binned_time.append(times[start + 10])
                rates.append(sum(int(row["accepted_dx"]) for row in block) / 0.08)
        axes[1, 0].plot(binned_time, rates, label=profile, color=color)
        if two_axis:
            axes[1, 1].plot([int(row["cursor_x"]) for row in rows],
                            [int(row["cursor_y"]) for row in rows],
                            label=profile, color=color, alpha=0.8)
        elif has_buttons:
            axes[1, 1].plot(times, [int(row["accepted_buttons"]) for row in rows],
                            label=profile, color=color, alpha=0.8)
        elif "velocity_x" in rows[0]:
            axes[1, 1].plot(times, [float(row["velocity_x"]) for row in rows],
                            label=profile, color=color, alpha=0.8)
    axes[0, 0].set(ylabel="Reconstructed roll (degrees)")
    axes[0, 1].set(ylabel="Simulated accepted cursor X (counts)")
    axes[1, 0].set(ylabel="Accepted X count rate (80 ms bins)", xlabel="Device time (seconds)")
    if two_axis:
        axes[1, 1].set(ylabel="Accepted cursor Y (counts)", xlabel="Accepted cursor X (counts)")
        axes[1, 1].set_aspect("equal", adjustable="datalim")
    elif has_buttons:
        axes[1, 1].set(ylabel="Full button state", xlabel="Device time (seconds)",
                        ylim=(-0.15, 3.15), yticks=[0, 1, 2, 3])
    else:
        axes[1, 1].set(ylabel="C velocity before quantization (counts/s)",
                        xlabel="Device time (seconds)")
    for ax in axes.flat:
        ax.grid(alpha=0.2)
    axes[0, 0].legend(fontsize=8, ncols=2)
    fig.suptitle(f"TiltMouse precision comparison — {case.replace('_', ' ')}\nSynthetic replay; immediate simulated sink; no physical device latency claim", fontsize=13)
    fig.savefig(out / f"{case}.png", dpi=160)
    fig.savefig(out / f"{case}.svg")
    plt.close(fig)


def inspect_trace(input_path, result_path, figure_path):
    """One-session view of acquisitions and the actual C state/output."""
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    source, result = read_csv(input_path), read_csv(result_path)
    if not source or len(source) != len(result):
        raise ValueError("Trace and result must contain the same nonzero frame count")
    if any(a["timestamp_us"] != b["timestamp_us"] for a, b in zip(source, result)):
        raise ValueError("Trace and result clocks differ")
    start = int(source[0]["timestamp_us"])
    times = [(int(row["timestamp_us"]) - start) / 1e6 for row in source]
    fig, axes = plt.subplots(3, 2, figsize=(14, 10), constrained_layout=True, sharex=True)
    colors = ["#176fba", "#d87816", "#008478"]
    for axis, color in zip("xyz", colors):
        axes[0, 0].plot(times, [float(row[f"a{axis}_g"]) for row in source],
                        color=color, label=axis.upper())
        axes[0, 1].plot(times, [float(row[f"g{axis}_dps"]) for row in source],
                        color=color, label=axis.upper())
    for name, color in (("roll", colors[0]), ("pitch", colors[1])):
        axes[1, 0].plot(times, [float(row[f"{name}_deg"]) for row in result],
                        color=color, label=name)
        axes[1, 0].plot(times, [float(row[f"neutral_{name}_deg"]) for row in result],
                        color=color, linestyle="--", alpha=0.6, label=f"neutral {name}")
    neutral_axis = axes[1, 0].twinx()
    neutral_axis.step(times, [int(row["neutral_valid"]) for row in result],
                      color="#555", alpha=0.35, label="neutral valid", where="post")
    neutral_axis.set(ylabel="Neutral valid", ylim=(-0.05, 1.3), yticks=[0, 1])
    for pin in range(1, 8):
        raw = [int(row[f"raw{pin}"]) for row in source]
        origin = next((value for value in raw if value not in (0, 4294967295)), 1)
        axes[1, 1].plot(times, [(value / origin - 1) * 100 for value in raw],
                        linewidth=0.8, label=f"GPIO{pin}")
    for name, label, color in (("group_1_3_confidence", "GPIO1–3", colors[0]),
                               ("group_5_7_confidence", "GPIO5–7", colors[1])):
        if name in result[0]:
            axes[2, 0].plot(times, [float(row[name]) for row in result], color=color, label=label)
    button_axis = axes[2, 0].twinx()
    button_axis.step(times, [int(row["accepted_buttons"]) for row in result],
                     where="post", color="#333", alpha=0.3)
    button_axis.set(ylabel="Accepted full button state", yticks=[0, 1, 2, 3])
    for axis, color in zip("xy", colors):
        axes[2, 1].plot(times, [int(row[f"accepted_d{axis}"]) for row in result],
                        color=color, linewidth=0.7, label=f"accepted d{axis}")
    cursor_axis = axes[2, 1].twinx()
    cursor_axis.plot(times, [int(row["cursor_x"]) for row in result],
                     color="#333", linestyle="--", alpha=0.5)
    cursor_axis.set(ylabel="Accumulated X (counts)")
    labels = ["Native acceleration (g)", "Native gyro (degrees/s)",
              "Orientation / neutral (degrees)", "Raw touch change from first sample (%)",
              "Touch group confidence", "Accepted relative counts per frame"]
    for ax, label in zip(axes.flat, labels):
        ax.set_ylabel(label)
        ax.grid(alpha=0.2)
        ax.legend(fontsize=8, ncols=2, loc="upper left")
    for ax in axes[-1]:
        ax.set_xlabel("Device time from first frame (seconds)")
    fig.suptitle(f"TiltMouse offline instrument — {input_path.stem}\n"
                 "Actual C reconstruction; accepted output uses a simulated sink", fontsize=14)
    figure_path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(figure_path, dpi=160)
    plt.close(fig)


def compare_frozen(args):
    manifest = json.loads((args.fixtures / "manifest.json").read_text())
    args.out.mkdir(parents=True, exist_ok=True)
    raw_out = args.out / "outputs"
    raw_out.mkdir(exist_ok=True)
    metrics = []
    parity = []
    for entry in manifest["fixtures"]:
        source = args.fixtures / entry["file"]
        if digest(source) != entry["sha256"]:
            raise ValueError(f"Fixture checksum mismatch: {source}")
        stimulus = read_csv(source)
        runs = {}
        for profile in args.profiles:
            result = raw_out / f"{entry['name']}-{profile}-{args.touch}.csv"
            proc = subprocess.run([str(args.runner), "--input", str(source), "--output", str(result),
                                   "--profile", profile, "--touch", args.touch], text=True, capture_output=True)
            if proc.returncode:
                raise RuntimeError(proc.stderr)
            rows = read_csv(result)
            runs[profile] = rows
            metrics.append({"case": entry["name"], "profile": profile, "touch": args.touch,
                            "origin": entry["origin"], "output_sha256": digest(result),
                            **analyse(stimulus, rows)})
        if args.baseline_runner:
            result = raw_out / f"{entry['name']}-frozen-reference.csv"
            subprocess.run([str(args.baseline_runner), "--input", str(source), "--output", str(result)],
                           check=True, capture_output=True, text=True)
            before = read_csv(result)
            after = runs["reference"]
            # Candidate adds diagnostics; compare inherited normal input/output fields.
            keys = list(before[0])
            if len(before) != len(after):
                raise ValueError("Frozen reference frame count differs")
            differences, unexpected, details = 0, 0, []
            for index, (a, b) in enumerate(zip(before, after)):
                changes = {key: [a[key], b[key]] for key in keys if a[key] != b[key]}
                if changes:
                    differences += 1
                    # The new explicit initial neutral obligation returns the
                    # same report bytes with RELEASE_PENDING instead of OK.
                    expected = index == 0 and changes == {"publish_reason": ["0", "7"]}
                    unexpected += not expected
                    if len(details) < 8:
                        details.append({"frame": index, "changes": changes,
                                        "intentional_initial_release_status": expected})
            parity.append({"case": entry["name"], "compared_fields": keys,
                           "different_frames": differences, "frames": len(before),
                           "unexpected_different_frames": unexpected,
                           "difference_examples": details})
        if args.plots and entry["name"] in (
            "fine_targeting", "rapid_navigation", "tremor", "unit_norm_translation", "touch", "startup_outliers",
            "gyro_disturbance", "tilted_yaw",
            "gyro_bias_wander", "two_axis_targeting",
        ):
            plot_case(entry["name"], stimulus, runs, args.out)
    report = {"schema": "tiltmouse-precision-comparison-v1",
              "evidence": "Host synthetic replay; no physical or RF acceptance.",
              "analysis_script_sha256": digest(Path(__file__)),
              "metric_definitions": {
                  "accepted_path_counts": "Sum of absolute accepted X plus absolute accepted Y counts (L1 path), not net travel or screen pixels.",
                  "phase_counts": "Signed accepted X counts grouped by the fixture phase; Y is retained in the per-frame CSV.",
                  "stationary_path_counts": "L1 accepted path only in phases labelled idle, after 2.5 seconds; disturbance phases such as bias_wander are excluded.",
                  "orientation_rmse_deg": "Joint roll/pitch root mean square error against synthetic truth after 2.5 seconds while neutral is valid.",
                  "first_output_delay_ms": "Phase start to first nonzero accepted integer count; includes fixture ramp, mapping and quantization, not hardware latency.",
                  "post_return_motion_ms": "Phase start to last nonzero accepted integer count in each return phase, not an orientation settling threshold.",
                  "phase_velocity": "Statistics of the production C X velocity observer before integer quantization; held between report slots.",
                  "directional_symmetry_ratio": "Smaller/larger total absolute signed X phase displacement across matching _pos and _neg labels; not a sensor accuracy measure.",
              },
              "runner_sha256": digest(args.runner), "fixture_manifest_sha256": digest(args.fixtures / "manifest.json"),
              "baseline_runner_sha256": digest(args.baseline_runner) if args.baseline_runner else None,
              "metrics": metrics, "frozen_reference_comparison": parity}
    (args.out / "comparison.json").write_text(json.dumps(report, indent=2, allow_nan=False) + "\n")
    fields = [key for key, value in metrics[0].items() if not isinstance(value, dict)]
    with (args.out / "comparison.csv").open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields, extrasaction="ignore", lineterminator="\n")
        writer.writeheader()
        writer.writerows(metrics)
    print(f"Compared {len(metrics)} case/profile pairs; outputs in {args.out}")
    if any(item["unexpected_different_frames"] for item in parity):
        raise RuntimeError("Reference replay changed beyond the explicit initial neutral status")


def run(args):
    # Each campaign uses immutable executable copies. A concurrent build must
    # not silently compare different implementations under one binary hash.
    with tempfile.TemporaryDirectory(prefix="tiltmouse-comparison-") as directory:
        frozen = argparse.Namespace(**vars(args))
        for name in ("runner", "baseline_runner"):
            source = getattr(args, name)
            if source is None:
                continue
            source = source.resolve()
            before = digest(source)
            destination = Path(directory) / name
            shutil.copyfile(source, destination)
            destination.chmod(0o700)
            if digest(destination) != before or digest(source) != before:
                raise RuntimeError(f"Executable changed while freezing: {source}")
            setattr(frozen, name, destination)
        compare_frozen(frozen)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    gen = commands.add_parser("generate", help="Generate deterministic labelled fixtures")
    gen.add_argument("--out", type=Path, required=True)
    compare = commands.add_parser("run", help="Replay actual C modules and calculate metrics")
    compare.add_argument("--runner", type=Path, required=True)
    compare.add_argument("--fixtures", type=Path, required=True)
    compare.add_argument("--out", type=Path, required=True)
    compare.add_argument("--profiles", nargs="+", default=["reference", "precision", "rapid", "steady", "adaptive"])
    compare.add_argument("--touch", choices=["reference", "adaptive"], default="reference")
    compare.add_argument("--baseline-runner", type=Path)
    compare.add_argument("--plots", action="store_true")
    inspect = commands.add_parser("inspect", help="Plot raw input, reconstructed state and emitted motion")
    inspect.add_argument("--input", type=Path, required=True)
    inspect.add_argument("--result", type=Path, required=True)
    inspect.add_argument("--figure", type=Path, required=True)
    args = parser.parse_args()
    if args.command == "generate":
        generate(args.out)
        print(f"Generated {len(CASES)} fixtures in {args.out}")
    elif args.command == "inspect":
        inspect_trace(args.input, args.result, args.figure)
    else:
        if args.baseline_runner and ("reference" not in args.profiles or args.touch != "reference"):
            parser.error("baseline comparison requires the reference motion and touch profile")
        run(args)


if __name__ == "__main__":
    main()
