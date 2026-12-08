# TM-009 linked firmware isolation and artifact provenance

Disposition: **Experimental / Draft / HOLD**. These tools inspect build products.
They never flash, enumerate USB devices, initialize a radio or operate hardware.
The preceding owner-directed hardware stop remains in force.

## Four explicit build roles

The checker requires an unstripped 32-bit little-endian Xtensa ELF, an ESP32-S3
build configuration and the pinned non-LTO build. It examines defined linked
functions, accepting GCC's ordinary function-clone suffixes. Component archives
alone are insufficient evidence: the USB application declares an ESP-NOW
component dependency, while linker garbage collection removes its unused code.

| Role | Required linked evidence | Excluded linked evidence |
| --- | --- | --- |
| `usb` | USB initialization; exact production HID descriptor | Wi-Fi/ESP-NOW initializers, BLE initializers, CDC, sensor indicator, raw capture |
| `usb-diagnostic` | USB, CDC, diagnostic console, sensor indicator; unchanged HID report | Wi-Fi/ESP-NOW, BLE, raw capture |
| `usb-raw` | USB, CDC, sensor indicator, `tm_raw_capture_tick`; unchanged HID report | Wi-Fi/ESP-NOW, BLE, diagnostic console |
| `espnow-public-fixture` | ESP-NOW sender, Wi-Fi/ESP-NOW initialization, authenticated sender encoder | Direct USB initialization, BLE, CDC, sensor indicator, raw capture |

The raw build's CDC stream has a dedicated writer. Requiring absence of
`tinyusb_console_init` prevents the ordinary diagnostic console from sharing that
transport. The raw capture symbol is external and called across translation
units; the checker does not depend on a static wrapper that may be inlined.

Symbol absence is a static linked-code gate, not a measurement of runtime
initialization. LTO is rejected because it can erase these boundaries. The
checker also validates the corresponding Kconfig selection and compares the
generated configuration JSON/header with the recorded sdkconfig. BLE remains
disabled in all four roles.

For each USB role the checker reuses the existing descriptor reader and
configuration validator from `tools/check_usb_descriptors.py`, then compares the
linked report bytes with the 50-byte production golden descriptor. The report
still carries exactly two button bits, six padding bits and two signed relative
axes: 24 bits in total. Keep the existing two-ELF descriptor comparison gate in
CI as well. None of these checks establishes physical USB enumeration.

## Snapshot before building, qualify afterwards

Take a source snapshot immediately before each build. Keep outputs under the
gitignored `build/` directory so generated evidence cannot change source status.

```sh
python tools/firmware_manifest.py snapshot \
  --source . --output build/qual/usb-source.json --require-clean

idf.py -B build/firmware-usb \
  -D IDF_TARGET=esp32s3 -D SDKCONFIG=build/usb.sdkconfig build

python tools/check_firmware_isolation.py \
  --source . --build build/firmware-usb \
  --source-snapshot build/qual/usb-source.json \
  --role usb --output build/qual/usb-manifest.json
```

Repeat with `usb-diagnostic` and `usb-raw`, selecting their explicit defaults and
separate sdkconfig/build paths. Diagnostic roles require the sensor indicator.
The checker obtains the actual sdkconfig and artifact paths from the build's
`project_description.json`; it does not assume that all roles use root sdkconfig.

For the public wireless CI job, create the existing published test fixture
header before taking the snapshot, and add `--public-wireless-fixture`:

```sh
python tools/firmware_manifest.py snapshot \
  --source . --output build/qual/radio-source.json --require-clean \
  --public-wireless-fixture

# Build the explicitly selected ESP-NOW configuration here.

python tools/check_firmware_isolation.py \
  --source . --build build/firmware-radio \
  --source-snapshot build/qual/radio-source.json \
  --role espnow-public-fixture --output build/qual/radio-manifest.json
```

This flag accepts the existing CI header's tokens and preprocessor boundaries,
allowing ordinary whitespace and comments. A different key, MAC, channel,
configuration identity, generation or extra directive is rejected without
printing its contents. The ignored header's hash is included in the input set.
The resulting artifact is labelled **public fixture / compile only**, never an
owner deployment or evidence of authenticated radio operation.

`--require-clean` is appropriate for CI. Omitting it permits a precisely hashed
dirty development build, which remains explicitly labelled dirty. The snapshot
records HEAD commit and tree, actual input hashes and executable modes, Git's
reported status, and whether tracked file contents match the committed Git blob
identities. An `assume-unchanged` index flag cannot conceal changed source.

The final check rejects source changes between snapshot and qualification.
It cannot independently establish the operator's ordering of commands, so CI
must preserve the snapshot/build/check sequence. Generated sdkconfig is recorded
after building and checked against the build's generated configuration files.

## Recorded build identities

Each manifest records the following evidence:

- Source commit/tree, dirty status, tracked-content comparison, per-input
  SHA-256 hashes, the public-fixture hash when applicable, and snapshot hash.
- Actual sdkconfig, generated sdkconfig header and JSON, dependency lock and
  component manifest hashes. The lock must retain ESP-IDF 6.1.0,
  esp_tinyusb 2.3.0 and tinyusb 0.21.0~1.
- Application BIN and ELF, bootloader BIN, partition-table BIN, and the
  bootloader ELF when declared by the build; exact flash offset mappings.
- Project description, compilation database, CMake cache and compiler identity
  file hashes; SDK revision, compiler identity/version and compiler executable
  hash when that executable is available on the qualification host.
- Required and forbidden linked functions, USB descriptor hashes, and the
  application's embedded build description.

The application BIN must embed the SHA-256 of the supplied ELF. The layout and
0xb0 hash location follow the pinned [ESP-IDF v6.1 application descriptor](https://github.com/espressif/esp-idf/blob/v6.1/components/esp_app_format/include/esp_app_desc.h)
and [elf2image arguments](https://github.com/espressif/esp-idf/blob/v6.1/components/esptool_py/project_include.cmake).
Build metadata fields follow the pinned [project-description template](https://github.com/espressif/esp-idf/blob/v6.1/tools/cmake/project_description.json.in).
A mismatched BIN/ELF, wrong image target, stale generated configuration, changed
dependency pin, missing artifact, LTO build or role mismatch fails qualification.

The checker writes a JSON failure record and exits nonzero when evidence is
missing or incompatible. Do not publish a failed manifest as a passing build.
Upload the actual artifacts, configurations, lock, snapshot and relevant build
metadata alongside the manifest; a list of hashes cannot replace those files.

## Regression coverage and limits

Include `tests/host/firmware_evidence.cmake` in the host suite, or run:

```sh
python3 tests/host/test_firmware_evidence.py
```

These dependency-free tests use explicitly synthetic configuration, metadata and
image fixtures. They cover role separation, injected unwanted initializers,
missing raw capture, console/raw conflicts, LTO, conflicting configuration,
changed source, concealed tracked changes, public-fixture changes, stale generated
configuration, image truncation, target mismatch and BIN/ELF hash mismatch.
Actual linked-ELF qualification runs separately on each firmware build in the
pinned SDK Python environment, which supplies pyelftools.

The tools do not measure physical input quality, radio conditions, callback
timing, host application delivery or device latency. The 100-ms ESP-NOW callback
deadline remains provisional. Dependency source integrity remains part of the
pinned component-manager/build gate; hashing a lock file alone does not prove
that every external source checkout is untampered. All candidates remain on HOLD
until the owner resumes and completes the stated physical acceptance procedure.
