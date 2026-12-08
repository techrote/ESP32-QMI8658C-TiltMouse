# TiltMouse precision instrument 009

Disposition: **Experimental / Draft / HOLD**. This is an owner-requested
research and implementation extension of Draft PR #25. It is not acceptance
of TM-008, closure of release issue #9, or permission to resume hardware work.
The preceding owner-directed stop remains operative. No image in this campaign
has been flashed by the engineering team.

## Scope and preserved physical corrections

The frozen reference is `884be6619df988d69bfe1e1e4a8e520edcf9e6c7`.
The last physically installed source and previous unflashed diagnostic image
are recorded in [the intake manifest](../evidence/PRECISION-009/intake.json).
The observed startup acquisition was **8.636711 seconds**, with 73 rejected
windows. A two-second startup is an engineering objective, not a measured pass.

Both sensor vectors retain the native-to-control `(x,-y,-z)` rotation.
Freshness is assessed after acquisition. Default X inversion and Y direction,
bounded stationary gyro correction, GPIO5–7 left / GPIO1–3 right, GPIO4
exclusion, simultaneous buttons and full-state release semantics are preserved.
USB remains a two-button, 24-bit relative mouse. The authenticated faikeow
FNA1/platform-v1 relative_mouse bytes and receiver ownership are unchanged.

The parent owns the shared replay contract, frozen fixtures, integration,
configuration, qualification and admission. Exactly three specialist agents
implemented and tested motion, touch and transport respectively. Their code
uses shared production C components; replay does not substitute Python filters.

## Selectable motion profiles

Only **reference** is the default. Profiles are independent of the touch mode.
All values below are build settings and synthetic-test candidates, not physical
comfort or accuracy claims. Tilt angles refer to the established control frame.

| Profile | Estimator | Deadzone | Near-neutral linear gain | Maximum speed | Curve exponent | Angle filter cutoff |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| `reference` | Existing complementary filter | 3.0° | 0 counts/s/° | 900 counts/s | 1.6 | Added filter disabled |
| `precision` | Existing complementary filter | 0.5° | 3.0 counts/s/° | 900 counts/s | 2.0 | 8–35 Hz, speed adaptive |
| `rapid` | Existing complementary filter | 1.5° | 4.0 counts/s/° | 1800 counts/s | 1.6 | 14–45 Hz, speed adaptive |
| `steady` | Existing complementary filter | 2.0° | 2.0 counts/s/° | 850 counts/s | 2.1 | 2.2–30 Hz, speed adaptive |
| `adaptive` | Gravity vector with acceleration/innovation confidence | 0.7° | 3.5 counts/s/° | 1200 counts/s | 2.0 | 5–40 Hz, speed adaptive |

Added profiles use continuous soft-deadzone onset, bounded derivative-sensitive
filtering, residual hysteresis and retained subpixel accumulation. Precision
is intended to make small angles useful; rapid provides more travel per tilt;
steady trades response time for reduced short-period motion. None automatically
changes neutral during a sustained intentional tilt.

The non-reference profiles add a stationary-confidence gate requiring at least
32 samples and 128 ms after bias readiness. Reference retains its existing
32-sample gate. Only `adaptive` enables bounded skipping of isolated gyro-bias
span outliers; the one-second duration, minimum sample count, raw offset bounds,
freshness checks, finite checks and frozen operational bias remain in force.

Adaptive complementary and gravity-vector estimators were both implemented.
The vector representation handles cross-axis body rotation without maintaining
unobservable yaw. A full quaternion does not supply a yaw reference absent
another sensor, so no unnecessary yaw state was added. Strong innovation
rejection reduces a short false-gravity disturbance, but a gyro-only error can
remain for roughly 16.5 seconds versus roughly 1.5 seconds in reference. This
negative result is why precision, rapid and steady retain reference fusion.
See [motion experiments and limits](PRECISION-009-MOTION.md).

## Touch modes and interaction boundaries

`reference` retains the established normal-domain thresholds and grouping.
`adaptive` independently opts into bounded per-channel baseline/noise tracking,
bounded common-mode rejection, group confidence and quiet rearming. Invalid
or stale acquisitions release safely; debounce and rearm evidence cannot span
a stale acquisition gap. GPIO4 participates only as a reference/diagnostic
observation and never produces a click.

Localized left, right, both-held, long holds and release have executable tests.
Group confidence is a clipped threshold score, not a probability or a wet
contact classifier. It can be high before debounce or quiet rearming completes;
the validity and armed gates remain necessary. Two-frame local pulses still
produce false presses in both conditioners in the retained noise fixture.
The adaptive mode rejects several synthetic coupled/noisy patterns, but cannot
reliably distinguish a real broad two-button contact from a matching common-mode
disturbance. A stable contact present during startup is also ambiguous without
an independent untouched baseline. Wet/noisy-contact robustness is therefore
fixture-specific, not established for skin, moisture or this physical device.
See [touch comparison and rejected extensions](TM-009-TOUCH-PRECISION.md).

No scroll or gesture profile changes the production descriptor or wireless
profile. Related ESPsand hardware does not establish slider semantics for this
mouse. A wheel would require a separately versioned, explicitly opt-in end-to-end
profile and evidence that ordinary button recognition remains reliable; that
candidate is deferred rather than mixed into this two-button contract.

## Configuration without editing C source

Use `idf.py menuconfig`, then **TiltMouse precision profiles (experimental)**.
Select motion and touch independently. Optional tuning changes speed from
25–200%, deadzone from 0–10°, and exponent from 1.0–4.0. Speed scales both the
near-neutral linear term and the large-motion gain/limit. These settings never
change axis directions, physical button assignment or wire contracts.

The target and offline replay use one shared tuning implementation with exact
integer percent/millidegree/thousandth units. Replay accepts explicit speed,
deadzone and exponent overrides; see [the configuration mapping](PRECISION-009-REPLAY.md#replaying-custom-tuning).
Keep the exact sdkconfig and manifest with raw captures. TMR1 profile IDs alone
do not identify customized values, and enabling custom tuning applies all
three menuconfig settings even when some were left at their menu defaults.

The upper speed range can reach the inherited signed 8-bit report limit after
a long accepted report interval. For example, rapid at 200% can request 3600
counts/s: an ordinary 8-ms slot stays below 29 counts, while 40–50 ms at that
speed exceeds 127 counts. The existing bounded integrator clips excess motion;
tuning does not enlarge the HID contract or silently queue a catch-up burst.

Checked-in defaults under `config/profiles/` support reproducible builds. In
the pinned ESP-IDF v6.1 environment, from a clean checkout:

```sh
# Arguments: role, motion profile, touch profile, fresh build directory.
bash tools/build_qualification.sh usb reference reference build/firmware-usb
bash tools/build_qualification.sh usb precision reference build/firmware-precision
bash tools/build_qualification.sh diagnostic reference reference build/firmware-diag
bash tools/build_qualification.sh raw precision adaptive build/firmware-raw
```

The helper builds and checks artifacts only. It never opens a device and never
runs a flash or monitor target. It refuses a reused sdkconfig path so stale
menu selections cannot silently change the requested identity. Ordinary custom
development remains available through `idf.py` and explicit SDKCONFIG paths.

`espnow-fixture` creates the published CI-only pairing temporarily, refuses to
overwrite any existing local pairing, and removes its test header on exit.
Its image is compile/interoperability evidence and **not an owner deployment
image**. Real-pair firmware still requires the existing private provisioning
workflow. No private pairing was requested or copied into this campaign.

## Replay, capture and quantitative evidence

[The results and admission report](PRECISION-009-RESULTS.md) collects the
quantitative comparisons, retained failures, source identities and owner
evaluation priorities. The underlying JSON, CSV and archive receipts remain
available independently of the narrative.

[The replay contract](PRECISION-009-REPLAY.md) defines native sensor values,
tri-state acquisition events, separate sensor/BOOT/publication clocks, raw
per-pin readings and scheduler slots. The executable links the production
gyro-bias, orientation, motion, touch, application and bounded publisher code.
An alternate source root compiles the same harness against the frozen PR head.

`tools/precision_replay.py` generates deterministic labelled fixtures and
compares profiles on identical traces. Its inspection view includes native
accelerometer/gyro signals, reconstructed orientation and neutral, per-pin
touch, group confidence, button state and accepted simulated pointer output.
All fixture manifests distinguish synthetic data from the one explicitly
synthetic reconstruction of archived bias means. Sparse TM-008 snapshots are
not represented as a full-rate measured trace.

The separate raw diagnostic build emits [TMR1](TM-009-RAW-CAPTURE.md) on an
exclusive CDC interface, using existing acquisitions and a bounded writer.
Sequence gaps, dropped observations, CRC failures and partial frames remain
visible. Text diagnostics and ordinary USB do not acquire that writer.
Logical report generation, transport acceptance and host delivery are different
events; no capture or simulated sink claims unobserved host delivery.

The campaign retains negative findings, including recovery after gyro-only
disturbance, false movement from unit-norm translation under reference fusion,
unidentifiable broad touch and deliberate movement loss during backpressure.
Closed-loop target experiments use a fixed simulated controller; they do not
measure human targeting time, Fitts throughput or hardware latency.
Their [model, negative results and raw trajectory outputs](PRECISION-009-TARGET-ACQUISITION.md)
remain separate from the identical-input open-loop comparisons.
The [separate identified-controller study](PRECISION-009-IDENTIFIED-CONTROLLER.md)
measures every profile's stationary curve through the same C runner and common
procedure. Compensating that static curve removed the fixed-controller failures
without changing the firmware. The remaining response costs and all original
failures are retained; neither experiment measures how a person adapts.

## Transport reliability and qualification

The selected publisher now owes an explicit zero-motion all-up report after
activation or lifecycle reset. A successful completion from the current state
revision clears that obligation. Relative movement already accepted is never
refunded or resent as a button-state retry.

ESP-NOW has a provisional 100-ms callback deadline. A missing completion
consumes the unknown-delivery movement, quarantines the generation and performs
resumable full driver teardown before a new generation may start. Partial
initialization cleanup follows the same boundary. This prevents permanent busy
state and duplicate movement through blind retransmission. ESP-IDF supplies no
per-send callback cookie; the documented driver-quiescence assumption and its
negative test remain explicit in [transport evidence](TM-009-TRANSPORT.md).

The receiver is tested from its exact source at
`a49d95e61dc910c7db139db0280f80a31d10bfc8`, including packet authentication,
replay/session checks, loss/duplication and timeout behavior. No companion
source change is required or included. Loss of motion during unavailable
transport is counted and remains preferable to a delayed backlog jump under
the existing latest-first contract.

[Build evidence](TM-009-FIRMWARE-EVIDENCE.md) binds a clean pre-build source
snapshot to the final source tree, generated configuration, dependency lock,
compiler, linked role isolation, HID descriptor and exact BIN/ELF hashes.
CI builds the required variants from the actual PR head. Artifacts include
the configuration and supporting metadata, not just an assertion of success.

All host/CI results remain distinct from physical acceptance. Follow the
[minimal owner procedure](PRECISION-009-PHYSICAL.md) only after the owner
explicitly resumes hardware activity. Default admission remains HOLD.
