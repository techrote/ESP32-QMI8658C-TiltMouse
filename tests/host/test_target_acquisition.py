#!/usr/bin/env python3
"""Unit contracts plus optional repeatability checks using the actual C runner."""

import argparse
import csv
from dataclasses import replace
import itertools
import math
from pathlib import Path
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import target_acquisition as instrument


RUNNER = None


class ControllerContracts(unittest.TestCase):
    def test_inverse_is_reference_curve_and_obeys_physical_direction(self):
        model = instrument.Model()
        for target in (-600, -120, -24, -6, 6, 24, 120, 600):
            velocity, roll = instrument.command(model, target, 2, 0)
            normalized = (abs(roll) - 3) / 32
            original_velocity = math.copysign(900 * normalized ** 1.6, -roll)
            self.assertAlmostEqual(velocity, original_velocity, places=9)
            self.assertLessEqual(abs(roll), 35)
            self.assertEqual(instrument.command(model, target, 2, target), (0.0, 0.0))

    def test_motor_and_sensor_gyro_are_kinematically_coherent(self):
        model = instrument.Model()
        roll = integrated_rate = 0.0
        moved = False
        commands = [-35] * 40 + [35] * 60 + [0] * 40
        for index, requested in enumerate(commands, start=1):
            previous = roll
            roll, rate = instrument.motor_step(model, roll, requested)
            row = instrument.sensor_row(model, index, roll, rate, 6, 2, "control")
            integrated_rate += (row["gx_dps"] - instrument.BIAS_DPS[0]) * 0.004
            self.assertAlmostEqual(integrated_rate, roll, places=10)
            self.assertAlmostEqual((roll - previous) / 0.004, rate, places=10)
            self.assertLessEqual(abs(rate), 240 + 1e-10)
            self.assertAlmostEqual(row["ax_g"] ** 2 + row["ay_g"] ** 2 + row["az_g"] ** 2, 1)
            self.assertAlmostEqual(math.degrees(math.atan2(-row["ay_g"], -row["az_g"])), roll)
            self.assertEqual(row["touch_valid"], row["report_due"])
            self.assertEqual(row["report_due"], int(index % 2 == 0))
            moved |= abs(rate) > 1
        self.assertTrue(moved)

    def test_dwell_restarts_after_exit_and_measures_path(self):
        monitor = instrument.Acquisition(6, 2, 300000, 1000000)
        monitor.observe(100000, 5)
        monitor.observe(200000, 8)
        monitor.observe(300000, 6)
        monitor.observe(500000, 6)
        self.assertFalse(monitor.finished)
        monitor.observe(600000, 6)
        self.assertTrue(monitor.finished)
        result = monitor.result()
        self.assertEqual(result["acquisition_s"], 0.6)
        self.assertEqual(result["first_entry_s"], 0.1)
        self.assertEqual(result["target_entries"], 2)
        self.assertEqual(result["path_counts"], 10)
        self.assertEqual(result["direction_reversals"], 1)
        self.assertEqual(result["overshoot_boundary_counts"], 1)

    def test_deadline_never_credits_an_incomplete_dwell(self):
        monitor = instrument.Acquisition(-6, 2, 300000, 1000000)
        monitor.observe(800000, -6)
        monitor.observe(1000000, -6)
        self.assertTrue(monitor.finished)
        self.assertFalse(monitor.result()["acquired"])
        self.assertIsNone(monitor.result()["acquisition_s"])
        with self.assertRaises(ValueError):
            monitor.observe(1100000, -6)

    def test_clock_grid_is_explicit(self):
        instrument.Model().validate()
        for model in (replace(instrument.Model(), feedback_us=81000),
                      replace(instrument.Model(), sample_us=0),
                      replace(instrument.Model(), max_rate_dps=math.inf)):
            with self.assertRaises(ValueError):
                model.validate()

    def test_unflushed_stream_is_a_bounded_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / "never_flush"
            executable.write_text("#!/usr/bin/env python3\nimport sys\nfor line in sys.stdin:\n    pass\n")
            executable.chmod(0o700)
            stream = instrument.StreamReplay(executable, "reference", timeout_s=0.1)
            with self.assertRaisesRegex(RuntimeError, "did not flush"):
                with stream:
                    self.fail("an unflushed header cannot open a replay stream")
            self.assertIsNotNone(stream.process.poll())


class ActualCReplay(unittest.TestCase):
    def setUp(self):
        if RUNNER is None:
            self.skipTest("supply --runner to exercise the built production-C stream")

    def test_repeatability_and_coherent_reconstruction(self):
        model = instrument.Model()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            first = instrument.run_trial(RUNNER, "reference", 6, 2, model, root / "a")
            second = instrument.run_trial(RUNNER, "reference", 6, 2, model, root / "b")
            self.assertEqual(first, second)
            self.assertTrue(first["acquired"])
            self.assertGreaterEqual(first["acquisition_s"], model.dwell_us / 1000000)
            self.assertEqual(first["startup_path_counts"], 0)
            with (root / "a" / first["input_csv"]).open(newline="") as raw_file, \
                    (root / "a" / first["output_csv"]).open(newline="") as output_file:
                previous = 0.0
                for raw, output in zip(csv.DictReader(raw_file), csv.DictReader(output_file), strict=True):
                    if raw["phase"] != "control":
                        continue
                    truth = float(raw["truth_roll_deg"])
                    rate = float(raw["gx_dps"]) - instrument.BIAS_DPS[0]
                    self.assertAlmostEqual(rate, (truth - previous) / 0.004, places=9)
                    self.assertLess(abs(float(output["roll_deg"]) - truth), 0.02)
                    previous = truth

    def test_profile_feedback_changes_traces_after_common_input_prefix(self):
        model = instrument.Model()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            reference = instrument.run_trial(RUNNER, "reference", 6, 2, model, root)
            rapid = instrument.run_trial(RUNNER, "rapid", 6, 2, model, root)
            prefix = model.startup_us // model.sample_us + 1 + model.feedback_us // model.sample_us
            with (root / reference["input_csv"]).open() as left, \
                    (root / rapid["input_csv"]).open() as right:
                self.assertEqual(list(itertools.islice(left, prefix)),
                                 list(itertools.islice(right, prefix)))
            self.assertNotEqual(reference["input_sha256"], rapid["input_sha256"])
            self.assertNotEqual(reference["output_sha256"], rapid["output_sha256"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--runner", type=Path)
    options, remaining = parser.parse_known_args()
    RUNNER = options.runner
    unittest.main(argv=[sys.argv[0], *remaining])
