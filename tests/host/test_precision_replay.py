#!/usr/bin/env python3
"""Exercise CSV fault boundaries and actual streaming pipeline semantics."""

import csv
import io
from pathlib import Path
import subprocess
import sys
import unittest

RUNNER = Path(sys.argv[1]).resolve()
sys.argv = [sys.argv[0]]
HEADER = ["timestamp_us", "ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps",
          *[f"raw{i}" for i in range(1, 8)], "boot", "imu_valid", "touch_valid"]


def encode(rows, header=HEADER):
    stream = io.StringIO()
    writer = csv.writer(stream, lineterminator="\n")
    writer.writerow(header)
    writer.writerows(rows)
    return stream.getvalue()


def stationary(count=400):
    return [[(i + 1) * 4000, 0, 0, -1, -1.9, 10.3, -0.83,
             *([10000] * 7), 0, 1, int(i % 2 == 0)] for i in range(count)]


def invoke(text, *args):
    return subprocess.run([str(RUNNER), "--input", "-", "--output", "-", *args],
                          input=text, capture_output=True, text=True, timeout=15)


class ReplayTests(unittest.TestCase):
    def test_streaming_stationary_and_repeatability(self):
        data = encode(stationary())
        first = invoke(data, "--profile", "precision")
        second = invoke(data, "--profile", "precision")
        self.assertEqual(first.returncode, 0, first.stderr)
        self.assertEqual(first.stdout, second.stdout)
        rows = list(csv.DictReader(io.StringIO(first.stdout)))
        self.assertEqual(len(rows), 400)
        self.assertEqual(rows[-1]["neutral_valid"], "1")
        self.assertEqual(rows[-1]["bias_ready"], "1")
        self.assertEqual(rows[-1]["cursor_x"], "0")
        self.assertEqual(rows[-1]["cursor_y"], "0")

    def test_no_acquisition_does_not_refresh_and_faults_release(self):
        rows = stationary()
        for row in rows[340:]:
            row[15] = 0
            row[16] = 0
        result = invoke(encode(rows), "--profile", "adaptive", "--touch", "adaptive")
        self.assertEqual(result.returncode, 0, result.stderr)
        output = list(csv.DictReader(io.StringIO(result.stdout)))
        self.assertEqual(output[330]["neutral_valid"], "1")
        self.assertEqual(output[-1]["neutral_valid"], "0")
        self.assertEqual(output[-1]["touch_valid"], "0")
        self.assertEqual(output[-1]["accepted_buttons"], "0")

    def test_explicit_nonfinite_fault_is_preserved_and_safe(self):
        rows = stationary()
        rows[350][4] = "nan"
        result = invoke(encode(rows))
        self.assertEqual(result.returncode, 0, result.stderr)
        output = list(csv.DictReader(io.StringIO(result.stdout)))
        self.assertGreater(int(output[-1]["imu_errors"]), 0)
        self.assertEqual(output[-1]["cursor_x"], "0")

    def test_malformed_inputs_fail_closed(self):
        row = stationary(1)[0]
        bad = [encode([row], HEADER[:-1]), encode([row], HEADER[:-1] + ["boot"]),
               "x" * 4096 + "\n", encode([row + [0]])]
        for index, value in ((0, "-1"), (0, "18446744073709551616"),
                             (1, "1e999"), (1, "nonsense"), (7, "4294967296"),
                             (14, "-1"), (15, "2")):
            changed = list(row)
            changed[index] = value
            bad.append(encode([changed]))
        for data in bad:
            with self.subTest(data=data[:70]):
                result = invoke(data)
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn("replayed ", result.stderr)

    def test_profile_and_optional_clock_contract(self):
        self.assertNotEqual(invoke(encode(stationary(1)), "--profile", "invented").returncode, 0)
        rows = [row + [row[0] - 200, row[0] - 100, row[0] - 300, int(i % 2 == 0)]
                for i, row in enumerate(stationary())]
        header = HEADER + ["imu_timestamp_us", "touch_timestamp_us", "boot_timestamp_us", "report_due"]
        result = invoke(encode(rows, header))
        self.assertEqual(result.returncode, 0, result.stderr)
        output = list(csv.DictReader(io.StringIO(result.stdout)))
        self.assertEqual(output[-1]["neutral_valid"], "1")
        self.assertEqual(output[-1]["cursor_x"], "0")


if __name__ == "__main__":
    unittest.main()
