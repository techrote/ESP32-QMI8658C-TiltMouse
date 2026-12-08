#!/usr/bin/env python3
"""Decode saved TMR1 v1 diagnostic bytes; never open a device or acquire data.

Resynchronizes on magic, exact length, valid fields and CRC32. Source event
values are preserved as -1=fault, 0=no acquisition, +1=new acquisition. CSV
input timestamps therefore never refresh a sensor merely because another
diagnostic frame was captured. Source axes remain native and uncorrected.
"""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
import zlib

MAGIC = b"TMR1"
FRAME_SIZE = 124
FRAME = struct.Struct("<4sHHIBBbbQQQ3f3f7IbbBB2f4BIQI")
assert FRAME.size == FRAME_SIZE
FIELDS = [
    "magic", "size", "flags", "sequence", "profile", "touch_profile", "imu_event", "touch_event",
    "timestamp_us", "imu_timestamp_us", "touch_timestamp_us",
    "ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps",
    *[f"raw{i}" for i in range(1, 8)],
    "dx", "dy", "buttons", "report_due", "confidence_low", "confidence_high",
    "neutral_valid", "report_generated", "publish_motion", "publish_reason",
    "dropped_frames", "boot_timestamp_us", "crc32",
]
CSV_FIELDS = [
    "timestamp_us", "ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps",
    *[f"raw{i}" for i in range(1, 8)], "boot", "imu_valid", "touch_valid",
    "imu_timestamp_us", "touch_timestamp_us", "report_due", "boot_timestamp_us",
]
OBSERVATION_FIELDS = [
    "sequence", "timestamp_us", "profile", "touch_profile", "dx", "dy", "buttons",
    "report_due", "report_generated", "publish_motion", "publish_reason",
    "confidence_low", "confidence_high", "neutral_valid", "dropped_frames",
]


def new_stats():
    return {
        "schema": "tiltmouse.raw-capture.v1",
        "frame_bytes": FRAME_SIZE,
        "input_bytes": 0,
        "decoded_frames": 0,
        "discarded_bytes": 0,
        "trailing_bytes": 0,
        "truncated_frame": False,
        "bad_headers": 0,
        "bad_crc": 0,
        "bad_fields": 0,
        "sequence_gaps": 0,
        "duplicate_sequences": 0,
        "sequence_resets": 0,
        "nonmonotonic_device_time": 0,
        "nonfinite_frames": 0,
        "reported_dropped_frames_max": 0,
        "profile_frame_counts": {},
        "input_sha256": None,
        "evidence": "decoded saved diagnostic bytes; no physical quality or transport latency conclusion",
    }


def frames(source, stats, chunk_size=65536):
    """Keep at most one read chunk plus 123 retained bytes between reads."""
    if chunk_size < 1 or chunk_size > 1048576:
        raise ValueError("chunk_size must be in 1..1048576")
    buffer = bytearray()
    digest = hashlib.sha256()
    previous_sequence = None
    previous_time = None
    while True:
        chunk = source.read(chunk_size)
        if not chunk:
            break
        digest.update(chunk)
        stats["input_bytes"] += len(chunk)
        buffer.extend(chunk)
        while buffer:
            start = buffer.find(MAGIC)
            if start < 0:
                keep = min(len(buffer), len(MAGIC) - 1)
                discarded = len(buffer) - keep
                stats["discarded_bytes"] += discarded
                del buffer[:discarded]
                break
            if start:
                stats["discarded_bytes"] += start
                del buffer[:start]
            if len(buffer) < 8:
                break
            if struct.unpack_from("<H", buffer, 4)[0] != FRAME_SIZE:
                stats["bad_headers"] += 1
                stats["discarded_bytes"] += 1
                del buffer[0]
                continue
            if len(buffer) < FRAME_SIZE:
                break
            packet = bytes(buffer[:FRAME_SIZE])
            if zlib.crc32(packet[:120]) != struct.unpack_from("<I", packet, 120)[0]:
                stats["bad_crc"] += 1
                stats["discarded_bytes"] += 1
                del buffer[0]
                continue
            value = dict(zip(FIELDS, FRAME.unpack(packet)))
            if (value["flags"] & ~1 or value["imu_event"] not in (-1, 0, 1)
                    or value["touch_event"] not in (-1, 0, 1) or value["buttons"] > 3
                    or value["report_due"] not in (0, 1) or value["neutral_valid"] not in (0, 1)
                    or value["report_generated"] not in (0, 1)
                    or value["publish_motion"] > 2 or value["publish_reason"] > 7
                    or value["timestamp_us"] == 0):
                stats["bad_fields"] += 1
                stats["discarded_bytes"] += 1
                del buffer[0]
                continue
            del buffer[:FRAME_SIZE]
            sequence = value["sequence"]
            if previous_sequence is not None:
                advance = (sequence - previous_sequence) & 0xffffffff
                if advance == 0:
                    stats["duplicate_sequences"] += 1
                elif advance < 0x80000000:
                    stats["sequence_gaps"] += advance - 1
                else:
                    stats["sequence_resets"] += 1
            if previous_time is not None and value["timestamp_us"] <= previous_time:
                stats["nonmonotonic_device_time"] += 1
            previous_sequence = sequence
            previous_time = value["timestamp_us"]
            stats["decoded_frames"] += 1
            stats["reported_dropped_frames_max"] = max(stats["reported_dropped_frames_max"], value["dropped_frames"])
            floats = [value[key] for key in ("ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps", "confidence_low", "confidence_high")]
            stats["nonfinite_frames"] += not all(math.isfinite(number) for number in floats)
            profile = f"{value['profile']}:{value['touch_profile']}"
            stats["profile_frame_counts"][profile] = stats["profile_frame_counts"].get(profile, 0) + 1
            yield value
    stats["trailing_bytes"] = len(buffer)
    stats["truncated_frame"] = bool(buffer) and (buffer.startswith(MAGIC) or MAGIC.startswith(buffer))
    stats["input_sha256"] = digest.hexdigest()


def csv_number(value):
    return format(value, ".9g") if isinstance(value, float) else value


def decode_stream(source, destination, observations=None, chunk_size=65536):
    stats = new_stats()
    writer = csv.DictWriter(destination, fieldnames=CSV_FIELDS, lineterminator="\n")
    writer.writeheader()
    observer = None
    if observations is not None:
        observer = csv.DictWriter(observations, fieldnames=OBSERVATION_FIELDS, lineterminator="\n")
        observer.writeheader()
    for frame in frames(source, stats, chunk_size=chunk_size):
        row = {key: csv_number(frame[key]) for key in CSV_FIELDS if key in frame}
        row.update(boot=frame["flags"] & 1, imu_valid=frame["imu_event"], touch_valid=frame["touch_event"])
        writer.writerow(row)
        if observer is not None:
            observer.writerow({key: csv_number(frame[key]) for key in OBSERVATION_FIELDS})
    assert stats["input_bytes"] == stats["decoded_frames"] * FRAME_SIZE + stats["discarded_bytes"] + stats["trailing_bytes"]
    return stats


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="regular file containing saved diagnostic bytes")
    parser.add_argument("--output", required=True, type=Path, help="shared replay CSV")
    parser.add_argument("--metadata", type=Path, help="default: output path with .json suffix")
    parser.add_argument("--observations", type=Path, help="optional captured report/confidence CSV")
    parser.add_argument("--strict", action="store_true", help="fail on loss, corrupt/trailing bytes, sequence/time discontinuities or nonfinite values")
    args = parser.parse_args()
    if not args.input.is_file():
        parser.error("input must be an existing regular saved file; devices and pipes are not supported")
    metadata = args.metadata or args.output.with_suffix(".json")
    paths = [args.input.resolve(), args.output.resolve(), metadata.resolve()]
    if args.observations is not None:
        paths.append(args.observations.resolve())
    if len(set(paths)) != len(paths):
        parser.error("input, CSV, metadata and observation paths must be distinct")
    for destination in paths[1:]:
        destination.parent.mkdir(parents=True, exist_ok=True)
    with args.input.open("rb") as source, args.output.open("w", encoding="utf-8", newline="") as destination:
        if args.observations is not None:
            with args.observations.open("w", encoding="utf-8", newline="") as observations:
                stats = decode_stream(source, destination, observations)
        else:
            stats = decode_stream(source, destination)
    metadata.write_text(json.dumps(stats, indent=2) + "\n", encoding="utf-8")
    print(f"decoded {stats['decoded_frames']} frames; gaps={stats['sequence_gaps']}, discarded={stats['discarded_bytes']} bytes, trailing={stats['trailing_bytes']} bytes")
    errors = any(stats[key] for key in (
        "discarded_bytes", "trailing_bytes", "bad_headers", "bad_crc", "bad_fields",
        "sequence_gaps", "duplicate_sequences", "sequence_resets", "nonmonotonic_device_time",
        "nonfinite_frames", "reported_dropped_frames_max",
    ))
    return 2 if stats["decoded_frames"] == 0 or args.strict and errors else 0


if __name__ == "__main__":
    sys.exit(main())
