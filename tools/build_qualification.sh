#!/usr/bin/env bash
# Build only. This script never opens a device or invokes a flash/monitor target.
set -euo pipefail

role=${1:-usb}
profile=${2:-reference}
touch_profile=${3:-reference}
build_dir=${4:-build/firmware-${role}-${profile}-${touch_profile}}

case "$profile" in reference|precision|rapid|steady|adaptive) ;; *) exit 2 ;; esac
case "$touch_profile" in reference|adaptive) ;; *) exit 2 ;; esac
case "$role" in usb|diagnostic|raw|espnow-fixture) ;; *) exit 2 ;; esac
case "$build_dir" in build/*) ;; *) echo 'Build directory must be under build/' >&2; exit 2 ;; esac
if [[ -f "$build_dir/sdkconfig" ]]; then
    echo 'Use a fresh build directory to avoid stale configuration choices.' >&2
    exit 2
fi
command -v idf.py >/dev/null
mkdir -p "$build_dir"
defaults="sdkconfig.defaults;config/profiles/${profile}.defaults"
if [[ "$touch_profile" == adaptive ]]; then
    defaults="${defaults};config/touch-adaptive.defaults"
fi
if [[ "$role" == diagnostic || "$role" == raw ]]; then
    defaults="${defaults};sdkconfig.usb-diagnostics.defaults"
fi
if [[ "$role" == raw ]]; then
    defaults="${defaults};config/raw-stream.defaults"
fi
if [[ "$role" == espnow-fixture ]]; then
    # Refuse to overwrite a real local pairing. This PUBLIC interoperability
    # fixture is compile/test evidence and is never a deployment credential.
    if [[ -e main/tiltmouse_sender_config.local.h ]]; then
        echo 'Local pairing exists; refuse to replace it with the public fixture.' >&2
        exit 2
    fi
    cat > main/tiltmouse_sender_config.local.h <<'EOF'
#ifndef TILTMOUSE_LOCAL_TEST_CONFIGURATION_H
#define TILTMOUSE_LOCAL_TEST_CONFIGURATION_H
#define TM_ESPNOW_LOCAL_CONFIG { .sender_mac = {2, 3, 4, 5, 6, 7}, .receiver_mac = {10, 11, 12, 13, 14, 15}, .peer_key = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, .channel = 6, .config_id = UINT64_C(0x123456789abcdef0), .generation = 1u }
#endif
EOF
    trap 'rm -f main/tiltmouse_sender_config.local.h' EXIT
    sed '/^CONFIG_TILTMOUSE_OUTPUT_USB=/d' sdkconfig.defaults > "$build_dir/wireless.defaults"
    printf 'CONFIG_TILTMOUSE_OUTPUT_ESPNOW=y\n' >> "$build_dir/wireless.defaults"
    defaults="${build_dir}/wireless.defaults;config/profiles/${profile}.defaults"
    if [[ "$touch_profile" == adaptive ]]; then
        defaults="${defaults};config/touch-adaptive.defaults"
    fi
fi
printf '%s\n' "$defaults" > "$build_dir/defaults-list.txt"
snapshot_args=()
manifest_role=usb
case "$role" in
    diagnostic) manifest_role=usb-diagnostic ;;
    raw) manifest_role=usb-raw ;;
    espnow-fixture)
        manifest_role=espnow-public-fixture
        snapshot_args+=(--public-wireless-fixture)
        ;;
esac
python tools/firmware_manifest.py snapshot --source . \
    --output "$build_dir/source-snapshot.json" --require-clean "${snapshot_args[@]}"
idf.py -B "$build_dir" -D IDF_TARGET=esp32s3 \
    -D "SDKCONFIG=${build_dir}/sdkconfig" -D "SDKCONFIG_DEFAULTS=${defaults}" build
python tools/check_firmware_isolation.py --source . --build "$build_dir" \
    --source-snapshot "$build_dir/source-snapshot.json" --role "$manifest_role" \
    --output "$build_dir/manifest.json"
