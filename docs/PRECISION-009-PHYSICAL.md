# Minimal owner qualification for precision instrument 009

**HOLD: do not execute until the owner explicitly resumes hardware activity.**
This procedure is an owner handoff. No unattended flashing, serial-port probe,
USB operation or RF operation was performed for this campaign.

Use one candidate at a time, keep a known-good recovery image available and
record its exact manifest, application SHA-256, motion/touch profile, tuning,
host OS, pointer-speed/acceleration settings and display scale. Preserve the
normal 24-bit mouse descriptor. A public wireless CI fixture is not deployable;
actual RF requires the existing privately paired sender and receiver.

## Efficient order

Start with reference motion/reference touch in ordinary USB. Compare precision
motion with reference touch only after that baseline passes. Compare adaptive
touch separately so a changed motion curve does not obscure a button problem.
Reserve the adaptive estimator for a final explicit experiment because its
gyro-disturbance recovery regression is known. Keep identical host settings.

| Check | Minimal operation after owner resumes | Record and admission condition |
| --- | --- | --- |
| Startup | Three stationary cold starts, hands away from touch until ready; then one deliberately moving start | Power/reset-to-ready and first-acquisition-to-ready separately; no movement before IMU neutral or click before valid armed touch; moving startup must wait for rest. Report every time, including values above two seconds. |
| Slow targeting | Ten small targets approached from alternating directions; same geometry/settings for reference and precision | Completion time, overshoot/corrections, missed/extra clicks, perceived effort and raw capture identity. Improved counts alone do not establish comfort. |
| Rapid movement | Ten long traversals, alternating directions, ending on a target | Travel time, saturation, overshoot, stop time and directional asymmetry. No delayed jump after stopping. |
| Neutral/drift | Two 60-second hands-off periods: after startup and after motion | Host displacement, neutral/bias changes, fault counts. Established neutral must not follow sustained intentional tilt. |
| Recenter | Hold a comfortable nonzero tilt, perform one ordinary BOOT hold/release, then move away and return | One recenter event, predictable stop/return, no click, no changed gyro bias merely due to recenter. |
| Touch | Ten left, ten right, ten simultaneous presses; 30-second hold on each and both; release each side independently; ten GPIO4 touches | Correct GPIO5–7 left/GPIO1–3 right mapping; no wrong-group or GPIO4 click; both-held and independent releases retained; no re-press after a fault until fresh quiet evidence. |
| USB recovery | Owner-controlled detach/reconnect while holding, then release; repeat during movement | Zero-motion all-up barrier after reconnect, no stale click or movement replay, fresh usable input afterwards. Stop on stuck buttons or uncontrolled movement. |
| Actual wireless | Privately paired images on both ends; repeat individual/both/release and slow/rapid tests; owner-controlled short interruption and sender restart | Receiver identity, auth/session/sequence and timeout counters, host button release, recovery delay and lost motion. Host interop does not substitute for RF operation. |

Do not induce impacts or wet contacts merely to satisfy a fixture. If such a
disturbance occurs during ordinary handling, preserve the observation and stop
if control becomes unreliable. Broad simultaneous contact, startup while held,
temperature/humidity variation and grip-dependent coupling remain separate
touch uncertainties.

## Capture only the uncertain segment

Ordinary USB is the primary control-quality comparison. Text diagnostic USB
supports low-rate inspection; raw diagnostic USB is a separate instrument with
overhead that must be measured rather than assumed harmless. Prefer one short
raw capture covering startup, slow motion, both buttons, recenter and an idle
tail. Compare its behavior with ordinary USB before using it to explain small
latency differences.

The owner saves CDC bytes using their chosen host capture tool; this repository
does not open a device automatically. Decode the saved file offline:

```sh
python3 tools/decode_capture.py saved-capture.bin --output capture.csv \
  --metadata capture.json --observations observed-reports.csv
```

Keep the metadata, frame gaps, CRC failures and dropped counts. A trace with
losses cannot establish event timing through a missing interval. Record the
firmware manifest alongside the capture: a frame does not contain every tuning
value. Exact state reconstruction requires capture from the first initialized
iteration, continuous sequence and matching source/configuration. A mid-session
capture lacks the preceding bias, baseline and debounce history; it is useful
for exploratory candidate replay, not identity with the running device.

Replay the decoded CSV and inspect the reconstruction:

```sh
build/replay/tm_replay --input capture.csv --output reconstructed.csv \
  --profile precision --touch reference
python3 tools/precision_replay.py inspect --input capture.csv \
  --result reconstructed.csv --figure reconstructed.png
```

Replayed acceptance uses a simulated sink. The observation CSV separately
records generated logical motion and synchronous publication disposition.
Neither establishes host delivery. Physical latency requires synchronized
device/host or external measurements; do not subtract unsynchronized clocks.

## Report and stop rule

Report every attempted case, including failed startup windows, missed targets,
false/missed touches, disconnects, unavailable radio, capture losses and any
need to recover. Keep ordinary/reference and experimental results separate.
An efficient first admission decision needs a reproducible baseline and one
promising candidate; it does not require cycling every profile on hardware.

No default changes until the owner confirms that small-target control improves
without unacceptable latency, grip fatigue, drift, unintended clicks or recovery
regressions. Physical acceptance stays incomplete until actual USB and privately
paired wireless behavior have both been recorded. A failed control or release
case returns the candidate to HOLD and ends that physical run.
