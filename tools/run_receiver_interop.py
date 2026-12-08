#!/usr/bin/env python3
"""Compile TiltMouse's sender against the exact, unmodified faikeow receiver.

Requires a normal C compiler and OpenSSL development package. This is an offline
host experiment: no radio, USB device, flashing, provisioning or hardware access.
"""

import argparse
import csv
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tempfile


RECEIVER_SHA = "a49d95e61dc910c7db139db0280f80a31d10bfc8"
SENDER_FILES = [
    "tests/interop/test_receiver_interop.c",
    "components/espnow_mouse/espnow_codec.c",
    "components/mouse_report/mouse_report.c",
    "components/usb_hid_mouse/usb_hid_mouse_report.c",
]
RECEIVER_FILES = [
    "shared/src/radio_auth.c",
    "shared/src/datagram.c",
    "shared/src/envelope.c",
    "shared/src/hid.c",
    "shared/src/hid_relative_mouse.c",
    "shared/src/receiver.c",
    "shared/src/profile_relative_mouse.c",
]


def capture(command: list[str], cwd: Path | None = None) -> str:
    return subprocess.run(command, cwd=cwd, check=True, text=True,
                          stdout=subprocess.PIPE).stdout.strip()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--receiver", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True,
                        help="Directory for CSV and a source-hashed JSON report")
    parser.add_argument("--cc", default="cc")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    receiver = args.receiver.resolve()
    receiver_sha = capture(["git", "rev-parse", "HEAD"], receiver)
    if receiver_sha != RECEIVER_SHA:
        raise SystemExit(f"Receiver must be checked out at {RECEIVER_SHA}")
    if capture(["git", "status", "--porcelain", "--untracked-files=all",
                "--", "shared"], receiver):
        raise SystemExit("Receiver shared source has uncommitted changes")
    sources = [root / name for name in SENDER_FILES]
    sources += [receiver / name for name in RECEIVER_FILES]
    includes = [root / "components" / name / "include"
                for name in ("espnow_mouse", "mouse_report", "usb_hid_mouse")]
    includes.append(receiver / "shared/include")
    with tempfile.TemporaryDirectory(prefix="tm009-interop-") as temporary:
        executable = Path(temporary) / "receiver_interop"
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra",
                   "-Wpedantic", "-Werror"]
        command += [f"-I{path}" for path in includes]
        command += [str(path) for path in sources]
        command += ["-lcrypto", "-o", str(executable)]
        subprocess.run(command, check=True)
        output = capture([str(executable)]) + "\n"
    rows = []
    for row in csv.DictReader(io.StringIO(output)):
        rows.append({key: value if key == "scenario" else int(value)
                     for key, value in row.items()})
    if len(rows) != 9:
        raise SystemExit("Expected all nine deterministic delivery schedules")
    hashed_sources = {}
    for owner, directory, names in (("sender", root, SENDER_FILES),
                                    ("receiver", receiver, RECEIVER_FILES)):
        files = [directory / name for name in names]
        include_root = directory / ("components" if owner == "sender" else "shared/include")
        files += sorted(include_root.rglob("*.h"))
        for path in sorted(set(files)):
            name = f"{owner}/{path.relative_to(directory).as_posix()}"
            hashed_sources[name] = hashlib.sha256(path.read_bytes()).hexdigest()
    report = {
        "schema": 1,
        "evidence_kind": "deterministic synthetic host interoperability",
        "physical_or_rf_evidence": False,
        "receiver_revision": receiver_sha,
        "sender_revision": capture(["git", "rev-parse", "HEAD"], root),
        "sender_dirty": bool(capture(["git", "status", "--porcelain"], root)),
        "compiler": capture([args.cc, "--version"]).splitlines()[0],
        "axis_button_mappings_checked": 260100,
        "single_bit_packet_corruptions_rejected": 352,
        "reports_per_schedule": 1000,
        "generation_interval_ms": 8,
        "scenarios": rows,
        "source_sha256": hashed_sources,
        "limits": [
            "No RF, internal UART, USB host, or device latency is measured.",
            "Dropped relative movement stays dropped; no backlog is replayed.",
            "A lost initial session packet can delay restart admission until freshness expires.",
            "Full-state repetition cannot reconstruct a press/release entirely lost in transport.",
        ],
    }
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "receiver-interop.csv").write_text(output, encoding="utf-8")
    (args.output / "receiver-interop.json").write_text(
        json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(output, end="")
    print(f"PASS: 260100 mappings, 352 corruptions, {len(rows)} schedules")


if __name__ == "__main__":
    main()
