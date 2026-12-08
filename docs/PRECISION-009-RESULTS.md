# Precision-009 results and admission decision

**Experimental / Draft / HOLD. Reference motion and reference touch remain the
defaults. Precision motion with reference touch is the first alternative to
evaluate when the owner explicitly resumes hardware activity.** The adaptive
estimator and adaptive touch conditioner remain separately selectable research
candidates because their retained failures matter for everyday use.

This campaign implements the alternatives in production C, links those same
modules into the offline instrument, and compares them against the frozen
pre-campaign implementation. It does not establish physical comfort, device
latency, radio performance or a two-second startup pass. No flashing or other
direct hardware operation was performed.

## Evidence identity and interpretation

The frozen reference is `884be6619df988d69bfe1e1e4a8e520edcf9e6c7`. The hosted
comparison checkpoint is `bb39bacbc1e50ec873dbda693215008dad030f6b`, tree
`81fc14a2ade6032f6ef6ff3cbf203735d8cf6de0`, from
[CI run 48127676505](https://github.com/techrote/ESP32-QMI8658C-TiltMouse/actions/runs/48127676505).
Its [archive receipt](../evidence/PRECISION-009/checkpoint-bb39bac/archive-receipt.json)
binds the extracted evidence to the downloaded archive. The complete raw CSVs,
fixture manifest, per-profile outputs and plots are in that run's host artifact.

There are **19 deterministic open-loop fixtures**, each run through all five
motion profiles with reference touch and again with adaptive touch. The frozen
reference comparison covers **114,500 input frames**. Every inherited output
field matches except the explicit first-frame publication status for the new
release obligation: zero becomes seven. There are no unexpected different
frames. This is reference behavior preservation on these fixtures, not proof
that every possible execution is equivalent.

The [motion comparison JSON](../evidence/PRECISION-009/checkpoint-bb39bac/precision-comparison/comparison.json)
and [CSV](../evidence/PRECISION-009/checkpoint-bb39bac/precision-comparison/comparison.csv)
contain all profile results. The
[adaptive-touch replay](../evidence/PRECISION-009/checkpoint-bb39bac/precision-touch-adaptive/comparison.json)
is retained separately. Every generated trajectory is synthetic. One case
reconstructs the archived gyro means; it is explicitly labelled synthetic and
does not turn sparse physical snapshots into an invented full-rate capture.

Path counts below mean the sum of absolute accepted X and Y deltas. They are
neither net displacement nor screen pixels. Orientation RMS error combines
roll and pitch against synthetic truth after 2.5 seconds while neutral is
valid. A last-motion time measures the last nonzero integer count after a
fixture phase boundary; it is different from an orientation settling threshold
and from device-level latency. Values from different tests use their stated
definitions and should not be substituted for one another.

## Motion: useful low-speed control, with a drift cost

The added profiles share continuous soft-deadzone onset, subpixel accumulation,
residual hysteresis and a speed-dependent angle filter. The precision, rapid
and steady profiles use the established complementary estimator. The separate
adaptive profile uses gravity-vector propagation with acceleration-norm and
innovation confidence. An adaptive Euler implementation is also retained for
the estimator comparison.

| Synthetic measurement | Reference | Precision | Rapid | Steady | Adaptive |
| --- | ---: | ---: | ---: | ---: | ---: |
| 65-second stationary trace: path counts | 0 | 0 | 0 | 0 | 0 |
| Positive 1.6-degree targeting phase: signed X counts | 0 | -10 | 0 | 0 | -8 |
| Negative 1.6-degree targeting phase: signed X counts | 0 | 10 | 0 | 0 | 9 |
| Alternating 25-degree rapid trace: path counts | 2930 | 2812 | 6140 | 2414 | 3705 |
| Two-axis targeting trace: path counts | 250 | 526 | 1106 | 204 | 617 |
| 120-second stationary bias-wander trace: path counts | 0 | 145 | 0 | 0 | 95 |

The fine-targeting result demonstrates controllable integer output below the
old three-degree deadzone. A separate direct motion test holds one degree for
ten seconds: precision accumulates 13 counts against a pre-quantization
integral of 13.0773 counts; reference emits none. It does not discard those
small increments simply because each individual report would round to zero.

![Prescribed fine-angle inputs, reconstructed roll, integer output and pre-quantization velocity](../evidence/PRECISION-009/checkpoint-bb39bac/plots/fine_targeting.svg)

Rapid produces about twice the travel on the prescribed large-tilt trace, with
no saturated reports in that campaign. This is a gain difference, not proof of
faster target acquisition. At small angles, the higher curve and narrower
deadzone also change the controller behavior, which the closed-loop studies
below expose.

The bias-wander test is deliberately adverse to small deadzones. The synthetic
post-calibration gyro offset rises from zero to 2.5 degrees/s over 40 seconds,
holds, falls to zero over ten seconds, and ends with ten seconds of recovery.
All reference-fusion profiles have approximately 0.676 degrees of joint pose
RMS error, but the precision deadzone admits 145 counts. The reference deadzone
masks the error in this case. The data therefore support useful low-speed
resolution and also show why that resolution cannot be promoted without
physical drift tests. Operational bias remains frozen; an algorithm must not
silently reinterpret sustained intended tilt as a new neutral.

## Smoothing and estimator tradeoffs

The isolated same-curve tremor test avoids claiming a smoothing improvement
merely because a different profile has lower gain. With a 0.6-degree, 8 Hz
oscillation around an eight-degree hold, the steady angle filter reduces
velocity jitter RMS from **3.9791 to 1.0551 counts/s**, a **73.5% reduction**.
For a separate 20-degree step, adaptive cutoff reaches 90% of the final velocity
in **96 ms**, compared with **232 ms** for a fixed 2.2 Hz cutoff. These are
software response measurements under specified stimuli, not host cursor
latency. The stronger smoothing still has a cost in closed-loop acquisition.

| Estimator experiment | Reference complementary | Adaptive Euler | Gravity vector |
| --- | ---: | ---: | ---: |
| 400 ms, 20-degree unit-norm false-gravity stimulus: peak pose error | 10.9848 degrees | 0.3150 degrees | 0.3088 degrees |
| 30-degree roll with 30 degrees/s yaw for one second: final pose error | 6.4404 degrees | 8.0594 degrees | 0.000082 degrees |
| 40 ms, 500 degrees/s gyro-only disturbance: time to within one degree | 1.468 s | 16.528 s | 16.712 s |

The gravity vector correctly represents cross-axis rotation without inventing
an observable yaw reference. Strong innovation rejection also suppresses a
short false-gravity event. It can nevertheless treat real corrective gravity
as untrustworthy after a gyro-only error, leaving a large error for seconds.
The current minimum trust is bounded away from zero, but that bound does not
make the recovery fast enough for default admission.

The complete pipeline makes this regression concrete. In the one-second,
16-degree unit-norm false-gravity fixture, reference emits **109 counts** while
adaptive emits **zero**. In the gyro-only disturbance fixture, reference emits
**72 counts** and stops emitting by **668 ms** into the return phase; adaptive
emits **3648 counts** and continues until **16.084 s**. The difference between
these last-count times and the one-degree settling times above is intentional.
The former includes the mapping, filter, deadzone and integer accumulation.

![Retained adaptive recovery regression after a synthetic gyro-only disturbance](../evidence/PRECISION-009/checkpoint-bb39bac/plots/gyro_disturbance.svg)

These failures are retained in tests and data. They are the reason the three
practical alternative profiles keep the reference estimator, while the vector
estimator stays explicitly experimental. [Motion details](PRECISION-009-MOTION.md)
record other boundaries, including acceleration/yaw observability and safe
rebasing after invalid gravity or time discontinuities.

## Startup: a better bounded experiment, not a physical pass

The previous observed physical acquisition was **8.636711 seconds**, with
73 rejected windows. The installed and unflashed diagnostic identities remain
in [the intake manifest](../evidence/PRECISION-009/intake.json). That observation
has not been superseded by a physical measurement.

In clean synthetic startup, reference obtains neutral at 1.124 seconds and the
new confidence-gated profiles at 1.128 seconds. With the two isolated startup
outliers in the shared fixture, reference takes 1.848 seconds, precision/rapid/
steady take 1.852 seconds, and adaptive takes 1.128 seconds. With deliberate
startup movement, all profiles wait until approximately 4.12 seconds.

Only the adaptive profile enables the bounded isolated-outlier policy. It
preserves the one-second stationary duration, minimum count, finite checks,
raw offset limits, maximum sample gap and frozen accepted bias. It skips no
more than two isolated span outliers after a stable anchor and requires a
clean tail. Consecutive disturbances or a third outlier reset the window.
A separate repeated-spike test reaches bias readiness at 1.217 seconds while
the original window does not qualify in three seconds. This does not mean
arbitrary movement is accepted as stationary, or that two seconds is assured
on the actual device.

## Touch: coupling rejection with explicit ambiguity

Motion and touch are independently selectable. The adaptive touch conditioner
uses per-channel baseline/noise estimates, bounded common-mode subtraction,
group confidence, hysteresis/debounce and quiet rearming after faults. It
retains GPIO5–7 left, GPIO1–3 right, simultaneous buttons, independent release
and GPIO4 exclusion. GPIO4 may contribute reference evidence but never a click.

The [17-case touch comparison](../evidence/PRECISION-009/checkpoint-bb39bac/host/touch-comparison/touch-comparison.json)
uses raw per-pin synthetic readings and the actual C implementation:

| Fixture measurement | Reference | Adaptive |
| --- | ---: | ---: |
| Uniform 0.8% common-mode step: false press edges | 2 | 0 |
| High-group contact with lower-group coupling: wrong-group press edges | 1 | 0 |
| Fault while held: unintended re-presses | 1 | 0 |
| Same fault fixture: later intended presses missed | 1 | 0 |
| Local simultaneous press: sampled recognition delay | 8 ms | 8 ms |
| Broad simultaneous contact indistinguishable from common mode: missed presses | 0 | 2 |
| Two-sample local noise pulses: false press edges | 50 | 50 |

![Raw-pin touch comparisons showing improvement, ambiguity and recovery](../evidence/PRECISION-009/checkpoint-bb39bac/plots/touch-comparison.svg)

The ten-minute simultaneous hold remains stable in both conditioners. Their
synthetic first-armed times are 128 ms and 320 ms respectively. Eight-millisecond
recognition values are sample-grid delays, not end-to-end latency. Release
debounce can contribute brief active time even when there is no false rising
edge; the full metrics retain both quantities.

The broad-contact failure is an observability limit, not a threshold to hide.
Identical readings can represent real two-button contact or a shared
disturbance. The adaptive mode chooses rejection and can miss real input.
Likewise, a stable held contact at startup is indistinguishable from an
untouched baseline without independent information. The overrange common-mode
fixture demonstrates safe rejection, not moisture identification. Confidence
is a clipped threshold score, not a probability.

No slider, scroll or gesture semantics were imported. A wheel requires a
separately versioned end-to-end profile, additional physical evidence and an
explicit opt-in descriptor. It is deferred to preserve the established
two-button production contract. See [touch decisions](TM-009-TOUCH-PRECISION.md).

## Target acquisition: retain both controller experiments

The first experiment uses a fixed controller trained on the reference speed
curve. It requests four times delayed position error, capped at 900 counts/s,
and uses the same inverse curve for every profile. The synthetic motor has
60 ms lag, 240 degrees/s rate limit, 80 or 160 ms feedback delay, and a
300 ms target dwell. There are eight signed targets per profile/delay and a
ten-second deadline. These are 80 simulation trials, not human measurements.

| Profile | Fixed inverse, 80 ms: acquired | Fixed inverse, 160 ms: acquired | Identified inverse, both delays |
| --- | ---: | ---: | ---: |
| Reference | 8/8 | 8/8 | 8/8 at each delay |
| Precision | 8/8 | 4/8 | 8/8 at each delay |
| Rapid | 4/8 | 0/8 | 8/8 at each delay |
| Steady | 8/8 | 8/8 | 8/8 at each delay |
| Adaptive | 6/8 | 4/8 | 8/8 at each delay |

The separate identified-inverse study measures 119 stationary angles per
profile through the actual C velocity observer. The same settle window and
acceptance rule apply to every profile; twenty independent held-velocity
probes check interpolation error. It changes only the static inverse, leaving
the outer controller and physical model parameters unchanged. Unreachable
requests remain explicit: steady saturates below the common 900 counts/s
request. No profile receives a separately tuned dynamic gain.

| Profile | Identified inverse, 80 ms: mean acquisition | Identified inverse, 160 ms: mean acquisition |
| --- | ---: | ---: |
| Reference | 0.784 s | 1.418 s |
| Precision | 0.972 s | 1.718 s |
| Rapid | 0.962 s | 1.586 s |
| Steady | 1.178 s | 2.158 s |
| Adaptive | 0.980 s | 1.734 s |

Static compensation removes the first experiment's failures without changing
the firmware. Thus those failures cannot establish that a profile is
intrinsically unusable. They do show the consequence of changing the mapping
under a controller trained for the old mapping. Reference remains fastest in
this noise-free model, and steady pays the largest timing cost. The residual
differences combine filtering, the nonlinear motor mapping, rate limits and
feedback; they do not uniquely measure filter latency.

The [fixed-controller method](PRECISION-009-TARGET-ACQUISITION.md),
[identified-controller method](PRECISION-009-IDENTIFIED-CONTROLLER.md),
[hosted fixed-controller data](../evidence/PRECISION-009/checkpoint-bb39bac/target-acquisition/summary.json)
and [development identified-controller data](../evidence/PRECISION-009/identified-controller-development/summary.json)
retain every trial and failure. The latter identifies its development runner
separately; final hosted qualification reruns both instruments on the final
candidate. None measures human adaptation or Fitts throughput.

## Transport and exact-source qualification

The publisher now requires a successful zero-motion all-up completion after
activation or lifecycle reset. Accepted relative movement remains terminal;
button retries never refund or replay it. A missing ESP-NOW completion reaches
a provisional 100 ms deadline, consumes movement with unknown delivery status,
and enters resumable full driver teardown before another generation may start.
Partial initialization cleanup uses the same quarantine boundary. A negative
test retains the limit of an API without a per-send callback cookie: an
identical-peer callback delivered after complete driver teardown is not
distinguishable if the required driver-quiescence assumption does not hold.

Final integration review reproduced a separate application ordering defect:
a left press retained behind a busy transport could be submitted after touch
became invalid, before scheduled dispatch supplied the safety release. The
actual production-C reproduction observed `touch_valid=0` with a newly serviced
pressed report. The correction retains a touch-release obligation and checks
the post-acquisition clock before repair. The next normal dispatch transfers
that obligation to the publisher before old button state can be serviced.
It covers explicit driver failure, successful reads rejected by conditioning,
stale data, backwards service time and touch recovery before the next slot.

The new regression also exercises backpressure, submission failure and output
handoff. An accepted `(21,-7)` relative displacement remains exactly `(21,-7)`
through every repair; it is never replayed. IMU-only failure preserves
independently valid held buttons, avoiding a manufactured release/re-press.
These are host-established lifecycle corrections, with no new wire bytes or
ordinary report cadence. The [transport review](TM-009-TRANSPORT.md) contains
the reproduction and implementation boundaries.

The companion receiver remains unchanged at
`a49d95e61dc910c7db139db0280f80a31d10bfc8`. Its actual parser, authentication,
session/replay state and sink are used by the independent host campaign:
**260,100 legal axis/button mappings**, **352 single-bit corruptions**, and
**nine transport schedules**. The
[complete result](../evidence/PRECISION-009/checkpoint-bb39bac/receiver-interoperability/receiver-interop.json)
counts deliberate movement loss. Out of 1000 generated unit-X reports,
healthy delivery applies 1000, 20% packet loss applies 800, and a 1.2-second
USB backpressure interval applies 850. Duplicate/reorder testing applies
exactly 1000 while rejecting 142 duplicates and 90 stale packets. No backlog
jump is used to hide the missing displacement. Entirely lost press/release
cycles cannot be reconstructed from later full-state repetition.

The hosted checkpoint passed 37/37 tests and all nine firmware images: ordinary,
diagnostic and raw USB; the four non-reference USB profiles; and reference/
adaptive public-fixture ESP-NOW builds. Each image is bound to clean source,
generated configuration, dependency lock, compiler and BIN/ELF hashes.
Ordinary USB's linked code excludes the checked Wi-Fi/ESP-NOW, BLE, CDC,
indicator and raw-capture initialization paths. The 24-bit production HID and
authenticated wireless golden contracts remain unchanged.

The [firmware audit](../evidence/PRECISION-009/checkpoint-bb39bac/firmware-ci-audit.json)
contains all image/configuration identities and the initial CI ownership
failure. That failure occurred before firmware compilation and was corrected
by trusting the exact checkout after SDK environment activation, with a
regression ensuring Git fatal errors are not misreported as ignore-policy
failures. Downloaded USB archive members and embedded application ELF digests
were [independently rechecked](../evidence/PRECISION-009/checkpoint-bb39bac/usb-archive-verification.json).
The final PR and its latest CI artifacts identify subsequent integration
regressions and exact final binaries; checkpoint evidence is not relabelled
as a build of a later commit.

After combining the custom-tuning and touch-fence fixes, the
[local integration gate](../evidence/PRECISION-009/integration-984b85d/verification.json)
passed **42/42 host tests**, including both actual-main capture roundtrips,
both target instruments and the fault-fence regression. Its repeat of all
19 frozen-reference cases covered 114,500 frames with zero unexpected
differences. The receipt records the exact source inputs, host compiler,
runner and fixture identities; it does not substitute for the later target
firmware build manifests.

## Owner decision still required

The [short physical procedure](PRECISION-009-PHYSICAL.md) starts with ordinary
USB reference/reference, then changes only motion to precision. It covers
three stationary starts and one moving start, small targets, large traversals,
hands-off drift, recentering, individual/simultaneous/held/released touch,
GPIO4 exclusion, USB recovery and actual privately paired wireless operation.
The previous hardware stop remains operative until the owner resumes it.

The raw TMR1 diagnostic build is a separate, bounded instrument. It records
existing native IMU and per-pin touch acquisitions, event clocks, logical
generation and synchronous publication disposition. Sequence gaps, dropped
observations and CRC failures remain visible. Neither an accepted simulated
report nor a captured submission establishes host delivery. Complete startup
history and exact configuration are necessary for state reconstruction.
Firmware and replay use the same transactional tuning function. Actual-main
roundtrips cover both the untuned reference and a precision configuration at
50% speed, 1.25-degree deadzone and exponent 2.3. Each reproduces all 850
generation decisions, neutral flags, group confidences and logical reports.
The raw frame does not embed all tuning values, so the saved sdkconfig and
all three overrides remain required for a custom-tuned capture.

Default admission needs physical evidence that finer targeting is useful
without unacceptable lag, drift, grip effort, unintended clicks or recovery
regressions. The software work reduces several uncertainties and makes the
remaining ones measurable. It does not close them by assertion.
