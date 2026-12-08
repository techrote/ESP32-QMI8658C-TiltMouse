#!/usr/bin/env python3
"""Deterministic qualification-policy and evidence-binding regressions.

Synthetic metadata/images are labelled here. Real linked ELF qualification is
performed separately on every pinned-toolchain firmware build.
"""

from __future__ import annotations

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import check_firmware_isolation as isolation
import firmware_manifest as manifest


def settings(role: str) -> dict:
    radio = role == "espnow-public-fixture"
    diagnostic = role in ("usb-diagnostic", "usb-raw")
    return {
        "CONFIG_IDF_TARGET": "esp32s3",
        "CONFIG_TILTMOUSE_OUTPUT_USB": not radio,
        "CONFIG_TILTMOUSE_OUTPUT_ESPNOW": radio,
        "CONFIG_TILTMOUSE_USB_DIAGNOSTICS": diagnostic,
        "CONFIG_TILTMOUSE_SENSOR_INDICATOR": diagnostic,
        "CONFIG_TILTMOUSE_RAW_STREAM": role == "usb-raw",
        "CONFIG_TINYUSB_HID_COUNT": 1,
        "CONFIG_TINYUSB_CDC_COUNT": int(diagnostic),
    }


def functions(role: str) -> list[str]:
    if role == "espnow-public-fixture":
        return ["app_main", "tm_espnow_mouse_init", "esp_wifi_init", "esp_now_init", "tm_fnr_sender_encode"]
    result = ["app_main", "tiltmouse_usb_hid_mouse_init", "tinyusb_driver_install"]
    if role in ("usb-diagnostic", "usb-raw"):
        result += ["tinyusb_cdcacm_init", "tm_sensor_indicator_init"]
        result += ["tm_raw_capture_tick"] if role == "usb-raw" else ["tinyusb_console_init"]
    return result


def make_image(elf_hash: str) -> bytes:
    data = bytearray(288)
    data[0], data[1] = 0xE9, 1
    struct.pack_into("<H", data, 12, 9)
    struct.pack_into("<I", data, 28, 256)
    struct.pack_into("<I", data, 32, 0xABCD5432)
    for offset, value in ((16, "test-version"), (48, "tiltmouse-test"), (112, "v6.1")):
        encoded = value.encode()
        data[32 + offset:32 + offset + len(encoded)] = encoded
    data[176:208] = bytes.fromhex(elf_hash)
    return bytes(data)


class RolePolicyTests(unittest.TestCase):
    def test_four_roles_have_distinct_positive_contracts(self):
        for role in isolation.ROLES:
            with self.subTest(role=role):
                errors, evidence = isolation.role_policy(role, settings(role), functions(role))
                self.assertEqual(errors, [])
                self.assertTrue(all(evidence["required"].values()))

    def test_usb_rejects_each_accidental_initializer(self):
        unwanted = ["esp_wifi_init", "esp_wifi_start.constprop.1", "esp_now_init",
                    "tm_espnow_mouse_init", "esp_bt_controller_init", "nimble_port_init",
                    "tinyusb_cdcacm_init", "tud_cdc_write", "cdcd_init",
                    "tinyusb_console_init", "tm_sensor_indicator_init", "tm_raw_capture_tick"]
        for name in unwanted:
            with self.subTest(name=name):
                errors, _ = isolation.role_policy("usb", settings("usb"), functions("usb") + [name])
                self.assertTrue(errors)

    def test_raw_requires_capture_and_excludes_console(self):
        base = functions("usb-raw")
        missing = [name for name in base if name != "tm_raw_capture_tick"]
        self.assertTrue(isolation.role_policy("usb-raw", settings("usb-raw"), missing)[0])
        self.assertTrue(isolation.role_policy("usb-raw", settings("usb-raw"),
                                              base + ["tinyusb_console_init"])[0])

    def test_regular_diagnostics_reject_raw_capture(self):
        self.assertTrue(isolation.role_policy("usb-diagnostic", settings("usb-diagnostic"),
                       functions("usb-diagnostic") + ["tm_raw_capture_tick"])[0])

    def test_wireless_rejects_usb_and_bluetooth_initialization(self):
        for name in ("tiltmouse_usb_hid_mouse_init", "tinyusb_driver_install", "esp_bluedroid_init"):
            self.assertTrue(isolation.role_policy("espnow-public-fixture", settings("espnow-public-fixture"),
                           functions("espnow-public-fixture") + [name])[0])

    def test_wrong_role_config_and_lto_are_rejected(self):
        config = settings("usb")
        for name in ("CONFIG_TILTMOUSE_RAW_STREAM", "CONFIG_BT_ENABLED", "CONFIG_COMPILER_LTO"):
            altered = dict(config, **{name: True})
            self.assertTrue(isolation.role_policy("usb", altered, functions("usb"))[0])


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="tm009-evidence-")
        self.root = Path(self.temporary.name)
        (self.root / "main").mkdir()
        (self.root / ".gitignore").write_text("/build/\nmain/tiltmouse_sender_config.local.h\n")
        (self.root / "source.c").write_text("int example(void) { return 1; }\n")
        (self.root / "main/idf_component.yml").write_text('dependencies:\n  idf: "6.1.0"\n')
        (self.root / "dependencies.lock").write_text(
            "dependencies:\n  espressif/esp_tinyusb:\n    version: 2.3.0\n"
            "  espressif/tinyusb:\n    version: 0.21.0~1\n  idf:\n    version: 6.1.0\nversion: 3.0.0\n")
        for command in (["init", "-q"], ["config", "user.name", "Qualification test"],
                        ["config", "user.email", "test@example.invalid"], ["add", "."],
                        ["commit", "-qm", "synthetic qualification fixture"]):
            subprocess.run(["git", "-C", str(self.root), *command], check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.build = self.root / "build/test"
        self.build.mkdir(parents=True)
        self.snapshot = self.root / "build/source.json"

    def tearDown(self):
        self.temporary.cleanup()

    def snapshot_source(self, wireless=False):
        if wireless:
            (self.root / manifest.PUBLIC_FIXTURE_PATH).write_text(manifest.PUBLIC_FIXTURE)
        source = manifest.capture_source(self.root, wireless)
        manifest.write_json(self.snapshot, {"schema": 1, "kind": "tiltmouse-source-snapshot", "source": source})
        return source

    def test_unchanged_source_is_bound_to_commit_and_tree(self):
        before = self.snapshot_source()
        self.assertFalse(before["dirty"])
        self.assertEqual(manifest.verify_source_snapshot(self.root, self.snapshot), before)
        self.assertEqual(len(before["commit"]), 40)
        self.assertEqual(len(before["tree"]), 40)

    def test_source_mutation_after_snapshot_is_rejected(self):
        self.snapshot_source()
        (self.root / "source.c").write_text("int example(void) { return 2; }\n")
        with self.assertRaisesRegex(ValueError, "Source changed"):
            manifest.verify_source_snapshot(self.root, self.snapshot)

    def test_new_untracked_source_is_rejected(self):
        self.snapshot_source()
        (self.root / "unexpected.c").write_text("int accidental;\n")
        with self.assertRaisesRegex(ValueError, "Source changed"):
            manifest.verify_source_snapshot(self.root, self.snapshot)

    def test_ignored_build_artifacts_do_not_change_source(self):
        self.snapshot_source()
        (self.build / "app.bin").write_bytes(b"synthetic build output")
        manifest.verify_source_snapshot(self.root, self.snapshot)

    def test_ignore_policy_distinguishes_git_access_failure(self):
        self.assertTrue(manifest.output_is_ignored(self.root, "build/source.json"))
        self.assertFalse(manifest.output_is_ignored(self.root, "source.json"))
        failure = subprocess.CompletedProcess([], 128, stdout=b"",
                                              stderr=b"fatal: detected dubious ownership")
        with mock.patch.object(manifest.subprocess, "run", return_value=failure):
            with self.assertRaisesRegex(ValueError, "Git could not check.*dubious ownership"):
                manifest.output_is_ignored(self.root, "build/source.json")

    def test_public_fixture_is_bound_without_recording_key_contents(self):
        source = self.snapshot_source(True)
        record = source["inputs"][manifest.PUBLIC_FIXTURE_PATH]
        self.assertEqual(set(record), {"kind", "sha256", "executable"})
        path = self.root / manifest.PUBLIC_FIXTURE_PATH
        path.write_text(manifest.PUBLIC_FIXTURE.replace(".channel = 6", ".channel = 7"))
        with self.assertRaisesRegex(ValueError, "Refusing public-fixture"):
            manifest.verify_source_snapshot(self.root, self.snapshot)

    def test_fixture_directive_injection_is_rejected(self):
        self.snapshot_source(True)
        path = self.root / manifest.PUBLIC_FIXTURE_PATH
        path.write_text(manifest.PUBLIC_FIXTURE + "#define EXTRA_CONFIGURATION 1\n")
        with self.assertRaises(ValueError):
            manifest.verify_public_fixture(self.root)

    def test_assume_unchanged_cannot_hide_a_different_committed_input(self):
        subprocess.run(["git", "-C", str(self.root), "update-index", "--assume-unchanged", "source.c"],
                       check=True)
        (self.root / "source.c").write_text("int example(void) { return 9; }\n")
        source = manifest.capture_source(self.root)
        self.assertFalse(source["git_reported_dirty"])
        self.assertTrue(source["dirty"])
        self.assertFalse(source["tracked_matches_commit"])
        self.assertEqual(source["nonmatching_tracked_inputs"], ["source.c"])

    def test_lock_parser_does_not_read_nested_or_schema_versions(self):
        lock = self.build / "lock"
        lock.write_text("dependencies:\n  idf:\n    dependencies:\n    - name: ignored\n"
                        "      version: '>=4.0'\n    version: '6.1.0'\nversion: 3.0.0\n")
        self.assertEqual(isolation.read_lock_versions(lock), {"idf": "6.1.0"})

    def test_duplicate_sdkconfig_is_rejected(self):
        config = self.build / "sdkconfig"
        config.write_text("CONFIG_TILTMOUSE_RAW_STREAM=y\n# CONFIG_TILTMOUSE_RAW_STREAM is not set\n")
        with self.assertRaisesRegex(ValueError, "Conflicting"):
            isolation.read_sdkconfig(config)

    def test_bin_requires_the_exact_elf_hash_and_chip(self):
        image = self.build / "app.bin"
        digest = manifest.sha256_bytes(b"synthetic ELF")
        image.write_bytes(make_image(digest))
        self.assertEqual(isolation.verify_image_binding(image, digest)["idf_version"], "v6.1")
        with self.assertRaisesRegex(ValueError, "different ELF"):
            isolation.verify_image_binding(image, "00" * 32)
        data = bytearray(image.read_bytes())
        struct.pack_into("<H", data, 12, 0)
        image.write_bytes(data)
        with self.assertRaisesRegex(ValueError, "ESP32-S3"):
            isolation.verify_image_binding(image, digest)

    def test_truncated_image_and_descriptor_are_rejected(self):
        image = self.build / "app.bin"
        for data in (b"", b"\xe9" * 100, make_image("00" * 32)[:287]):
            image.write_bytes(data)
            with self.assertRaises(ValueError):
                isolation.verify_image_binding(image, "00" * 32)

    def prepare_wireless_build(self):
        role = "espnow-public-fixture"
        self.snapshot_source(True)
        config = settings(role)
        config_path = self.root / "build/radio.sdkconfig"
        sdk_lines, header_lines = [], []
        for name, value in config.items():
            if value is False:
                sdk_lines.append(f"# {name} is not set")
            else:
                encoded = "y" if value is True else json.dumps(value)
                sdk_lines.append(f"{name}={encoded}")
                header_lines.append(f"#define {name} {1 if value is True else json.dumps(value)}")
        config_path.write_text("\n".join(sdk_lines) + "\n")
        (self.build / "config").mkdir()
        manifest.write_json(self.build / "config/sdkconfig.json", {key[7:]: value for key, value in config.items()})
        (self.build / "config/sdkconfig.h").write_text("\n".join(header_lines) + "\n")
        (self.build / "app.elf").write_bytes(b"SYNTHETIC ELF; linked parser is mocked in this test")
        (self.build / "app.bin").write_bytes(make_image(manifest.sha256_file(self.build / "app.elf")))
        (self.build / "bootloader").mkdir()
        (self.build / "bootloader/bootloader.bin").write_bytes(b"synthetic bootloader")
        (self.build / "partition_table").mkdir()
        (self.build / "partition_table/partition-table.bin").write_bytes(b"synthetic partitions")
        compiler_dir = self.build / "CMakeFiles/3.30.0"
        compiler_dir.mkdir(parents=True)
        (compiler_dir / "CMakeCCompiler.cmake").write_text(
            'set(CMAKE_C_COMPILER "/synthetic/xtensa-esp-elf-gcc")\n'
            'set(CMAKE_C_COMPILER_ID "GNU")\nset(CMAKE_C_COMPILER_VERSION "14.2.0")\n')
        (self.build / "CMakeCache.txt").write_text("CMAKE_C_FLAGS:STRING=-Os\n")
        manifest.write_json(self.build / "compile_commands.json", [])
        description = {"project_path": str(self.root), "build_dir": str(self.build),
                       "target": "esp32s3", "git_revision": "v6.1", "config_file": str(config_path),
                       "c_compiler": "/synthetic/xtensa-esp-elf-gcc", "app_elf": "app.elf",
                       "app_bin": "app.bin", "project_name": "tiltmouse-test",
                       "project_version": "test-version", "idf_path": "/synthetic/idf"}
        manifest.write_json(self.build / "project_description.json", description)
        flash = {"extra_esptool_args": {"chip": "esp32s3"}, "flash_files": {}}
        for key, offset, path in (("app", "0x10000", "app.bin"),
                                  ("bootloader", "0x0", "bootloader/bootloader.bin"),
                                  ("partition-table", "0x8000", "partition_table/partition-table.bin")):
            flash[key] = {"offset": offset, "file": path}
            flash["flash_files"][offset] = path
        manifest.write_json(self.build / "flasher_args.json", flash)
        return {"machine": "EM_XTENSA", "elf_class": 32, "little_endian": True,
                "functions": functions(role)}

    def test_manifest_binds_artifacts_and_public_compile_only_role(self):
        linked = self.prepare_wireless_build()
        with mock.patch.object(isolation, "linked_functions", return_value=linked):
            report = isolation.qualify(self.root, self.build, self.snapshot, "espnow-public-fixture")
        self.assertEqual(report["result"], "pass")
        self.assertTrue(report["compile_only"])
        self.assertFalse(report["physical_or_rf_evidence"])
        self.assertEqual(report["toolchain"]["compiler_version"], "14.2.0")
        self.assertEqual(set(report["artifacts"]), {"application_elf", "application_bin",
                         "bootloader_bin", "partition_table_bin"})

    def test_stale_generated_configuration_is_rejected(self):
        linked = self.prepare_wireless_build()
        generated = self.build / "config/sdkconfig.json"
        values = json.loads(generated.read_text())
        values["TILTMOUSE_OUTPUT_USB"] = True
        manifest.write_json(generated, values)
        with mock.patch.object(isolation, "linked_functions", return_value=linked):
            with self.assertRaisesRegex(ValueError, "disagrees"):
                isolation.qualify(self.root, self.build, self.snapshot, "espnow-public-fixture")

    def test_lto_in_actual_compile_commands_is_rejected(self):
        linked = self.prepare_wireless_build()
        manifest.write_json(self.build / "compile_commands.json", [{"command": "cc -flto=auto -c app.c"}])
        with mock.patch.object(isolation, "linked_functions", return_value=linked):
            with self.assertRaisesRegex(ValueError, "LTO"):
                isolation.qualify(self.root, self.build, self.snapshot, "espnow-public-fixture")


if __name__ == "__main__":
    unittest.main()
