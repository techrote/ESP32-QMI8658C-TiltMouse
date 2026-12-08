# TM-009 experimental touch conditioning and raw-pin replay

Disposition: **Experimental / Draft / HOLD**. No flashing, serial-port access,
radio operation or physical test is performed by these tools. The preceding
hardware stop remains in force. The TM-008 physical result and unflashed image
retain their separate source/binary identities.

## Selection and preservation

`tiltmouse_touch_buttons_default_config()` retains reference conditioning:
16-frame startup calibration, the original per-pin normalization and adaptive
baseline/noise estimates, original fusion thresholds, two-frame press/release
debounce and the existing group baseline freeze. The added configuration
validation rejects nonfinite values, and zero or fully saturated raw counters
now release rather than entering arithmetic with an unusable baseline.

`tiltmouse_touch_buttons_adaptive_config()` selects a separate experimental
policy. Touch selection is independent of motion selection. A precision or
adaptive motion profile does not implicitly admit new button behavior.

The pure API's historical `left_pressed` means physical GPIO1..3 and
`right_pressed` means physical GPIO5..7. Application placement still maps
GPIO5..7 to canonical **left**, GPIO1..3 to canonical **right**, once before
either output adapter. GPIO4 never asserts a button. No mouse report, USB
descriptor, authenticated wireless packet or receiver contract changes here.

## Candidate mechanism

Each pin retains its own baseline and noise estimate. For raw count `x_i`
and baseline `b_i`, the signed fractional response is `(x_i - b_i) / b_i`.
The shared response is the nonnegative minimum of three observations:

- GPIO4's fractional response;
- the median response of GPIO1..3;
- the median response of GPIO5..7.

Thus correction requires GPIO4 and at least two electrodes in each group to
support the shared disturbance. GPIO4 alone, or one isolated cross-group
outlier, cannot authorize subtraction. A true localized contact remains above
the shared component. A both-held signal with a quiet GPIO4 remains intact.
Ratios, rather than raw count differences, accommodate distinct pin baselines.

The candidate subtracts at most 3% of each pin's baseline, with a configurable
gain bounded from zero to one. It then uses the existing positive-evidence
normalization, fusion, hysteresis and debounce. A supported shared response
above the configured bound is ambiguous: the candidate releases both groups,
retains the trusted baselines and waits for quiet input. It does not infer a
wet finger or hardware fault merely from that waveform.

Quiet per-channel baseline changes are limited to 0.02% of baseline per scan.
Noise adaptation measures half the absolute difference between consecutive
conditioned samples, capped at 0.1% of baseline before its EWMA. This avoids
treating slow baseline lag as noise or allowing one release/recovery step to
raise the noise floor indefinitely. Held/candidate groups and channels with
raw evidence at or above the existing freeze threshold retain their baselines.
No winner-takes-all group policy suppresses legitimate simultaneous buttons.

The candidate requires a 32-frame startup window whose per-channel peak-to-peak
span is at most 0.4% of baseline, followed by eight raw-quiet frames. An unstable
window restarts with fixed memory and saturating diagnostic counts. A constant
synthetic frame stream at 8 ms intervals first arms at 320 ms, versus 128 ms
for the reference. Those times describe touch logic only; they are neither
whole-device startup measurements nor the physical 8.637-second neutral result.

## Fault and recalibration boundary

Call `tiltmouse_touch_buttons_invalidate()` on acquisition error or stale input.
Reference mode performs its existing calibration reset. Adaptive mode releases
immediately but preserves an already trusted baseline; a continuing held
contact cannot recalibrate itself into a false idle. Eight consecutive quiet
frames must precede a fresh press. Before first calibration, invalidation
restarts the bounded calibration window.

The application also checks the interval between successful touch acquisitions
before replacing its last acquisition timestamp. A gap greater than the
configured freshness limit invalidates either mode even when the next report
has not yet been dispatched, or the candidate was already unarmed. Otherwise
five quiet frames before a long interruption and three afterward could falsely
complete one recovery window. The freshness boundary is inclusive: a gap equal
to the limit remains acceptable. Duplicate, backward and zero timestamps do
not refresh or advance touch processing; callers convert rejection to a source
error through the existing error path.

Application validity must include all three output flags:
`calibrated && input_valid && armed`. The application's existing touch-fault
policy then releases and withholds pointer movement while touch is unsafe.
Repeated pressure changes during a held recovery gesture cannot synthesize a
second click. A genuine persistent positive hardware baseline change can keep
the candidate unarmed; an explicit fresh calibration/restart with released
electrodes is then required. It must not silently learn an unknown held contact.

A static contact present before any trusted baseline is fundamentally ambiguous.
The initial calibration can absorb it, but does not emit a click. Releasing the
contact permits ordinary baseline recovery. This limitation is exercised by a
negative control; no software-only startup-touch detection is claimed.

## Per-pin observations and independent replay

The output retains the original normalized evidence, baseline, noise and
reference evidence. It adds raw evidence before subtraction, signed fractional
response, the bounded shared component, the shared-limit flag, validity/armed
flags and two group confidence scores. Confidence is a normalized score against
the selected press criterion, clipped to `[0,1]`; it is not a calibrated
probability. Scores are ordered GPIO1..3, then GPIO5..7. Evidence is computed
before adaptation; baseline/noise fields show the state after that scan.

`tools/touch_replay.c` is an independent offline instrument linked to the same
production C module. Its input is versioned here as raw-pin CSV v1:

```csv
timestamp_us,raw1,raw2,raw3,raw4,raw5,raw6,raw7,touch_valid,expected_groups
8000,10000,10000,10000,10000,10000,10000,10000,1,0
```

`raw1..raw7` are unmodified unsigned per-pin counts. Timestamps must be strictly
increasing, nonzero device microseconds. `touch_valid=0` represents acquisition
failure. A gap greater than the existing 100-ms source freshness hypothesis
also invalidates before the next valid sample. `expected_groups` is fixture or
operator annotation, never algorithm input: bit 0 is GPIO1..3, bit 1 GPIO5..7.
Use zero when no intended output is known, and do not interpret accuracy metrics
without reliable annotations. Zero/saturated raw counters remain replayable
invalid observations; malformed, overflowing or truncated CSV is rejected.

The tool writes both profiles' states, pin evidence/baseline/noise and group
confidence on each identical sample. It does not acquire hardware data. The
separate [TMR1 diagnostic capture](TM-009-RAW-CAPTURE.md) records the unchanged
per-pin observations for the shared replay schema while keeping production
telemetry disabled; its decoded pin columns can be adapted to this schema.

After the host CMake fragment is included, build and run:

```sh
cmake -S tests/host -B build/host -G Ninja
cmake --build build/host
build/host/touch_replay raw-pins.csv > replay.csv
python3 tools/compare_touch.py --replay build/host/touch_replay \
    --output build/touch-comparison --check --plot
```

Comparison data generation requires only Python's standard library. `--plot`
additionally uses matplotlib. Outputs include 17 deterministic synthetic traces,
both profiles' full replay outputs, a metrics CSV, JSON manifest with source,
executable, input and output hashes, and optional PNG/SVG comparisons. None of
the generated traces is presented as archived physical data: the repository's
TM-008 archive contains no full-rate per-pin capture suitable for this replay.

## Quantitative comparison and retained failures

At an 8-ms synthetic sample cadence, the checked comparison gives:

| Scenario | Reference | Adaptive candidate |
| --- | --- | --- |
| Uniform 0.8% shared disturbance, no intended button | 2 false press edges; 1000 ms extra-button state | 0 false press edges; 0 ms extra-button state |
| GPIO5..7 contact with lesser GPIO1..4 coupling | 1 wrong-group press; 1000 ms extra-button state | 0 wrong-group presses; 8 ms release debounce |
| Held contact through a fault, then pressure change and a fresh later press | 1 unintended re-press; 1 missed later press | 0 unintended re-presses; 0 missed later presses |
| Localized simultaneous contacts | Both recognized; 8 ms sampled response | Both recognized; 8 ms sampled response |
| 50-second both-held, GPIO4 quiet | Stable; 8 ms press/release transition tail | Stable; 8 ms press/release transition tail |
| 48-second bounded idle noise; GPIO4-only contact; one-frame impulses | No false presses | No false presses |
| Real both-held represented by an identical signal on all seven pins | Both recognized | **Both suppressed: 2 missed presses** |
| Two-frame local pulses labeled as noise | **50 false presses** | **50 false presses** |

The 8-ms response measures the difference between the first changed sample
and the second debounce sample. It excludes sampling phase, acquisition time,
transport, USB host scheduling and pointer processing. An already falsely
asserted group can have a zero matching-state delay; that does not make it
faster or correct. Metrics separately report false edges and incorrect-state
durations to expose this case.

The two retained failures are essential admission limits. Shared subtraction
cannot distinguish uniform interference from genuine two-handed contact that
raises GPIO4 identically. Two consecutive local pulses cannot be distinguished
from a deliberate short tap without changing latency or requiring new evidence.
The candidate also cannot promise rejection of arbitrary nonuniform coupling,
water, conductive debris or wet fingers. These are reasons to keep reference
defaults and collect controlled raw traces, not to tune thresholds until a
hand-selected synthetic trace passes.

## Gesture/scroll assessment

No scroll or spatial gesture behavior is admitted. A single broad response can
represent environmental coupling, one touch spanning the row, or two contacts;
the negative controls demonstrate this observability problem. A centroid or
winner-takes-all slider would discard supported simultaneous-button behavior.
Current physical records do not justify a reliable directional gesture profile.
The raw-pin/score interface enables future offline evaluation without changing
ordinary mouse behavior. Any future wheel descriptor or wireless gesture
profile requires a separate, explicitly versioned opt-in contract.

## Qualification and next physical evidence

The original 17 host tests continue to pass. `touch_precision` adds eleven
deterministic campaigns, including a ten-minute both-held run, invalid counters,
unstable/held startup, preserved baseline through faults, supported common-mode
correction, raw scaling, GPIO4 exclusion under every fusion policy and explicit
negative controls. `touch_replay_schema` verifies parser and counter boundaries;
`touch_comparison` regenerates the 17 scenarios through production C.
`touch_pipeline_recovery` exercises the integrated application's acquisition
timestamp boundary, including interrupted quiet rearm, held input reacquired
before dispatch, interrupted reference calibration, debounce boundary equality
and rejected clocks. These are synthetic software regressions.

For operator-present acceptance, retain the reference firmware first. Capture
separate sustained GPIO5..7 left and GPIO1..3 right contacts, both held, GPIO4
alone, releases, pressure changes and long holds, then repeat with the candidate
under the same grip. Include environmental/common response and an explicit
touch fault/rearm test. Record raw pins and canonical host button states so
shared rejection, false clicks, lost holds and release delay can be compared.
Any loss of genuine both-held behavior keeps the candidate unaccepted. No
physical trial is authorized by this document alone.
