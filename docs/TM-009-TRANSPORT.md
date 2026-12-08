# TM-009 transport reliability and exact receiver compatibility

Disposition: **Experimental / Draft / HOLD**. This work is source/host evidence.
No hardware was flashed, no radio was operated, and the owner's physical stop
remains in force.

## Preserved authority

Sender baseline is PR #25 at `884be6619df988d69bfe1e1e4a8e520edcf9e6c7`.
Receiver firmware authority remains
`techrote/faikeow-now-reciever@a49d95e61dc910c7db139db0280f80a31d10bfc8`.
Receiver PR #24 at `24d490f3e7692c17a3fd5d0ed1e631e3c6ace1d9` changes physical
evidence only. FNR-008 / issue #9 is open and has no accepted real TiltMouse RF
result. This mission requires no companion firmware or protocol change.

The 24-bit USB report, its 8-ms interrupt endpoint, FNR platform v1, relative
mouse ID/schema 1, full-state button bits, 44-byte FNA1 authentication wrapper,
per-device encrypted peer, session/sequence policy and receiver timeout remain
unchanged. GPIO grouping and motion estimation remain above the transport seam.
Neither ordinary USB nor a host test initializes Wi-Fi, BLE or diagnostic CDC.

## Corrected recovery defects

### An all-up fence now really has zero motion

The preceding publisher suppressed motion only when a requested press
intersected release debt. A fresh movement with no buttons could therefore
be the first packet after activation or lifecycle reset, despite the documented
zero-motion recovery fence. The new `transport_recovery` regression fails on
PR #25 at its first assertion with `dx=47, dy=-23, buttons=0`.

An explicit neutral obligation now survives activation, invalid input,
release-all and quiesce. It clears only after a matching successful completion
of an all-up zero-motion packet at the current release revision. A failed fence
remains owed; a later candidate cannot replace it. Ordinary release-with-motion
and release-before-repress semantics remain intact. A fresh candidate discarded
at the fence is terminal and is never emitted later.

### A missing ESP-NOW callback no longer wedges the single pending slot

The prior recovery policy needed three explicit failures, but an accepted send
with no callback kept `in_flight` set forever. No further send could produce
those failures. The `espnow_production_adapter` test compiles the real target
adapter against fake driver APIs and reproduces that permanent BUSY condition
on PR #25.

An accepted send now has a **100-ms provisional callback deadline**. If no
completion is available when foreground service checks that deadline, it closes
callback admission, unregisters and tears down the old driver, consumes the
local pending ticket as unknown/failed, and enters the existing 50-ms recovery
backoff. Delivery remains unknown: the relative movement is never refunded.
With service exactly at those deadlines and successful fake driver calls,
reinitialization begins 150 ms after submission. This is a software schedule,
not a measured device or radio recovery time.

Teardown proceeds through explicit unregister/deinit/stop/deinit steps. A failed
step is retained and retried at the bounded recovery cadence; a new radio
generation is not started while that step is unresolved. The FNR sender object
survives radio recovery, preserving the session and next sequence. The recovered
publisher establishes the neutral fence before any new relative movement.
Quiesce intent also survives timeout and recovery.

Partial initialization follows the same rule. If a later initialization step
fails after Wi-Fi starts, a cleanup error remains quarantined across both
recovery and initial-startup retries. The regression first reproduces the old
behavior: failed peer setup plus failed Wi-Fi stop allowed a later initialization
to start another driver without completing that stop. The candidate now retains
the exact failed teardown step and admits no new generation until it succeeds.

The callback handoff validates the selected station interface and receiver MAC,
admits one completion per submitted frame, and ignores unsolicited or duplicate
outcomes. A duplicate success cannot overwrite a failure or cancel a pending
recovery. The public status exposes `callback_timeouts`, `unexpected_callbacks`
and `awaiting_callback` without key material. This relies on the pinned SDK's
lifecycle contract: [ESP-IDF v6.1's Wi-Fi header](https://github.com/espressif/esp-idf/blob/v6.1/components/esp_wifi/include/esp_wifi.h)
defines Wi-Fi deinitialization as stopping the Wi-Fi task, and its
[ESP-NOW documentation](https://github.com/espressif/esp-idf/blob/v6.1/docs/en/api-reference/network/esp_now.rst)
places send callbacks on that task. The recovery policy therefore uses successful
full deinitialization as its callback-quiescence boundary. This is an inference
from the SDK lifecycle documentation and an assumption to qualify on the device;
it is not a per-send callback identity guarantee. Stopping only ESP-NOW or
clearing an atomic completion flag is insufficient.

The API provides no per-send application cookie. The retained adversarial witness
`espnow_adapter --violate-driver-quiescence` injects an old same-MAC callback after
successful full teardown, reinitialization and a new send. It demonstrates that
such a violation of the recovery assumption is indistinguishable from the new callback.
This is an explicit negative limit, not a passing claim of generation-tagged
callbacks. If a future SDK cannot guarantee task quiescence, this recovery route
must fail closed or obtain a driver-level cookie/quiescence mechanism. Physical
driver timing remains part of owner qualification.

The 100-ms deadline deliberately bounds a previously unbounded software state;
its suitability under actual RF contention still requires owner measurement.

### Invalid touch cannot escape through retained-state service

The final integration review reproduced a separate fault on integrated source
`f97d118e84f0f6e0c35bd3b1246edc9d13b0e9c7`: a touch press retained behind an
in-flight report was submitted by foreground service after touch failure and
before the next scheduled safety-release dispatch. The production application
and publisher reproduction observed `touch_valid=0, buttons=1, dx=0`. An
all-up report after that press does not undo the unintended click.

[The application pipeline](../components/app_pipeline/app_pipeline.c) now keeps
a touch-release obligation across explicit read errors, conditioner rejection,
acquisition gaps and recovery before the next report slot. Its clock-aware
service entry checks the post-acquisition clock before permitting retained-state
repair. While an obligation remains, service waits for the normal due-slot
dispatch to replace the retained press with `RELEASE_ALL`; the publisher then
owns the release through BUSY, NOT_READY or submission failure. No extra report
slot is created. A quiescing old route can still drain its existing all-up fence,
and a safety release does not satisfy the new route's fresh-all-up rearm gate.

[The regression](../tests/host/test_app_transport_fault_fence.c) compiles the
actual application, touch conditioner and publisher. It covers completion before
and after the fault release, rapid recalibration, missing acquisitions, the exact
inclusive 100-ms freshness boundary, backwards time, raw-invalid acquisition,
adaptive common-mode overflow with preserved baselines, sink refusal and handoff.
Its accepted `(21,-7)` movement remains exactly `(21,-7)` after every repair;
neither callback completion nor the release resubmits that delta. An IMU-only
fault preserves independently valid held buttons, avoiding a forced release and
repress. An already accepted packet cannot be cancelled; the guarantee concerns
new submissions after invalidation. This is deterministic software evidence.

[Main](../main/app_main.c) and [replay](../tools/replay/replay.c) use the same
clock-aware guard. The frozen PR #25 replay keeps its original API under
`TM_REFERENCE_ONLY`. Normal 8-ms publication and initial release-first behavior
remain intact. The owner must keep servicing scheduled dispatch; the guard
deliberately does not invent an out-of-band report or replay missed slots.

## Executable qualification

The parent host CMake file includes `tests/host/transport_precision.cmake`.
It adds the pure recovery and application fault-fence regressions and the real ESP-NOW adapter harness to
the existing suite. The adapter harness covers missing callbacks, exact deadline
and backoff boundaries, 100 rapid reports during interruption, late/duplicate
callbacks, wrong-interface/peer callbacks, API failures, failed reinitialization,
failed teardown, partial-initialization cleanup failures, session/sequence
preservation and quiesce recovery. A separate `espnow_startup_cleanup` process
checks the initial-startup retry boundary. Existing
USB lifecycle, HID golden bytes and authentication vectors remain required.

The independent cross-repository instrument uses the actual receiver source,
without copying it into TiltMouse:

```sh
git clone https://github.com/techrote/faikeow-now-reciever.git ../receiver
git -C ../receiver checkout a49d95e61dc910c7db139db0280f80a31d10bfc8
python3 tools/run_receiver_interop.py --receiver ../receiver --output build/interop
```

It rejects a different or dirty receiver shared-source revision, compiles the
actual sender codec and USB conversion with actual receiver authentication,
envelope/core/profile/HID source, and records their SHA-256 identities. It checks
all **260,100** combinations of legal X/Y and two-button states and rejects all
**352** single-bit corruptions of a complete authenticated packet. The public
test pairing is the existing FNR interoperability vector, never a deployment key.

Nine deterministic schedules generate 1,000 reports at an 8-ms synthetic
cadence, each with `dx=1`. These are separately labelled synthetic schedules;
they are not archived hardware traces or radio measurements.

| Schedule | Applied X counts | Dropped X counts | Observation |
| --- | ---: | ---: | --- |
| Healthy | 1,000 | 0 | All displacement preserved |
| Every fifth packet lost | 800 | 200 | Lost motion never replayed |
| Duplicate and out-of-order injections | 1,000 | 0 | 142 duplicates and 90 stale packets rejected |
| 800-ms packet-loss burst | 900 | 100 | Timeout neutralization, no recovery burst |
| 1,200-ms receiver USB backpressure | 850 | 150 | Newest pending state replaces old motion |
| 1,200-ms receiver USB detach | 850 | 150 | Detached motion discarded; neutral on mount |
| Sender session restart | 999 | 1 | Transition packet establishes a neutral fence |
| Sequence wrapping through zero | 1,000 | 0 | Wrap-safe ordering preserves current motion |
| Combined loss, reorder, duplicate, restart | 694 | 306 | Includes 25 deferred new-session packets |

The receiver's independent existing native suite passed **15/15** on the pinned
firmware source during this audit. The cross-repository instrument is additional
software evidence, not a substitute for FNR-008 ownership or physical acceptance.

## Retained negative findings and transport limits

Relative movement cannot be both delivered at most once and recovered after an
ambiguous send failure without an acknowledgement contract that this protocol
does not have. Replaying those deltas would move the cursor twice when the first
attempt actually arrived. The candidate therefore preserves fractional motion
upstream and exact accepted bytes, but explicitly drops unaccepted, expired,
interrupted or replaced integer motion.

The tested receiver intentionally favors newest motion under backpressure.
Adding a sender movement queue would not eliminate that downstream loss and
would introduce stale movement after interruption. No coalescing/retry queue is
enabled by this mission. The loss counts in the table are retained, not hidden
as successful displacement preservation.

If a sender restarts and its sequence-zero packet is lost, the receiver rejects
later new-session packets while the old session remains fresh. In the combined
fixture, 25 such packets are deferred until the existing 250-ms freshness policy
permits the new session. Changing that behavior belongs to the receiver's replay
protection contract; it is not weakened here.

Finally, repeated full-state buttons repair the final state but cannot recreate
a short press/release pair that was entirely lost, or distinguish an entirely
lost release between two presses. The existing contract and timeout remain
explicit limits. No stronger click-delivery guarantee is claimed.

## Minimal physical follow-up when the owner resumes hardware work

Record exact sender and paired receiver binary/configuration identities. Check
ordinary USB disconnect/reconnect and suspend/resume during movement and a held
button; recovery should start all-up with no old delta burst. For authenticated
wireless, separately interrupt sender power, receiver power and radio reception
during movement/hold. Record callback timeouts, sequence gaps, receiver freshness
neutralization and first fresh output after recovery. Include one restart where
the first session packet is lost if an operator-controlled RF fixture can do so.
Compare the 100-ms callback deadline against measured valid callback delays.
Do not infer RF delivery from a MAC callback or host application delivery from a
USB submission. These steps are a future owner procedure, not authorization to
perform hardware operations now.
