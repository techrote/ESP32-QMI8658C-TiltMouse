# Precision-009 closed-loop target-acquisition instrument

Disposition: **Experimental / Draft / HOLD**. This is an offline numerical
experiment. It does not measure a person's performance, device latency, radio
delivery or Fitts-law throughput. No hardware access is used.

`tools/target_acquisition.py` drives the production C replay executable one
sensor frame at a time. The actual firmware components perform bias
calibration, the established native-frame rotation, orientation estimation,
neutral acquisition, touch conditioning, motion mapping and logical report
publication. Python supplies a fixed controller and simulated motion plant,
then reads the accepted cursor position back from C. It does not duplicate
the firmware estimators or substitute its own cursor integration.

## Running and preserving the experiment

Build the shared runner, run the instrument tests, then choose a new or empty
output directory:

```sh
cmake -S tools/replay -B build/replay -DCMAKE_BUILD_TYPE=Release
cmake --build build/replay
python3 tests/host/test_target_acquisition.py --runner build/replay/tm_replay
python3 tools/target_acquisition.py --runner build/replay/tm_replay \
    --output-dir build/precision-targets --plots
```

The instrument uses Python's standard library. `--plots` additionally requires
Matplotlib and generates standalone SVG figures. It runs on a POSIX host
whose selector supports subprocess pipes. Omitting `--runner` from the test
command runs the six controller/protocol tests and explicitly skips the two
actual-C tests; that partial run is not the complete qualification gate.

The default campaign has 80 trials: five profiles, two feedback delays and
eight signed targets. To run a smaller selected experiment, use for example
`--profiles reference precision --feedback-ms 80 --targets -6 6 -600 600`.
The controller parameters remain identical across selected profiles. A private
copy of the runner is frozen before the campaign starts, so a concurrent build
cannot mix different executables across trials.

The output directory contains:

- `summary.json`: complete model parameters, binary/tool SHA-256 identities,
  trial outcomes, aggregate metrics and explicit interpretation limits.
- `trials.csv`: one row per trial, including failures, path, reversals,
  overshoot and acquisition time.
- `trials/*.input.csv`: every native sensor frame, truth roll and controller
  command/feedback. Each is independently replayable by the C runner.
- `trials/*.output.csv`: every unmodified C replay result, including pose,
  neutral state, bias, touch evidence, logical reports and accepted cursor.
- `trajectories-delay*.svg` with `--plots`: full cursor trajectories, target
  intervals and markers where the 300 ms dwell completes. Failed trajectories
  continue through the deadline; they are not cropped out of the comparison.

The input and output file hashes are recorded per trial. A five-second wall
clock bound catches a child that stops emitting replies or fails to flush a
streaming line; this is an instrument error, not a simulated device timeout.

## Fixed model and input coherence

| Property | Value |
| --- | --- |
| Sensor interval | 4 ms |
| Touch and logical report interval | 8 ms |
| Quiet startup before target onset | 2 seconds |
| Cursor-feedback delays | 80 ms and 160 ms |
| First-order motor time constant | 60 ms |
| Maximum physical tilt rate | 240 degrees/s |
| Maximum commanded tilt | 35 degrees |
| Position-error gain | 4/s |
| Requested cursor-velocity limit | 900 counts/s |
| Target centres | -6, +6, -24, +24, -120, +120, -600, +600 counts |
| Full target widths | 2, 4, 12, 24 counts for the respective magnitudes |
| Continuous dwell | 300 ms |
| Deadline after target onset | 10 seconds |

The 2-second stationary prefix is a deterministic input condition. It does
not turn the physically observed 8.636711-second startup into a 2-second
physical pass. A profile that is still unready after the synthetic prefix is
recorded as a startup failure rather than silently receiving a longer prefix.

For delayed position error `e`, the controller requests `v = clip(4e, -900,
900)` counts/s. If the delayed cursor lies within half the target width, it
requests zero. The commanded roll uses the original reference curve's
inverse:

```text
roll_command = -sign(v) * (3 + 32 * (abs(v) / 900)^(1 / 1.6)) degrees
```

The leading minus sign preserves the established physical X inversion.
The inverse is used only by the simulated controller. The firmware's selected
profile still computes the actual cursor output. No alternate profile gets
a different inverse, gain, target width, motor lag, delay or deadline.

For each 4 ms interval, the plant moves toward commanded roll by the exact
first-order fraction `1 - exp(-dt / 0.060)`, with the angular step bounded by
`240 * dt` degrees. The accelerometer reports the gravity direction at the
end of that step. The gyro reports the average angular rate over the same
step, `(new_roll - old_roll) / dt`. Therefore imposed rotation never consists
only of changing acceleration with zero gyro.

Native acceleration is `(0, -sin(roll), -cos(roll))`. Native gyro is the
coherent X rate plus a fixed illustrative offset `(-1.9, 10.3, -0.83)` dps.
The production bias qualifier and `(x,-y,-z)` frame correction consume these
values. All seven raw touch channels remain at 10000, BOOT remains released,
and the simulated sink remains ready. There is no added sensor noise, tremor,
translation, click-related movement, wireless loss or scheduler disruption
in this particular experiment. Those belong to the independent open-loop
replays and transport tests.

Feedback is a piecewise-held, delayed copy of actual accepted cursor reports.
Before enough history exists, the controller observes the initial position.
Although the policy is identical, **closed-loop sensor traces necessarily
diverge after different profiles produce different cursor feedback**. These
trials supplement identical-input open-loop comparisons; they do not replace
or masquerade as them.

## Metric definitions

Acquisition time begins at target onset and ends only after the accepted
cursor has remained inside the inclusive target interval for 300 continuous
milliseconds. Leaving the interval resets the dwell. A trial that enters too
late to finish its dwell before the 10-second deadline remains a failure.
Successful trials stop at acquisition; post-acquisition stability beyond
that dwell is not measured.

Path is the sum of absolute accepted X displacement. Direction reversals
count changes between positive and negative nonzero movement; stationary
reports do not count as reversals. Centre overshoot is maximum travel beyond
the target centre in the requested direction. Boundary overshoot subtracts
the half-width and clamps at zero, so motion still within the target interval
does not count as a boundary overshoot.

Aggregates include acquisition fraction and mean successful acquisition time.
Because the latter excludes failures, a second mean assigns the full
10-second deadline to each failed trial. Both are retained; failure trials
are not dropped to improve a profile's reported time. Each signed target has
its own row, preserving asymmetry if a future change introduces it.

## Development findings and their limits

The first complete 80-trial campaign used frozen runner SHA-256
`e4c35ad05a98f340afcf674615de6dc166b0aeaf6fe5a966e35317e80c3c29a1`
and instrument SHA-256
`0c30dda00b3d59b1296d72075cd942eea159914800c55317801e408152ad3a40`.
The final source qualification must rerun the executable built from that
candidate and retain its own generated identities and comparison files.

| Feedback | Profile | Acquired | Mean successful time (s) | Deadline-penalized mean (s) | Maximum boundary overshoot (counts) |
| --- | --- | ---: | ---: | ---: | ---: |
| 80 ms | reference | 8/8 | 0.784 | 0.784 | 0 |
| 80 ms | precision | 8/8 | 1.096 | 1.096 | 9 |
| 80 ms | rapid | 4/8 | 2.088 | 6.044 | 119 |
| 80 ms | steady | 8/8 | 1.150 | 1.150 | 9 |
| 80 ms | adaptive | 6/8 | 1.220 | 3.415 | 43 |
| 160 ms | reference | 8/8 | 1.418 | 1.418 | 63 |
| 160 ms | precision | 4/8 | 2.232 | 6.116 | 71 |
| 160 ms | rapid | 0/8 | none | 10.000 | 262 |
| 160 ms | steady | 8/8 | 1.526 | 1.526 | 71 |
| 160 ms | adaptive | 4/8 | 3.092 | 6.546 | 137 |

Rapid failed the +/-6 and +/-24 count targets at 80 ms feedback delay and
all targets at 160 ms. At 160 ms, its oscillation grows until limited by
the controller's bounded command and plant rate. Precision and adaptive
also fail the two smallest target magnitudes at 160 ms. No profile-specific
retuning was applied to conceal these outcomes. The full trajectory figures
retain the large excursions, which can visually compress the small remaining
errors of other profiles; the individual CSVs retain those details.

The reference-trained inverse gives reference a deliberate modelling
advantage. People can learn a different mapping, anticipate motion, change
their movement policy, or prefer a different gain for a different task.
These results show sensitivity to a fixed delayed controller and the risk of
assuming that larger gain automatically improves target acquisition. They
do not establish that people cannot use the failing profiles, or that a
successful simulated profile has acceptable physical control quality.

The regression tests verify deterministic repeated raw/C-output hashes,
coherent native gyro and reconstructed roll, equal pre-feedback input across
profiles, subsequent feedback-driven trace divergence, exact dwell/deadline
handling, the reference inverse, rate bounds and an unflushed child's bounded
failure. The reference profile remains the conservative firmware default.
