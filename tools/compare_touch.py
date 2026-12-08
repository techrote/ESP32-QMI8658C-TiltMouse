#!/usr/bin/env python3
"""Deterministic raw-pin comparison using the actual C touch implementation.

All generated traces are synthetic engineering fixtures, not captured touch
data. The archived TM-008 evidence does not contain full-rate raw-pin traces.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import subprocess

SCHEMA = ["timestamp_us", *[f"raw{i}" for i in range(1, 8)], "touch_valid", "expected_groups"]
DT_US = 8000
BASE = 10000


def scenarios():
    cases = {}

    def case(name, description, warmup=True, startup=None):
        rows = []

        def append(count, raw=None, expected=0, valid=1):
            for i in range(count):
                values = raw(i) if callable(raw) else raw
                values = [BASE] * 7 if values is None else list(values)
                rows.append([(len(rows) + 1) * DT_US, *values, valid, expected])

        if warmup:
            append(40, startup)
        cases[name] = {"description": description, "rows": rows}
        return append

    def pins(common=0, low=0, high=0, reference=None):
        values = [BASE + common + low] * 3 + [BASE + common] + [BASE + common + high] * 3
        if reference is not None:
            values[3] = BASE + reference
        return values

    add = case("quiet_noise", "Independent bounded idle noise, 48 seconds.")
    add(6000, lambda i: [BASE + ((i * 7 + pin * 3) % 11) - 5 for pin in range(7)])

    add = case("common_mode_step", "Uniform 0.8% shared response with no intended button.")
    add(125, pins(common=80))
    add(40)

    add = case("common_mode_ramp", "Shared drift ramp from 0 to 1%, then return.")
    add(250, lambda i: pins(common=i * 100 // 249))
    add(125, pins(common=100))
    add(125)

    add = case("local_under_common", "Local independent contacts on a uniform 0.8% disturbance.")
    add(40, pins(common=80))
    local = pins(common=80)
    local[0] += 200
    add(125, local, 1)
    local = list(local)
    local[4] += 200
    add(125, local, 3)
    add(40, pins(common=80))
    add(40)

    add = case("coupled_high_group", "GPIO5..7 contact plus lesser row coupling through GPIO1..4.")
    add(125, pins(common=70, high=200), 2)
    add(40)

    add = case("simultaneous_local", "Strong one-pin low contact and moderate two-pin high contact.")
    values = pins()
    values[0] += 150
    values[4] += 80
    values[5] += 80
    add(125, values, 3)
    add(40)

    add = case("simultaneous_broad", "Both whole groups touched; GPIO4 remains quiet.")
    add(125, pins(low=140, high=140), 3)
    add(40)

    add = case("ambiguous_both", "Negative control: desired both-held produces identical signal on all seven pins.")
    add(125, pins(common=150), 3)
    add(40)

    add = case("overrange_shared", "Synthetic uniform 4% excursion; cannot be classified as real wet contact.")
    add(125, pins(common=400))
    add(40)

    add = case("single_sample_impulses", "Isolated one-frame 5% spikes must not click.")
    add(200, lambda i: [BASE + (500 if pin == 0 and i % 4 == 0 else 0) for pin in range(7)])
    add(40)

    add = case("two_sample_noise", "Negative control: two-frame local pulses are indistinguishable from deliberate short taps.")
    add(200, lambda i: pins(low=80 if i % 4 < 2 else 0))
    add(40)

    add = case("slow_idle_drift", "Small 0.2% environmental drift over eight seconds.")
    add(1000, lambda i: pins(common=i // 50))
    add(125, pins(common=20))

    add = case("fault_while_held", "A fault releases; continued contact and pressure changes must not synthesize a second press.")
    values = pins()
    values[0] += 200
    add(125, values, 1)
    add(1, values, 0, valid=0)
    add(16, values)
    stronger = list(values)
    stronger[0] += 200
    add(50, stronger)
    add(40)
    add(125, values, 1)
    add(40)

    add = case("unstable_startup", "Calibration receives moving contact, followed by a stable untouched window.", warmup=False)
    add(100, lambda i: [BASE + (100 if pin == 1 and i % 2 else 0) for pin in range(7)])
    add(100)
    values = pins()
    values[0] += 200
    add(125, values, 1)
    add(40)

    values = pins()
    values[0] += 150
    add = case("held_at_startup", "Negative observability control: static startup contact is learned as baseline without emitting a click.", startup=values)
    add(125, values)
    add(500)
    add(125, values, 1)
    add(40)

    add = case("gpio4_only", "Strong separator-only contact has no button authority.")
    values = pins()
    values[3] += 30000
    add(125, values)
    add(40)

    add = case("long_both_hold", "50 seconds of both-held input; release without baseline absorption.")
    add(6250, pins(low=140, high=140), 3)
    add(40)
    return cases


def analyze(rows):
    false_edges = 0
    false_active = 0
    missing_active = 0
    previous = 0
    for row in rows:
        actual, desired = int(row["groups"]), int(row["expected_groups"])
        false_edges += (actual & ~previous & ~desired & 3).bit_count()
        false_active += bool(actual & ~desired & 3)
        missing_active += bool(desired & ~actual & 3)
        previous = actual
    delays = []
    missed = 0
    for bit in (1, 2):
        was_desired = False
        for i, row in enumerate(rows):
            desired = bool(int(row["expected_groups"]) & bit)
            if desired and not was_desired:
                matched = False
                for later in rows[i:]:
                    if not int(later["expected_groups"]) & bit:
                        break
                    if int(later["groups"]) & bit:
                        delays.append((int(later["timestamp_us"]) - int(row["timestamp_us"])) / 1000)
                        matched = True
                        break
                missed += not matched
            was_desired = desired
    ready = next((int(row["timestamp_us"]) / 1000 for row in rows if row["armed"] == "1"), None)
    return {
        "false_press_edges": false_edges,
        "false_active_ms": false_active * DT_US / 1000,
        "missing_active_ms": missing_active * DT_US / 1000,
        "missed_intended_presses": missed,
        "max_matching_state_delay_ms": max(delays) if delays else None,
        "first_armed_ms": ready,
        "invalid_frames": sum(row["input_valid"] == "0" for row in rows),
        "max_common_mode_ratio": max(float(row["common_mode_ratio"]) for row in rows),
    }


def plot(results, output):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    names = ["common_mode_step", "coupled_high_group", "ambiguous_both", "fault_while_held"]
    figure, axes = plt.subplots(4, 1, figsize=(10, 9), constrained_layout=True)
    for axis, name in zip(axes, names):
        profiles = results[name]["rows"]
        baseline = profiles["reference"]
        axis.step([int(row["timestamp_us"]) / 1e6 for row in baseline],
                  [int(row["expected_groups"]) for row in baseline],
                  where="post", color="#111111", linewidth=3, alpha=0.35, label="intended safe state")
        for profile, color, style in (("reference", "#d55e00", "--"), ("adaptive", "#0072b2", "-")):
            rows = profiles[profile]
            axis.step([int(row["timestamp_us"]) / 1e6 for row in rows],
                      [int(row["groups"]) for row in rows], where="post",
                      color=color, linestyle=style, linewidth=1.7, label=profile)
        axis.set_title(name.replace("_", " "))
        axis.set_yticks([0, 1, 2, 3], ["up", "GPIO1–3", "GPIO5–7", "both"])
        axis.set_ylim(-0.15, 3.15)
        axis.grid(alpha=0.2)
        axis.set_xlabel("synthetic device time (s)")
    axes[0].legend(loc="upper right")
    figure.suptitle("Synthetic raw-pin comparison — no physical touch acceptance", fontsize=13)
    figure.savefig(output / "touch-comparison.svg")
    figure.savefig(output / "touch-comparison.png", dpi=160)
    plt.close(figure)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--replay", required=True, type=Path, help="compiled touch_replay executable")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--plot", action="store_true", help="requires matplotlib; data generation uses only the standard library")
    parser.add_argument("--check", action="store_true", help="check the specified safety and preservation scenarios")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    executable = args.replay.resolve()
    results = {}
    metrics = []
    manifest = {
        "schema": "tiltmouse.touch-comparison.v1",
        "evidence_kind": "deterministic synthetic; no archived raw-pin capture is available",
        "sample_period_us": DT_US,
        "physical_group_order": ["GPIO1..3", "GPIO5..7"],
        "canonical_owner_mapping": {"left": "GPIO5..7", "right": "GPIO1..3"},
        "replay_executable_sha256": hashlib.sha256(executable.read_bytes()).hexdigest(),
        "metric_definition": {
            "false_press_edges": "newly asserted physical group bits absent from intended safe output",
            "false_active_ms": "sample time with any extra group, including release debounce",
            "missing_active_ms": "sample time with any missing intended group, including press debounce",
            "max_matching_state_delay_ms": "first matching state after intended rising edge, sampled at 8 ms; not host latency",
            "first_armed_ms": "synthetic device time of first armed frame; not physical startup time",
        },
        "scenarios": [],
    }
    root = Path(__file__).resolve().parents[1]
    manifest["source_files_sha256"] = {
        relative: hashlib.sha256((root / relative).read_bytes()).hexdigest()
        for relative in (
            "components/touch_buttons/touch_buttons.c",
            "components/touch_buttons/include/tiltmouse/touch_buttons.h",
            "tools/touch_replay.c",
            "tools/compare_touch.py",
        )
    }
    for name, case in scenarios().items():
        source = args.output / f"{name}.raw.csv"
        with source.open("w", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream, lineterminator="\n")
            writer.writerow(SCHEMA)
            writer.writerows(case["rows"])
        destination = args.output / f"{name}.comparison.csv"
        with destination.open("w", encoding="utf-8", newline="") as stream:
            subprocess.run([str(executable), str(source)], stdout=stream, check=True)
        by_profile = {profile: [] for profile in ("reference", "adaptive")}
        metric_fields = ("timestamp_us", "expected_groups", "groups", "armed", "input_valid", "common_mode_ratio")
        with destination.open(encoding="utf-8", newline="") as stream:
            for row in csv.DictReader(stream):
                by_profile[row["profile"]].append({field: row[field] for field in metric_fields})
        results[name] = {}
        if args.plot and name in ("common_mode_step", "coupled_high_group", "ambiguous_both", "fault_while_held"):
            results[name]["rows"] = by_profile
        for profile, samples in by_profile.items():
            metric = {"scenario": name, "profile": profile, **analyze(samples)}
            results[name][profile] = metric
            metrics.append(metric)
        manifest["scenarios"].append({
            "name": name,
            "description": case["description"],
            "samples": len(case["rows"]),
            "raw_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
            "comparison_sha256": hashlib.sha256(destination.read_bytes()).hexdigest(),
        })
    if args.check:
        assert results["common_mode_step"]["reference"]["false_press_edges"] == 2
        assert results["common_mode_step"]["adaptive"]["false_press_edges"] == 0
        assert results["coupled_high_group"]["adaptive"]["false_press_edges"] == 0
        assert results["simultaneous_local"]["adaptive"]["missed_intended_presses"] == 0
        assert results["simultaneous_broad"]["adaptive"]["missed_intended_presses"] == 0
        assert results["fault_while_held"]["adaptive"]["false_press_edges"] == 0
        assert results["fault_while_held"]["adaptive"]["missed_intended_presses"] == 0
        assert results["gpio4_only"]["adaptive"]["false_press_edges"] == 0
        assert results["long_both_hold"]["adaptive"]["missing_active_ms"] == 8
        assert results["quiet_noise"]["adaptive"]["false_press_edges"] == 0
    with (args.output / "touch-metrics.csv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(metrics[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(metrics)
    manifest["metrics"] = metrics
    (args.output / "touch-comparison.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    if args.plot:
        plot(results, args.output)
    print(f"Compared {len(results)} synthetic touch scenarios; metrics in {args.output / 'touch-metrics.csv'}")


if __name__ == "__main__":
    main()
