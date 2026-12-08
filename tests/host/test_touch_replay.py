#!/usr/bin/env python3
"""Validate the independent raw-pin instrument's fail-closed CSV boundary."""
import csv
import io
from pathlib import Path
import subprocess
import sys
import tempfile

HEADER = "timestamp_us,raw1,raw2,raw3,raw4,raw5,raw6,raw7,touch_valid,expected_groups\n"
ROW = "8000,10000,10000,10000,10000,10000,10000,10000,1,0\n"


def main():
    executable = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="tm-touch-replay-") as directory:
        fixture = Path(directory) / "trace.csv"

        def run(content):
            fixture.write_text(content, encoding="utf-8")
            return subprocess.run([str(executable), str(fixture)], capture_output=True, text=True, check=False)

        result = run(HEADER + ROW)
        assert result.returncode == 0, result.stderr
        rows = list(csv.DictReader(io.StringIO(result.stdout)))
        assert [row["profile"] for row in rows] == ["reference", "adaptive"]
        assert all(row["groups"] == "0" and row["input_valid"] == "1" for row in rows)
        for bad in (
            HEADER,
            ROW,
            HEADER + ROW + ROW,
            HEADER + ROW.replace("8000", "0", 1),
            HEADER + ROW.replace("10000", "4294967296", 1),
            HEADER + ROW.replace("8000", "18446744073709551616", 1),
            HEADER + ROW.replace("10000", "-1", 1),
            HEADER + ROW.replace("10000", "1e4", 1),
            HEADER + ROW.replace(",1,0", ",1,4"),
            HEADER + ROW.replace(",1,0", ",2,0"),
            HEADER + ROW.replace(",10000", ",", 1),
            HEADER + ROW.rstrip() + ",0\n",
            HEADER + ROW.rstrip() + "\r,0\n",
            HEADER + "8" * 600 + "\n",
        ):
            assert run(bad).returncode != 0, bad

        # Sentinel values are represented as invalid measurements, not parser
        # errors, allowing exact fault observations to be replayed.
        for raw in ("0", "4294967295"):
            result = run(HEADER + ROW.replace("10000", raw, 1))
            assert result.returncode == 0, result.stderr
            rows = list(csv.DictReader(io.StringIO(result.stdout)))
            assert all(row["input_valid"] == "0" and row["groups"] == "0" for row in rows)
    print("touch replay schema and invalid-counter boundaries passed")


if __name__ == "__main__":
    main()
