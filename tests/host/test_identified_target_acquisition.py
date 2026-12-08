#!/usr/bin/env python3
"""Independent stationary identification and shared-controller contracts."""

import argparse
import math
from pathlib import Path
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import target_acquisition as base
import target_acquisition_identified as identified


RUNNER = None


def example_curve():
    return [
        {"roll_command_deg": -5.0, "velocity_x": 20.0},
        {"roll_command_deg": -3.0, "velocity_x": 10.0},
        {"roll_command_deg": -1.0, "velocity_x": 0.0},
        {"roll_command_deg": 0.0, "velocity_x": 0.0},
        {"roll_command_deg": 2.0, "velocity_x": 0.0},
        {"roll_command_deg": 4.0, "velocity_x": -10.0},
        {"roll_command_deg": 5.0, "velocity_x": -15.0},
    ]


class InverseContracts(unittest.TestCase):
    def test_preserves_measured_asymmetry_and_zero_plateaus(self):
        curve = identified.IdentifiedCurve(example_curve())
        self.assertEqual(curve.inverse(0), (0.0, False))
        self.assertEqual(curve.inverse(5), (-2.0, False))
        self.assertEqual(curve.inverse(-5), (3.0, False))
        self.assertEqual(curve.inverse(100), (-5.0, True))
        self.assertEqual(curve.inverse(-100), (5.0, True))

    def test_nonmonotone_and_invalid_measurement_are_rejected(self):
        rows = example_curve()
        rows[0] = {"roll_command_deg": -5.0, "velocity_x": 5.0}
        with self.assertRaisesRegex(ValueError, "monotone"):
            identified.IdentifiedCurve(rows)
        rows = example_curve()
        rows[0] = {"roll_command_deg": -5.0, "velocity_x": math.nan}
        with self.assertRaises(ValueError):
            identified.IdentifiedCurve(rows)

    def test_outer_policy_does_not_get_profile_specific_gain(self):
        curve = identified.IdentifiedCurve(example_curve())
        policy = identified.IdentifiedPolicy(curve)
        model = base.Model()
        for feedback in (-40, -5, 0, 5, 6, 7, 9, 600):
            velocity, angle = policy(model, 6, 2, feedback)
            original_velocity, _ = base.command(model, 6, 2, feedback)
            self.assertEqual(velocity, original_velocity)
            self.assertLessEqual(abs(angle), 5)
        self.assertGreater(policy.saturated_frames, 0)

    def test_common_grid_covers_both_directions_and_fine_region(self):
        self.assertEqual(len(identified.GRID), 119)
        self.assertEqual(identified.GRID, tuple(sorted(set(identified.GRID))))
        self.assertEqual(identified.GRID[0], -35)
        self.assertEqual(identified.GRID[-1], 35)
        self.assertEqual(tuple(-a for a in reversed(identified.GRID)), identified.GRID)
        self.assertIn(0.5, identified.GRID)
        self.assertIn(0.75, identified.GRID)


class ActualIdentification(unittest.TestCase):
    def setUp(self):
        if RUNNER is None:
            self.skipTest("supply --runner to identify actual stationary C velocity")

    def test_actual_reference_identification_and_target_acquisition(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            curve, report = identified.identify(RUNNER, "reference", root / "calibration")
            self.assertTrue(report["all_settled"])
            self.assertAlmostEqual(report["max_positive_velocity"], 900, places=2)
            self.assertLess(report["max_unsaturated_relative_error"], 0.03)
            result = base.run_trial(RUNNER, "reference", 6, 2, base.Model(),
                                    controller=identified.IdentifiedPolicy(curve))
            self.assertTrue(result["acquired"])
            self.assertEqual(result["startup_path_counts"], 0)

    def test_actual_limited_profile_is_not_fitted_beyond_its_capacity(self):
        with tempfile.TemporaryDirectory() as directory:
            curve, report = identified.identify(RUNNER, "steady", Path(directory))
            self.assertTrue(report["all_settled"])
            self.assertAlmostEqual(report["max_positive_velocity"], 850, places=2)
            self.assertAlmostEqual(report["max_negative_velocity_magnitude"], 850, places=2)
            self.assertEqual(report["saturated_validation_requests"], [-900, 900])
            self.assertEqual(curve.inverse(900), (-35.0, True))
            self.assertEqual(curve.inverse(-900), (35.0, True))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--runner", type=Path)
    options, remaining = parser.parse_known_args()
    RUNNER = options.runner
    unittest.main(argv=[sys.argv[0], *remaining])
