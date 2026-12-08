#!/usr/bin/env python3
"""Actual target main -> saved TMR1 -> decoder -> independent C replay.

This checks logical generation and neutral state, never claims host delivery.
The fixture's eight dropped HID publications deliberately differ from replay's
ready sink. Driver recovery counters are outside the captured input contract.
"""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def run(command):
    result = subprocess.run(command, capture_output=True, text=True, check=False)
    assert result.returncode == 0, (command, result.returncode, result.stdout, result.stderr)
    return result


def read_csv(path):
    with path.open(encoding="utf-8", newline="") as source:
        return list(csv.DictReader(source))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("replay", type=Path)
    parser.add_argument("--profile", default="reference")
    parser.add_argument("--touch", default="reference")
    parser.add_argument("--speed-percent")
    parser.add_argument("--deadzone-deg")
    parser.add_argument("--exponent")
    args = parser.parse_args()
    capture, replay = str(args.capture.resolve()), str(args.replay.resolve())
    tuning = []
    for option in ("speed_percent", "deadzone_deg", "exponent"):
        value = getattr(args, option)
        if value is not None:
            tuning.extend(["--" + option.replace("_", "-"), value])
    with tempfile.TemporaryDirectory(prefix="tm-capture-roundtrip-") as directory:
        root = Path(directory)
        binary = root / "saved.bin"
        decoded, observed, reconstructed = (root / name for name in (
            "inputs.csv", "observed.csv", "reconstructed.csv"))
        run([capture, "--dump-capture", str(binary)])
        assert binary.stat().st_size == 850 * 124
        run([sys.executable, str(ROOT / "tools/decode_capture.py"), str(binary),
             "--output", str(decoded), "--observations", str(observed), "--strict"])
        metadata = json.loads(decoded.with_suffix(".json").read_text(encoding="utf-8"))
        assert metadata["decoded_frames"] == 850
        assert metadata["discarded_bytes"] == metadata["trailing_bytes"] == 0
        assert metadata["sequence_gaps"] == metadata["reported_dropped_frames_max"] == 0
        command = [replay, "--profile", args.profile, "--touch", args.touch,
                   "--input", str(decoded)]
        run([*command, "--output", str(reconstructed), *tuning])
        inputs, observations, results = map(read_csv, (decoded, observed, reconstructed))
        assert len(inputs) == len(observations) == len(results) == 850
        assert observations[0]["sequence"] == "0"
        generated_count = 0
        dropped_count = 0
        for index, (source, actual, expected) in enumerate(zip(inputs, observations, results)):
            assert int(actual["sequence"]) == index
            assert source["timestamp_us"] == actual["timestamp_us"] == expected["timestamp_us"]
            assert actual["report_generated"] == expected["generated"], (index, "generated", actual, expected)
            assert actual["neutral_valid"] == expected["neutral_valid"], (index, "neutral", actual, expected)
            for captured, replayed in (("confidence_low", "group_1_3_confidence"),
                                       ("confidence_high", "group_5_7_confidence")):
                assert float(actual[captured]) == float(expected[replayed]), (index, captured, actual, expected)
            for axis in ("dx", "dy"):
                assert actual[axis] == expected[axis], (index, axis, actual, expected)
            generated = expected["generated"] == "1"
            # Replay's buttons column is retained last logical state even on a
            # row without generation. Capture explicitly zeros absent reports.
            logical_buttons = expected["buttons"] if generated else "0"
            assert actual["buttons"] == logical_buttons, (index, "buttons", actual, expected)
            if generated:
                generated_count += 1
                assert actual["publish_motion"] in ("1", "2")
                if actual["publish_motion"] == "2":
                    dropped_count += 1
                    assert actual["publish_reason"] == "4"
            else:
                assert actual["publish_motion"] == actual["publish_reason"] == "0"
            assert int(source["boot_timestamp_us"]) < int(source["timestamp_us"])
        assert generated_count == 396 and dropped_count == 8
        if tuning:
            untuned = root / "untuned.csv"
            run([*command, "--output", str(untuned)])
            preset = read_csv(untuned)
            assert any((original["dx"], original["dy"]) != (tuned["dx"], tuned["dy"])
                       for original, tuned in zip(preset, results)), "tuning must change observable motion"
        print(f"capture roundtrip ({args.profile}, tuning={bool(tuning)}): 850 frames, 396 generated reports, neutral flags and touch confidence match exactly; eight synchronous publication drops remain observations")


if __name__ == "__main__":
    main()
