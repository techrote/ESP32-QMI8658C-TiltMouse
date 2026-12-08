# Precision instrument 009: motion candidates

Disposition: **Experimental / Draft / HOLD**. The reference remains the
PR #25 implementation at `884be6619df988d69bfe1e1e4a8e520edcf9e6c7`.
These implementations and comparisons establish host behavior. They have
not been flashed or physically accepted.

## Preserved baseline

The reference profile retains the 0.5 s complementary filter, 0.75–1.25 g
gravity gate, 50 ms integration guard, 85 degree output bound, 3 degree
deadzone, exponent 1.6, gain 900 counts/s, original fractional integration,
X inversion and Y sign. The native sensor frame is still corrected before
this layer. Touch placement, transport bytes and diagnostic separation
are outside the motion component and remain untouched here.

The physical 0.9 exponent / 450 gain experiment remains rejected. No profile
reinstates that curve. The physical startup observation remains 8.636711 s,
not a two-second pass. The archived stationary CSVs are sparse snapshots and
aggregate windows; none of the dense fixtures below is an archived recording.

## Three estimator alternatives

`TILTMOUSE_ORIENTATION_COMPLEMENTARY` is the reference. It independently
integrates gyro X/Y and accepts all accelerometer directions whose norm is
within the original bounds.
Its confidence observer is binary usable/unusable; innovation is recorded as
zero meaning not evaluated, avoiding an unused square root in the reference
sample path.

`TILTMOUSE_ORIENTATION_ADAPTIVE_COMPLEMENTARY` preserves that propagation but
weights the gravity correction using two continuously fading confidence
terms: acceleration norm error, and disagreement between the gyro prediction
and measured gravity. Trust is full at norm error <=0.04 g and innovation
<=3 degrees; it fades to zero by 0.18 g norm error, and to a 0.02 innovation
floor by 12 degrees. The small innovation floor permits eventual correction
of an erroneous estimate. The original outer acceleration guard still applies.

`TILTMOUSE_ORIENTATION_GRAVITY_VECTOR` propagates a unit gravity vector in the
moving body frame using all three angular-rate components and a Rodrigues
rotation. A bounded complementary correction then attracts it toward the
measured gravity direction with the same confidence policy. Only roll/pitch
are exposed. Unlike independent X/Y integration, this handles a board that
turns around its own Z axis while already tilted. It does not maintain a
free-running yaw heading. A full quaternion was not needed for this pointing
model: the body-frame gravity vector supplies the observable information used
by the cursor, with three stored components and no claimed magnetic heading.

The adaptive Euler alternative is retained for comparison, including its
negative result on coupled rotation. Every estimator keeps finite output
bounds, rejects invalid/non-monotonic samples, and rebases rather than
integrating stale gaps. Public mouse motion additionally fails closed on
non-finite poses or corrupted residual/filter state, preventing undefined
floating-point-to-integer report conversion.

A gap longer than 50 ms whose first sample has unusable gravity leaves an
explicit pending rebase. While pending, the estimator holds its old pose,
continues returning `GAP_REBASED`, and refuses neutral capture. The next usable
gravity sample completes the rebase and also returns `GAP_REBASED`, restarting
the application's normal stationary dwell. This closes a fault-recovery hole:
in a synthetic 20-degree initial-pose / 60 ms gap / invalid-gravity trace, the
previous implementation could qualify a stationary neutral 128 ms later with
15.3756 degrees of residual reference-estimator error, or about 19.9 degrees
with either adaptive estimator. The corrected path rebases to the measured
zero-degree pose before starting that dwell. This deliberately changes the
previous incomplete-gap recovery; normal-domain reference arithmetic remains
unchanged. No stationary accelerometer evidence silently moves an already
qualified neutral during normal operation.

`precision_integration` exercises that recovery through the production app
pipeline for all five motion profiles and both independently selected touch
modes. It checks the actual default gates: reference retains 32 samples
(124 ms between first and last samples at a 4 ms cadence), while the other
profiles require at least 128 ms. The same integration target runs the native
frame through bounded bias calibration, the corrected board rotation and
report generation. Fixtures cover an offset outside the 16 dps acquisition
guard, 60 seconds of stationary input, coherent tilt, a non-finite acquisition
during active cursor movement, acquisition-time reversal, and recovery without
additional displacement or clicks. Invalid profile configurations must leave
an existing app instance intact. These are deterministic software checks;
archived summary measurements supply no high-rate physical trace for them.

## Continuous control and selectable profiles

The added curve has a continuously differentiable soft hinge above the
deadzone and a bounded linear term near neutral. The remaining gain is
allocated to the power response so that the configured maximum-tilt velocity
is preserved. Validation rejects a negative remaining power-curve gain.
This gives a controlled small-motion slope without using an exponent below
one. The curve is symmetric and monotonic for each valid profile.

An optional speed-adaptive first-order angle filter lowers cutoff during
small changes and increases it with a smoothed angular derivative. Its
minimum and maximum cutoff are explicit. This follows the speed-dependent
cutoff principle described by [Casiez, Roussel and Vogel's 1€ filter](https://gery.casiez.net/1euro/),
with local bounded settings and an original C implementation. The filter's
actual final velocity is available as `motion.last_velocity_x/y`; replay
must not substitute a fresh evaluation of the unfiltered static curve.

Residual hysteresis clears fractional movement after returning below
`deadzone - neutral_hysteresis_deg`, and preserves it within the band up to
the normal deadzone. This prevents fractional carryover through a deliberate
neutral stop while keeping the velocity transition continuous. It is not
a new jump between separate press/release velocity curves. Explicit recenter,
fault and lifecycle resets clear all fractional and filter state.

| Profile | Estimator | Deadzone / soft hinge | Near-neutral slope | Full-tilt gain | Exponent | Filter min / max Hz; speed coefficient |
| --- | --- | --- | ---: | ---: | ---: | --- |
| reference | Original complementary | 3 / 0 degrees | 0 | 900 counts/s | 1.6 | Disabled |
| precision | Original complementary | 0.5 / 0.2 degrees | 3 counts/s/degree | 900 counts/s | 2.0 | 8 / 35; 0.06 |
| rapid | Original complementary | 1.5 / 0.5 degrees | 4 counts/s/degree | 1800 counts/s | 1.6 | 14 / 45; 0.08 |
| steady | Original complementary | 2 / 0.6 degrees | 2 counts/s/degree | 850 counts/s | 2.1 | 2.2 / 30; 0.035 |
| adaptive | Body-frame gravity vector | 0.7 / 0.3 degrees | 3.5 counts/s/degree | 1200 counts/s | 2.0 | 5 / 40; 0.09 |

All profiles retain a 35 degree maximum useful tilt, the same axis signs,
the 127-count report bound, and a maximum integration interval of 50 ms.
Filter derivative cutoff is 1 Hz. Residual hysteresis widths are respectively
0, 0.2, 0.35, 0.5 and 0.25 degrees. These choices are hypotheses for owner
evaluation, not evidence-backed changes to the ordinary default.

The first candidate combined the precision/rapid/steady controllers with
adaptive Euler estimation. The integrated selection deliberately retains the
original complementary estimator for those three profiles after the
coupled-axis and large-disturbance regressions below. Their control curves,
speed-adaptive angle filters and optional neutral-confidence gate remain.
Adaptive Euler is retained through the estimator API for scientific
comparison. Only the explicitly experimental adaptive profile selects
gravity-vector estimation and its acceleration-confidence policy.

## Bounded startup experiments

The original gyro-bias function is unchanged. Its optional robust wrapper
uses the same accepted-sample mean, raw 16 dps guard, 0.75–1.25 g norm guard,
0.10 g acceleration span, 4 dps gyro span, >=128 accepted samples, >=1 s time,
1024-sample cap and 100 ms freshness bound. Once 32 initial samples establish
an anchor, it may exclude at most two isolated samples that violate only
the span gates. Consecutive exclusions or a third outlier reset the original
window. Qualification additionally needs a clean final 256 ms. Exclusions
do not enter the sum or accepted count. No adaptive offset update occurs
after qualification; errors/gaps still discard the offset.

The optional neutral-confidence gate requires both 32 corrected samples and
128 ms, <=3 dps on every gyro axis, the original acceleration norm/span
bounds, and <=1 degree span in each accelerometer gravity angle. It gates
startup capture only and never silently changes an established neutral pose.
Parent integration selects it only for experimental profiles and selects the
robust bias wrapper only for the experimental adaptive profile.

These heuristics still require the board to be stationary. A six-axis sensor
cannot distinguish constant flat yaw from a different gyro zero-rate offset.
The regression explicitly retains that counterexample. Accelerometer-only
translation that evolves slowly enough to mimic gravity is another
observability limit; an innovation gate is not a proof of physical stillness.

## Reproducible host comparisons

`tests/host/motion_precision.cmake` builds the production implementations into
`precision_motion`. The test contains deterministic synthetic inputs and
prints these measurements. The full common CSV replay instrument adds target
and transport integration; see `PRECISION-009-REPLAY.md`.

| Isolated comparison | Reference / unfiltered | Candidate | Interpretation |
| --- | ---: | ---: | --- |
| 20 degree unit-norm translation decoy, 400 ms, peak false roll | 10.9848 degrees | Adaptive Euler 0.3150; gravity vector 0.3088 degrees | Rejects a short direction change that a magnitude-only gate admits |
| 30 degrees/s yaw for 1 s while initially rolled 30 degrees, final attitude error | 6.4404 degrees | Adaptive Euler 8.0594; gravity vector 0.000082 degrees | Adaptive Euler worsens this coupled-axis case; gravity propagation fixes its kinematics |
| 8 Hz, 0.6 degree tremor about 8 degree tilt; identical steady response curve, velocity RMS | 3.9791 counts/s without filtering | 1.0551 counts/s with adaptive filtering | 73.5% lower modeled velocity jitter; not perceptual or physical evidence |
| 20 degree control step, 90% velocity arrival | Fixed 2.2 Hz filter: 232 ms | Adaptive steady filter: 96 ms | Adaptive cutoff recovers response; still adds measurable delay |
| Constant 1 degree control tilt for 10 s | Reference 0 counts | Precision 13 counts, exact integral 13.0773 | Subpixel output is preserved; finer control costs a smaller neutral margin |
| Stationary reconstruction with isolated +5 dps spikes every 640 ms | No bias qualification within 3 s | Robust qualification at 1.217 s, two excluded samples | Synthetic-only improvement; actual 8.637 s startup is not requalified |
| 40 ms, 500 dps false gyro impulse followed by stationary gravity, time to <=1 degree error | 1.468 s | Adaptive Euler 16.528 s; gravity vector 16.712 s | Retained negative: rejection can greatly delay correction of a genuinely wrong estimate |

The stationary reconstruction uses the archived mean values
`(-1.9,10.3,-0.83)` dps with deliberately invented sparse glitches. The glitch
frequency and samples are synthetic, not inferred from the archived span
summaries. Tests also retain failed acquisition for sustained changing
gravity/gyro, consecutive/over-budget outliers, raw-limit violations,
non-finite data, sample-count bursts, stale gaps and time reversal.

The test additionally sweeps 8,501 nonnegative tilt points for every profile
and both directions, exercises continuous deadzone boundaries, a full minute
of stationary input, low-speed accumulated displacement and explicit reset.
Comparison values are generated by the production C algorithms rather than
a Python approximation. The original 17 host tests remain a separate
regression gate.

The large-disturbance case leaves about 17 degrees of adaptive error after
four seconds, versus 0.0064 degrees for the reference. The 0.02 innovation
floor eventually recovers but does not satisfy a fast-recovery objective.
No automatic neutral movement is used to hide this result: constant
translation can also look stationary to a six-axis sensor. This tradeoff is
why acceleration-confidence filtering remains explicitly experimental.

A separate regression exposed a hidden-state defect in the first gravity
candidate: public roll/pitch were clamped but the internal vector could
remain beyond the angle bound, including upside down. The correction now
reconstructs the internal vector from bounded angles only when a limit is
engaged. Normal in-range coupled-rotation results are unchanged.

## Host CPU cost instrument

`tools/benchmark_motion.c` deliberately uses the original public API unless
compiled with `-DTM_BENCH_PROFILES=1`. Compile the same source against frozen
`884be661` and the current orientation/motion sources with identical compiler
and optimization flags. It prints JSON with process CPU time, iterations,
report-step count, final pose and displacement checksum. The workload is a
constant held tilt, one orientation update every modeled 4 ms and one motion
step every modeled 8 ms. No I/O or trace generation occurs inside the timed
loop. The default count is 3,000,000 and the permitted range is bounded.

The host CMake fragment exposes an explicit `benchmark_motion` target using
all profiles, excluded from the ordinary build and CTest timing gates. Build
it with a release configuration and invoke it directly. Results are host CPU
throughput observations; they are not ESP32 deadline, USB or device latency
evidence. Clock and compiler identities belong beside any published results.

## Remaining physical questions

The smaller precision/adaptive deadzones may expose real offset drift or
grip tremor hidden by the reference's 3 degree band. Steady filtering can
make the last few counts arrive later. Robust bias may accept an isolated
mechanical disturbance that the reference rejects; its observed device
startup time and corrected-bias accuracy need measurement. Coupled gravity
propagation may alter diagonal pointing in real grips. None of these
tradeoffs permits changing the default without owner-present comparison.
