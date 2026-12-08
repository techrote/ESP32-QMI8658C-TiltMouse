#!/usr/bin/env python3
"""Independent C/Python framing, resynchronization and replay-schema checks."""
import csv
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("decode_capture", ROOT / "tools/decode_capture.py")
DECODER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(DECODER)


def packet(sequence, timestamp, imu_event=1, touch_event=1, dropped=0, accel=0.25,
           generated=1, motion=None, reason=0):
    if motion is None:
        motion = 1 if generated else 0
    content = struct.pack(
        "<4sHHIBBbbQQQ3f3f7IbbBB2f4BIQ", b"TMR1", 124, 1, sequence,
        2, 1, imu_event, touch_event, timestamp, timestamp - 1, timestamp - 2,
        accel, -0.5, -1.0, 1.0, 2.0, -3.0, *range(100, 107),
        -127, 127, 3, 1, 0.25, 0.75, 1, generated, motion, reason, dropped, timestamp - 100,
    )
    return content + struct.pack("<I", zlib.crc32(content))


def decode(content, chunk_size=65536):
    output = io.StringIO()
    observations = io.StringIO()
    stats = DECODER.decode_stream(io.BytesIO(content), output, observations, chunk_size=chunk_size)
    assert stats["input_sha256"] == hashlib.sha256(content).hexdigest()
    assert stats["input_bytes"] == stats["decoded_frames"] * 124 + stats["discarded_bytes"] + stats["trailing_bytes"]
    return list(csv.DictReader(io.StringIO(output.getvalue()))), list(csv.DictReader(io.StringIO(observations.getvalue()))), stats


def main():
    c_test = Path(sys.argv[1]).resolve()
    actual = subprocess.check_output([str(c_test), "--emit"])
    assert len(actual) == 124
    assert actual[:4] == b"TMR1"
    assert struct.unpack_from("<I", actual, 120)[0] == 0x1cfab6f1
    for chunk_size in (1, 2, 3, 4, 7, 64, 124, 125):
        rows, observations, stats = decode(actual, chunk_size)
        assert stats["decoded_frames"] == 1 and stats["discarded_bytes"] == 0
        assert stats["trailing_bytes"] == 0 and stats["bad_crc"] == 0
        assert rows[0]["timestamp_us"] == str(0x0102030405060708)
        assert rows[0]["imu_timestamp_us"] == str(0x1112131415161718)
        assert rows[0]["touch_timestamp_us"] == str(0x2122232425262728)
        assert rows[0]["boot_timestamp_us"] == str(0x3132333435363738)
        assert [rows[0][key] for key in ("ax_g", "ay_g", "az_g")] == ["0.25", "-0.5", "-1"]
        assert rows[0]["imu_valid"] == "1" and rows[0]["touch_valid"] == "-1"
        assert rows[0]["raw7"] == "106" and rows[0]["boot"] == "1"
        assert observations[0]["sequence"] == str(0x12345678)
        assert observations[0]["dx"] == "-127" and observations[0]["dy"] == "127"
        assert observations[0]["confidence_high"] == "0.75"
        assert observations[0]["report_generated"] == "1"
        assert observations[0]["publish_motion"] == "2"
        assert observations[0]["publish_reason"] == "4"
        assert stats["reported_dropped_frames_max"] == 16

    source = packet(0, 1000, 0, -1, generated=0) + packet(1, 5000, 1, 0)
    rows, observations, stats = decode(source, 13)
    assert [row["imu_valid"] for row in rows] == ["0", "1"]
    assert [row["touch_valid"] for row in rows] == ["-1", "0"]
    assert [row["report_due"] for row in rows] == ["1", "1"]
    assert [row["boot_timestamp_us"] for row in rows] == ["900", "4900"]
    assert [row["report_generated"] for row in observations] == ["0", "1"]
    assert [row["publish_motion"] for row in observations] == ["0", "1"]
    assert "report_generated" not in rows[0]
    assert stats["sequence_gaps"] == 0

    damaged = bytearray(packet(1, 5000))
    damaged[50] ^= 0x40
    source = b"noise" + packet(0, 1000) + damaged + packet(2, 9000)[:13] + packet(3, 13000) + packet(4, 17000)[:40]
    for chunk_size in (1, 7, 31, 65536):
        rows, observations, stats = decode(source, chunk_size)
        assert [row["sequence"] for row in observations] == ["0", "3"]
        assert len(rows) == 2 and stats["bad_crc"] >= 2
        assert stats["sequence_gaps"] == 2
        assert stats["discarded_bytes"] == 142
        assert stats["trailing_bytes"] == 40 and stats["truncated_frame"]

    for offset, value in ((6, 2), (14, 2), (15, 254), (94, 4), (95, 2), (104, 2), (105, 2), (106, 3), (107, 8)):
        invalid = bytearray(packet(0, 1000))
        invalid[offset] = value
        struct.pack_into("<I", invalid, 120, zlib.crc32(invalid[:120]))
        _, observations, stats = decode(invalid + packet(1, 5000))
        assert [row["sequence"] for row in observations] == ["1"]
        assert stats["bad_fields"] == 1 and stats["discarded_bytes"] == 124
    invalid = bytearray(packet(0, 1000))
    struct.pack_into("<H", invalid, 4, 123)
    _, observations, stats = decode(invalid + packet(1, 5000))
    assert len(observations) == 1 and stats["bad_headers"] == 1

    source = packet(0xffffffff, 1000) + packet(0, 5000) + packet(3, 9000) + packet(3, 9000) + packet(1, 100)
    _, observations, stats = decode(source)
    assert len(observations) == 5
    assert stats["sequence_gaps"] == 2 and stats["duplicate_sequences"] == 1
    assert stats["sequence_resets"] == 1 and stats["nonmonotonic_device_time"] == 2
    rows, _, stats = decode(packet(0, 1000, accel=float("nan")))
    assert rows[0]["ax_g"] == "nan" and stats["nonfinite_frames"] == 1
    _, _, stats = decode(b"TMR")
    assert stats["decoded_frames"] == 0 and stats["trailing_bytes"] == 3 and stats["truncated_frame"]

    with tempfile.TemporaryDirectory(prefix="tm-raw-capture-") as directory:
        root = Path(directory)
        source_path, output_path = root / "capture.bin", root / "decoded.csv"
        observations_path = root / "observed.csv"
        source_path.write_bytes(packet(0, 1000))
        command = [sys.executable, str(ROOT / "tools/decode_capture.py"), str(source_path),
                   "--output", str(output_path), "--observations", str(observations_path), "--strict"]
        result = subprocess.run(command, capture_output=True, text=True, check=False)
        assert result.returncode == 0, result.stderr
        assert json.loads(output_path.with_suffix(".json").read_text())["decoded_frames"] == 1
        assert observations_path.is_file()
        source_path.write_bytes(packet(0, 1000) + b"TMR")
        result = subprocess.run(command, capture_output=True, text=True, check=False)
        assert result.returncode == 2
        source_path.write_bytes(b"garbage")
        result = subprocess.run(command[:-1], capture_output=True, text=True, check=False)
        assert result.returncode == 2
        result = subprocess.run([sys.executable, str(ROOT / "tools/decode_capture.py"), str(root),
                                 "--output", str(output_path)], capture_output=True, text=True, check=False)
        assert result.returncode == 2
    print("raw capture C/Python golden vector, tri-state replay, resynchronization and strict boundary passed")


if __name__ == "__main__":
    main()
