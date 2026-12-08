# Precision-009 identified static-inverse experiment

Disposition: **Experimental / Draft / HOLD**. This is a separate offline
system-identification study. It preserves the fixed reference-trained
controller experiment and all of its failures.

The first experiment deliberately used one reference inverse for every
profile. Its results therefore combine a static gain/curve mismatch with
the response of the firmware filters and simulated motor plant. This study
reduces the static mismatch by identifying each profile's stationary
input/output curve from the actual C runner. It leaves the outer controller,
feedback delays, motor lag, rate limit, target widths, dwell and deadline
unchanged. No profile receives a separately tuned proportional gain.

## Run the separate study

```sh
python3 tests/host/test_identified_target_acquisition.py \
    --runner build/replay/tm_replay
python3 tools/target_acquisition_identified.py \
    --runner build/replay/tm_replay \
    --output-dir build/precision-targets-identified --plots
```

The output directory must be new or empty. Keep the reference-trained
campaign in its original directory. The identified tool uses a private
frozen copy of the C executable for both identification and target trials.
It records that binary's SHA-256 plus the identified and shared Python
instrument identities. The final qualification must use a runner built
from the exact candidate source.

The six tests include four pure inverse/procedure checks and two tests
that identify the actual C reference and steady profiles. Without
`--runner`, those two actual-C tests are explicitly skipped. The existing
eight reference-controller tests remain applicable and must still pass.

## Common identification procedure

Every profile receives the same 119 physical roll angles: quarter-degree
spacing from -8 through +8 degrees, plus whole-degree spacing out to
-35 and +35 degrees. Both directional branches are measured independently;
the tool does not impose symmetry or replace one direction with the other.

After the common two-second quiet startup, coherent gyro/gravity ramps
move between angles at no more than 120 degrees/s. Every grid point is
held for exactly 1.536 seconds. The measured value is the mean of the actual
C `velocity_x` observer during the final 256 ms, using generated report
samples. This observer is the velocity after the selected motion filter
and curve, before integer report quantization.

A hold is accepted as settled only when both its final-window velocity
range and its mean change from the preceding 256 ms window are at most:

```text
0.02 + 0.0001 * abs(measured_velocity) counts/s
```

No profile receives a longer hold to force the same outcome. Unsettled
calibration results remain in the generated evidence and prevent the
target campaign from being presented as a qualified comparison.
Non-finite, incorrectly signed or nonmonotone directional measurements
are rejected instead of silently repaired into a convenient curve.

The inverse uses piecewise-linear interpolation between those measured
points. A nonzero requested velocity interpolates from the measured edge
of the zero-velocity plateau; a zero request commands zero physical roll.
Requests beyond a measured branch saturate at its largest sampled angle,
and the trial records how many command frames saturate. The steady
profile's approximately 850 counts/s limit therefore remains intact when
the common controller requests 900 counts/s.

Independent held-angle validation then requests both signs of 4, 8, 16,
32, 64, 128, 256, 512, 850 and 900 counts/s through the identified inverse.
The tool measures the resulting stationary C velocity with the same
hold and settle rule. Validation records interpolation error and
unreachable requests separately; it does not retune the grid, controller
gain or firmware.

## Unchanged closed-loop conditions

The outer law still requests four times the delayed position error,
bounded to +/-900 counts/s, with zero command inside the delayed target
interval. Sensor samples remain 4 ms apart, touch/report samples 8 ms
apart, feedback is delayed by either 80 or 160 ms, motor lag remains
60 ms, and target motion remains bounded to 240 degrees/s. All eight
signed targets, their widths, the 300 ms continuous dwell and 10-second
deadline match the reference-trained experiment.

Each target trial starts a fresh C pipeline and repeats the two-second
quiet prefix. Bias, orientation, neutral acquisition, touch, filtering,
quantization and accepted report accounting all remain in production C.
The Python code does not implement the candidate's firmware transfer
function. The only profile-specific controller data are the measured
stationary table produced by the common procedure.

Closed-loop input trajectories differ between profiles and also differ
from the first controller experiment. That is an expected consequence
of feedback and the changed static inverse. Identical-input open-loop
replays remain the appropriate comparison for isolating estimator
responses to a prescribed sensor trace.

## Development comparison

The first identified campaign used the same frozen runner as the first
reference-trained campaign, SHA-256
`e4c35ad05a98f340afcf674615de6dc166b0aeaf6fe5a966e35317e80c3c29a1`.
All five profiles passed the common stationary settling checks. Their
largest unsaturated validation errors were:

| Profile | Maximum absolute velocity error (counts/s) | Maximum relative error | Unreachable validation requests |
| --- | ---: | ---: | --- |
| reference | 0.169685 | 0.5521% | none |
| precision | 0.155426 | 0.2429% | none |
| rapid | 0.249420 | 0.5541% | none |
| steady | 0.178406 | 0.1535% | -900 and +900 counts/s |
| adaptive | 0.231018 | 0.1121% | none |

These are errors of the sampled stationary inverse in this deterministic
software experiment. They are not sensor accuracy or physical pointer
precision measurements.

All profiles acquired all eight targets at both feedback delays with the
identified inverse:

| Feedback | Profile | Acquired | Mean acquisition time (s) | Maximum boundary overshoot (counts) |
| --- | --- | ---: | ---: | ---: |
| 80 ms | reference | 8/8 | 0.784 | 0 |
| 80 ms | precision | 8/8 | 0.972 | 10 |
| 80 ms | rapid | 8/8 | 0.962 | 7 |
| 80 ms | steady | 8/8 | 1.178 | 22 |
| 80 ms | adaptive | 8/8 | 0.980 | 12 |
| 160 ms | reference | 8/8 | 1.418 | 63 |
| 160 ms | precision | 8/8 | 1.718 | 74 |
| 160 ms | rapid | 8/8 | 1.586 | 70 |
| 160 ms | steady | 8/8 | 2.158 | 86 |
| 160 ms | adaptive | 8/8 | 1.734 | 76 |

Rapid's 160 ms acquisition fraction changed from 0/8 with the fixed
reference inverse to 8/8 with the identified inverse, while the firmware
binary stayed identical. This demonstrates that the earlier failures
cannot be interpreted as intrinsic inability to use that profile.
It does not erase the original result: a controller trained for the
old mapping can become unstable when the mapping changes.

The reference profile remains fastest in this noise-free model. Steady
has the longest acquisition times after static compensation, which is
consistent with a cost for stronger smoothing. The remaining difference
combines firmware filtering, the nonlinear angle-to-velocity relation,
the angle-rate bound and the delayed feedback loop. This experiment does
not uniquely identify a filter's latency or model how a person adapts.
The independent tremor replay supplies the complementary jitter-reduction
evidence; this study adds a settling/response cost under a fixed outer
policy.

## Evidence and interpretation boundary

The output includes complete calibration input and C-output CSVs,
directional tables, held-probe validation CSVs, per-profile calibration
JSON, per-trial raw and C-output CSVs, aggregate JSON and a trial summary
CSV. Every data file is hashed. With `--plots`, a curve/validation figure
and full target trajectories are produced as SVGs.

Large raw CSV sets can be distributed in a separately hashed archive,
with their member names and hashes retained in a manifest. Verify each
archived member before removing its loose copy; extraction should
recreate the relative paths recorded in the summaries.

This is numerical system identification and control experimentation.
There is no sensor noise, involuntary tremor, contact disturbance,
translation, transport outage or human prediction in this model. There
is no device-level latency claim, no Fitts throughput and no new
physical qualification. The reference-trained results remain documented
in [PRECISION-009-TARGET-ACQUISITION.md](PRECISION-009-TARGET-ACQUISITION.md).
Both studies support keeping the conservative default and performing
owner-present evaluation before promoting any alternative profile.
