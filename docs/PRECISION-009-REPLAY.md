# Precision instrument 009: replay contract

Disposition: **Experimental / Draft / HOLD**. This research mission extends
PR #25; it does not satisfy the separate TM-009 release issue or close TM-008.

## Frozen reference and ownership

The reference is PR #25 at
`884be6619df988d69bfe1e1e4a8e520edcf9e6c7`, based on main
`2be851985fefb55bc0df3063b66896c4ec900092`. The receiver reference is
`a49d95e61dc910c7db139db0280f80a31d10bfc8`. The parent owns integration,
replay/analysis, firmware configuration, build identities and admission.
Three specialists own motion, touch and transport respectively.

Preserve native-to-control rotation `(x,-y,-z)` on both sensor vectors,
post-acquisition freshness, bounded stationary gyro bias, X inversion,
GPIO5..7 canonical left / GPIO1..3 canonical right, GPIO4 exclusion,
full two-button state, the 24-bit HID report and authenticated faikeow bytes.

The last installed source is `e8cfa99c3780df1296eb0fe76678224f67a33436`.
The prior unflashed diagnostic application is SHA-256
`69918e8fc3cad9cc1dfc865ec5f646d71100963756705bbe61add259a060e984`.
The observed startup qualification time was **8.636711 seconds**, with 73
rejected windows. Two seconds remains an objective, not a physical pass.
No hardware operation is authorized by this campaign.

## Input CSV version 1

UTF-8, one header, comma-separated numeric fields, LF or CRLF. Required columns:

```text
timestamp_us,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,raw1,raw2,raw3,raw4,raw5,raw6,raw7,boot,imu_valid,touch_valid
```

Axes are the **native QMI frame before bias subtraction and frame rotation**.
Raw capacitive values are independent GPIO1 through GPIO7 measurements.
`timestamp_us` is device monotonic time after the included acquisitions;
the runner does not reinterpret this as host arrival time. `boot` is 0 or 1.
Each validity field is 1 for a new acquisition, 0 for no new acquisition,
or -1 for a driver fault. Repeated or backward timestamps are intentionally
permitted as fault stimuli, never sorted or repaired by the runner.

Optional columns `phase`, `truth_roll_deg`, `truth_pitch_deg`, `target_x`,
`target_y`, `sink_ready`, `imu_timestamp_us`, `touch_timestamp_us`,
`boot_timestamp_us` and
`report_due` describe evaluation or scheduling. Truth and targets are used
only by analysis. They never enter the firmware estimator. Sensor timestamps
default to `timestamp_us`; BOOT timestamps default to `timestamp_us` but the
raw stream records the actual pre-acquisition loop clock. Sink readiness
defaults to true. With no explicit
report_due, the runner collapses elapsed time to one report every 8 ms, as the
target does. There is no replay of missed report slots.

The executable links production C modules for gyro bias, board-frame mapping,
orientation, motion, touch, application state and logical publication. The
analysis script does not reimplement the filters in Python. An alternate
source root allows the same harness to compile against the frozen reference.
USB/radio hardware are replaced by an explicitly simulated bounded sink;
accepted output is not claimed to be physical delivery.

## Evidence classes and metrics

Every fixture manifest declares `synthetic`, `synthetic_reconstruction`, or
`archived_physical`. The TM-008 CSVs contain sparse snapshots and aggregate
windows, not dense raw traces. They must not be interpolated and presented
as measured motion. Synthetic reconstructions may use their reported means
and spans only when labelled and linked to those observations.

Compare every profile on identical open-loop inputs. Record readiness time,
orientation error against synthetic truth, stationary path length and net
drift, emitted counts, first-output delay, return settling, axis symmetry,
report saturation, transitions, missed/false button states, and recovery.
Report configured filtering cost and latency separately. Target-acquisition
experiments use an explicitly documented scripted controller; their timings
are algorithm/controller simulation, not human task time or device latency.

The reference profile remains the default until owner-present evidence
supports a change. Failed candidates and adversarial cases remain in the
comparison. There is no requirement that one profile win every metric.

## Integration boundaries

- Motion: additive profile API; existing default configurations remain the
  reference. Invalid numeric input must fail closed without undefined casts.
- Touch: reference or opt-in adaptive conditioning; confidence is reported in
  physical group order and mapped to canonical button bits exactly once.
- Transport: one owner, bounded publication, complete current button state,
  no retry or refund of accepted relative movement. Lost callback recovery
  must fence completion ambiguity before allowing a new submission.
- Diagnostics: explicit USB-only configuration, bounded capture and no
  change to ordinary USB/RF startup or the HID/wire contracts.

All comparisons are host evidence until the physical procedure is executed
by the owner. No synthetic result qualifies radio range, USB enumeration,
touch separability, perceptual smoothness, or end-to-end device latency.
