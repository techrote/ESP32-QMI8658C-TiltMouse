# TM-009 bounded diagnostic stream and offline decoder

This is a versioned diagnostic interface for a separately selected USB
qualification build. Ordinary USB remains a two-button relative mouse;
ordinary wireless retains its existing authenticated faikeow contract. The
hardware stop remains operative. The module and decoder perform no flashing,
device discovery, serial opening, radio initialization or extra acquisition.

## Source observations and ownership

The parent application passes the successful native QMI samples and touch
counts it already acquired. Acceleration and gyro remain in the native sensor
frame, before gyro bias correction and the established `(X,-Y,-Z)` mounting
rotation. This makes the saved bytes useful for independent algorithm replay.

Both sensor event fields are tri-state:

| Value | Meaning | Replay action |
| --- | --- | --- |
| `-1` | Acquisition error | Invalidate that source |
| `0` | No new acquisition this application iteration | Preserve the previous source and its age |
| `+1` | New acquisition | Consume the supplied native values at their acquisition timestamp |

The observation timestamp is separate from both acquisition timestamps and
the loop-entry timestamp passed to the BOOT sampler. Replay uses the latter
for BOOT hold/release timing, so variable acquisition delays do not change a
hold decision near a threshold.
Repeated diagnostic observations do not refresh sensor freshness. Device time
discontinuities remain visible in decoder metadata and are not normalized away.
Generated logical X/Y/buttons are observations of application behavior, not
proof of USB host receipt. `report_due` records every attempted scheduling slot,
including slots where safety/calibration prevents generation. `report_generated`
separately records the dispatch result; the caller zeros X/Y/buttons when no
logical report is generated. Keeping these flags separate allows replay under
a different touch or motion profile without losing scheduling boundaries.
The synchronous publication motion result and reason are recorded separately:
a generated nonzero delta may be dropped by a busy transport. Neither field
reports completion, acknowledgement or host delivery. Callers zero both fields
when no report is generated.

The binary stream must own its CDC byte path exclusively. The selecting raw
build initializes CDC but does not redirect ordinary text logging through
`tinyusb_console_init()`. Text can otherwise interleave inside a partially
written binary frame. Ordinary textual USB diagnostics retain their existing
console behavior. The caller's nonblocking writer may enqueue accepted bytes
and use a zero-wait flush; it must never wait for USB capacity.

## Fixed TMR1 v1 format

Every frame is exactly **124 bytes**. Integers are little endian and floats are
IEEE-754 binary32. `TMR1` identifies diagnostic format version 1. CRC32 is the
standard reflected IEEE polynomial `0xedb88320`, initialized/finalized with
all-one XOR, over bytes 0 through 119. It detects byte corruption and is not an
authentication mechanism. The authenticated radio format is unchanged.

| Byte offset | Length | Field |
| --- | --- | --- |
| 0 | 4 | ASCII `TMR1` |
| 4 | 2 | Frame size, 124 |
| 6 | 2 | Flags: bit 0 BOOT pressed; other bits reserved zero |
| 8 | 4 | Diagnostic capture-attempt sequence, unsigned modulo 32-bit |
| 12 | 1 | Motion profile identity |
| 13 | 1 | Touch profile identity |
| 14 | 1 | Signed IMU event |
| 15 | 1 | Signed touch event |
| 16 | 8 | Application observation time in microseconds |
| 24 | 8 | Native IMU acquisition time in microseconds |
| 32 | 8 | Touch acquisition time in microseconds |
| 40 | 12 | Native acceleration X/Y/Z in g |
| 52 | 12 | Native gyro X/Y/Z in degrees per second |
| 64 | 28 | Raw GPIO1..7 touch counts, seven unsigned 32-bit values |
| 92 | 1 | Signed logical X delta |
| 93 | 1 | Signed logical Y delta |
| 94 | 1 | Canonical left/right full-state bits |
| 95 | 1 | Scheduling slot attempted, 0 or 1 |
| 96 | 8 | Confidence of physical GPIO1..3 and GPIO5..7 groups |
| 104 | 1 | Neutral-valid flag, 0 or 1 |
| 105 | 1 | Logical report generated, 0 or 1 |
| 106 | 1 | Synchronous publication motion result: 0 none, 1 accepted, 2 dropped |
| 107 | 1 | Synchronous publication reason, values 0..7 below |
| 108 | 4 | Saturating count of locally dropped diagnostic frames |
| 112 | 8 | Loop-entry time passed to the BOOT sampler, in microseconds |
| 120 | 4 | CRC32 of preceding 120 bytes |

This is the initial unreleased TMR1 draft. The earlier 116-byte working draft
was extended before any physical capture or release; it is not accepted by
this decoder. Subsequent incompatible formats must receive a new version.

Profile numbers must be interpreted with the exact build's profile registry
and configuration manifest. TMR1 does not embed custom speed/deadzone/exponent
values. When custom tuning is enabled, provide all three settings from that
build's sdkconfig to the replay runner using its
[explicit tuning options](PRECISION-009-REPLAY.md#replaying-custom-tuning).
Confidence group order differs from the owner
button placement: GPIO5..7 is canonical left; GPIO1..3 is canonical right.
The canonical button byte has already had that placement applied exactly once.
Publication reasons preserve the existing `tm_mouse_publish_reason_t` values:
0 OK, 1 inactive, 2 invalid, 3 not ready, 4 busy, 5 submit failed, 6 expired,
and 7 release first. They describe that dispatch attempt only; retained release
obligations may be serviced on later iterations.

## Bounded publication policy

`tm_raw_capture_t` has one 124-byte pending frame, counters and scalar state.
There are no dynamic allocations, acquisition calls, retry queue or private
transport initialization. `tm_raw_capture_tick()` calls its writer at most
once per application iteration with at most the unaccepted portion of 124 bytes.
The pending frame is immutable until all of it is accepted or it is abandoned.

If a previous frame remains pending, the current observation is dropped and
its attempt sequence is still consumed. A pending frame is abandoned at a
100-ms age bound. That iteration also drops its current observation; the next
iteration can start a fresh frame. A backwards/repeated caller clock, invalid
metadata or a writer returning more bytes than offered also abandons safely.
This can leave a partial frame in the saved byte stream; the decoder explicitly
resynchronizes rather than treating it as a valid sample.

`queued_frames` counts frames fully accepted by the writer, not physically
received by the host. `dropped_frames` includes skipped current observations
and abandoned earlier frames. Writer, clock, invalid-sample and abandonment
counters are distinct and saturating. Sequence wrap is intentional. Diagnostic
loss never changes pointer state, button state, IMU data or touch calibration.

At one observation every 4 ms, the proposed stream produces 31,000 bytes/s
before USB framing. That is an arithmetic data rate, not a measured target
throughput or latency result. CPU cost, host acceptance rate and any impact on
the existing report schedule still require the exact firmware's qualification.

## Saved-file decoding

The standard-library-only decoder accepts an existing regular file containing
saved binary bytes. It rejects device and pipe inputs and has no acquisition
dependency. Example:

```sh
python3 tools/decode_capture.py saved-capture.bin \
    --output decoded.csv --metadata decoded.json \
    --observations observed-reports.csv
```

The primary CSV is the shared replay schema with 21 columns:

```csv
timestamp_us,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,raw1,raw2,raw3,raw4,raw5,raw6,raw7,boot,imu_valid,touch_valid,imu_timestamp_us,touch_timestamp_us,report_due,boot_timestamp_us
```

`imu_valid` and `touch_valid` preserve the tri-state event values above. Native
float values use nine significant digits, sufficient to round-trip binary32.
The optional observation CSV retains captured sequence/profile identities,
logical deltas/buttons, `report_generated`, `publish_motion`, `publish_reason`,
neutral state, physical-group
confidence and local drop count; it is separate so the shared input schema is
unchanged. `report_due` remains the scheduling-slot flag in the shared CSV.

The decoder reads fixed-size chunks, keeping at most 123 unprocessed bytes
between chunks. It validates magic, length, CRC and reserved/enum fields before
accepting a frame. On damage it scans forward for the next complete valid
frame. The JSON sidecar records exact input SHA-256, byte accounting, decoded
frames, sequence gaps/duplicates/resets, nonmonotonic device time, CRC/header/
field errors, discarded bytes, trailing/truncated bytes and observed profile
counts. It preserves nonfinite sensor values as diagnostic observations and
counts them instead of silently replacing them with fabricated measurements.

`--strict` returns a nonzero exit code on any reported or detected loss,
corruption, discontinuity, trailing bytes or nonfinite values. The cumulative
device drop count may include losses before the saved interval; strict mode
deliberately rejects that case too. Without strict mode the decoder can salvage
valid frames while retaining every limitation in metadata. A file with no valid
frame always fails. Successful decoding establishes byte integrity only; it
does not establish physical control quality, complete acquisition coverage,
real radio behavior or device-to-host latency.

Exact target-state reconstruction also requires capture from the first
initialized iteration, continuous sequence and matching source/configuration.
A mid-session capture lacks preceding gyro-bias, baseline and debounce history.
Strict decoding checks byte/discontinuity evidence; it does not reject a
nonzero first sequence or manufacture that missing initial state. Such a
capture supports exploratory candidate replay only.

## Software qualification

`raw_capture` validates the actual C implementation against an independently
constructed Python `struct.pack`/`zlib.crc32` golden frame, and checks partial
writes, immutable pending bytes, zero progress, exact timeout, invalid writer
counts, backward/duplicate clocks, invalid input, saturation and sequence wrap.

`raw_capture_decoder` obtains a frame from the compiled C implementation, then
checks Python decoding across one-byte through large chunk boundaries. It
exercises CRC corruption, embedded partial frames, resynchronization, truncated
tails, reserved/enum errors, sequence wrap/gaps/duplicates/resets, nonfinite
samples, tri-state preservation and strict CLI outcomes. These are deterministic
host tests. The initial implementation passed both tests before integration;
integrated firmware and diagnostic-isolation qualification remain separate.

`app_main_capture` includes the actual target `app_main.c` with deterministic
clock, sensor and USB I/O fakes. It checks every accepted frame against native
acquisition values, both source-event fields, source/BOOT/observation timestamps,
profile identities, confidence, neutral state and generated logical reports.
An injected publication-busy interval verifies that eight generated reports
retain their logical deltas while recording the dropped/busy disposition.
The synthetic run includes no-data and error events, delayed acquisitions,
both buttons independently and together, motion, and a BOOT hold exactly at the
600-ms boundary. Every iteration permits at most one CDC queue call and every
flush must use zero timeout.

Repeating the same 850 iterations with a writer accepting all data and a writer
accepting no data produced identical 396 logical reports (99 containing motion)
and identical 850 IMU/425 touch acquisition counts. The full writer accepted
850 diagnostic frames; the blocked writer was called 818 times, with the
remaining iterations respecting pending-frame abandonment. These numbers are
deterministic host results for the reference profile and synthetic fixtures;
they establish application behavior under the callback contract, not target
CPU cost, real CDC throughput or USB host receipt.

`capture_replay_roundtrip` asks that actual-main fixture to save its complete
frames to a regular temporary file, decodes them through the command-line
decoder in strict mode, and supplies the resulting shared CSV to `tm_replay`
with reference motion and touch. All 850 generation flags, neutral flags,
physical-group confidence values and logical report deltas/buttons agree;
396 reports are generated. A replay row without generation retains its last
logical button state in its `buttons` column, while capture explicitly writes
zero for an absent report; the test compares the actual generated button
reports using that documented distinction. The eight publication-busy events
remain observations rather than simulated host-delivery results.

The same path is also qualified for a precision build with 50% speed, a 1.25°
deadzone and exponent 2.3. `capture_replay_roundtrip_tuned` supplies those exact
overrides to the shared C runner and requires matching reports, neutral and
touch confidence. Its negative control replays the same input with the untuned
precision preset and requires different pointer motion, so silently ignoring
both implementations' overrides cannot produce a false pass.

This roundtrip covers the fixture's single no-data and source-error events,
not every target driver retry/reinitialization lifecycle. In particular, a
long no-data interval can reset the target's gyro-bias runtime internally;
replay resets its bias when the next acquisition reveals the stale gap.
Intermediate readiness and retry counters are not asserted identical. Saved
traces that start after initialization, contain gaps or omit lifecycle history
must not be presented as complete reconstruction of the running device.

When operator-present testing is authorized again, save the CDC stream as raw
bytes rather than a terminal's reformatted text. Decode and inspect the JSON
before using a trace to compare algorithms. Retain capture gaps and unavailable
intervals in conclusions; do not interpolate missing touch transitions or
sensor observations into a physical pass.
