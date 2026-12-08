#!/usr/bin/env python3
"""Qualify linked TiltMouse firmware roles and write exact artifact identities.

Run in the pinned ESP-IDF Python environment (pyelftools is required). This is
build evidence only: it performs no flashing, USB operation or radio activity.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
from firmware_manifest import sha256_bytes, sha256_file, verify_source_snapshot, write_json


ROLES = ("usb", "usb-diagnostic", "usb-raw", "espnow-public-fixture")
EXPECTED_DEPENDENCIES = {"idf": "6.1.0", "espressif/esp_tinyusb": "2.3.0",
                         "espressif/tinyusb": "0.21.0~1"}
HID_GOLDEN = bytes.fromhex(
    "05010902a1010901a10005091901290215002501950275018102"
    "9501750681030501093009311581257f750895028106c0c0")
WIFI_INITIALIZERS = ("esp_wifi_init", "esp_wifi_start", "esp_now_init", "tm_espnow_mouse_init")
BLE_PREFIXES = ("esp_bt_controller_", "esp_bluedroid_", "esp_nimble_hci_", "nimble_port_",
                "ble_hs_init", "ble_gap_init")
CDC_PREFIXES = ("tinyusb_cdcacm_", "tinyusb_console_", "tud_cdc_", "cdcd_")
RAW_PREFIXES = ("tm_raw_capture_",)
INDICATOR_PREFIXES = ("tm_sensor_indicator_",)


def parse_value(value: str):
    value = value.strip()
    if value in ("y", "n"):
        return value == "y"
    if value.startswith('"'):
        return json.loads(value)
    if re.fullmatch(r"[+-]?[0-9]+", value):
        return int(value, 10)
    try:
        return int(value, 0)
    except ValueError:
        if re.fullmatch(r"[+-]?[0-9]+\.[0-9]+(?:[eE][+-]?[0-9]+)?", value):
            return float(value)
        return value


def read_sdkconfig(path: Path) -> dict:
    values = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        match = re.fullmatch(r"(CONFIG_[A-Za-z_0-9]+)=(.*)", line)
        disabled = re.fullmatch(r"# (CONFIG_[A-Za-z_0-9]+) is not set", line)
        if match:
            name, value = match[1], parse_value(match[2])
        elif disabled:
            name, value = disabled[1], False
        else:
            continue
        if name in values and values[name] != value:
            raise ValueError(f"Conflicting sdkconfig values for {name}")
        values[name] = value
    return values


def read_lock_versions(path: Path) -> dict:
    # The pinned component manager's lock schema uses these exact indentation
    # levels. Ignore nested dependency requirements and the root schema version.
    versions = {}
    dependency = None
    inside = False
    for line in path.read_text(encoding="utf-8").splitlines():
        if line == "dependencies:":
            inside = True
            continue
        if inside and line and not line.startswith(" "):
            inside = False
        if not inside:
            continue
        match = re.fullmatch(r"  ([^ ]+):", line)
        if match:
            dependency = match[1]
        match = re.fullmatch(r"    version: ['\"]?([^'\"]+)['\"]?", line)
        if match and dependency:
            if dependency in versions:
                raise ValueError(f"Duplicate lock version for {dependency}")
            versions[dependency] = match[1]
    return versions


def read_cmake_variables(path: Path) -> dict:
    values = {}
    text = path.read_text(encoding="utf-8")
    for match in re.finditer(r'set\((CMAKE_C_[A-Z_]+)\s+"([^"\n]*)"\)', text):
        values[match[1]] = match[2]
    return values


def linked_functions(path: Path) -> dict:
    from elftools.elf.elffile import ELFFile
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        table = elf.get_section_by_name(".symtab")
        if table is None:
            raise ValueError("An unstripped ELF with .symtab is required")
        names = set()
        for symbol in table.iter_symbols():
            if symbol["st_info"]["type"] == "STT_FUNC" and symbol["st_shndx"] != "SHN_UNDEF":
                names.add(symbol.name)
        return {"machine": elf["e_machine"], "elf_class": elf.elfclass,
                "little_endian": elf.little_endian, "functions": sorted(names)}


def symbol_matches(names: list[str], prefix: str, family: bool = False) -> list[str]:
    if family:
        return sorted(name for name in names if name.startswith(prefix))
    # GCC may clone a retained function as foo.constprop.N / foo.isra.N.
    return sorted(name for name in names if name == prefix or name.startswith(prefix + "."))


def role_policy(role: str, config: dict, names: list[str]) -> tuple[list[str], dict]:
    if role not in ROLES:
        raise ValueError("Unknown firmware role")
    errors = []
    evidence = {"required": {}, "forbidden": {}}
    wireless = role == "espnow-public-fixture"
    diagnostic = role in ("usb-diagnostic", "usb-raw")
    raw = role == "usb-raw"
    required_settings = {
        "CONFIG_IDF_TARGET": "esp32s3",
        "CONFIG_TILTMOUSE_OUTPUT_USB": not wireless,
        "CONFIG_TILTMOUSE_OUTPUT_ESPNOW": wireless,
        "CONFIG_TILTMOUSE_USB_DIAGNOSTICS": diagnostic,
        "CONFIG_TILTMOUSE_SENSOR_INDICATOR": diagnostic,
        "CONFIG_TILTMOUSE_RAW_STREAM": raw,
        "CONFIG_TINYUSB_CDC_COUNT": 1 if diagnostic else 0,
    }
    if not wireless:
        required_settings["CONFIG_TINYUSB_HID_COUNT"] = 1
    for name, expected in required_settings.items():
        if config.get(name, False) != expected:
            errors.append(f"{role}: {name} must be {expected!r}")
    for name in ("CONFIG_BT_ENABLED", "CONFIG_BT_NIMBLE_ENABLED", "CONFIG_BT_BLUEDROID_ENABLED",
                 "CONFIG_COMPILER_LTO", "CONFIG_COMPILER_LTO_ENABLE"):
        if config.get(name, False):
            errors.append(f"Unsupported enabled configuration: {name}")
    required = ["app_main"]
    forbidden = [(prefix, True) for prefix in BLE_PREFIXES]
    if wireless:
        required += ["tm_espnow_mouse_init", "esp_wifi_init", "esp_now_init", "tm_fnr_sender_encode"]
        forbidden += [("tiltmouse_usb_hid_mouse_init", False), ("tinyusb_driver_install", False)]
    else:
        required += ["tiltmouse_usb_hid_mouse_init", "tinyusb_driver_install"]
        forbidden += [(prefix, False) for prefix in WIFI_INITIALIZERS]
    if diagnostic:
        required += ["tinyusb_cdcacm_init", "tm_sensor_indicator_init"]
        if raw:
            required += ["tm_raw_capture_tick"]
            forbidden += [("tinyusb_console_", True)]
        else:
            required += ["tinyusb_console_init"]
    else:
        forbidden += [(prefix, True) for prefix in CDC_PREFIXES + INDICATOR_PREFIXES]
    if not raw:
        forbidden += [(prefix, True) for prefix in RAW_PREFIXES]
    for name in required:
        found = symbol_matches(names, name)
        evidence["required"][name] = found
        if not found:
            errors.append(f"Required linked function missing: {name}")
    for name, family in forbidden:
        found = symbol_matches(names, name, family)
        evidence["forbidden"][name] = found
        if found:
            errors.append(f"Forbidden linked function(s): {', '.join(found)}")
    return errors, evidence


def verify_image_binding(path: Path, elf_sha256: str) -> dict:
    data = path.read_bytes()
    # ESP32-S3 image header (24), first segment header (8), application
    # descriptor (256). IDF v6.1 elf2image writes the ELF hash at 0xb0.
    if len(data) < 288 or data[0] != 0xE9 or not 1 <= data[1] <= 16:
        raise ValueError("Not an ESP application image with an application descriptor")
    if struct.unpack_from("<H", data, 12)[0] != 9:
        raise ValueError("Application BIN is not for ESP32-S3")
    segment_size = struct.unpack_from("<I", data, 28)[0]
    if segment_size < 256 or segment_size > len(data) - 32:
        raise ValueError("Application descriptor segment is truncated")
    if data[32:36] != struct.pack("<I", 0xABCD5432):
        raise ValueError("Application descriptor magic is missing")
    if data[176:208].hex() != elf_sha256:
        raise ValueError("Application BIN embeds a different ELF SHA-256")

    def string_at(offset: int, length: int) -> str:
        return data[32 + offset:32 + offset + length].split(b"\0", 1)[0].decode("utf-8")

    return {"elf_sha256": data[176:208].hex(), "chip_id": 9,
            "project_version": string_at(16, 32), "project_name": string_at(48, 32),
            "compile_time": string_at(80, 16), "compile_date": string_at(96, 16),
            "idf_version": string_at(112, 32)}


def within_build(build: Path, value: str) -> Path:
    path = Path(value)
    path = path.resolve() if path.is_absolute() else (build / path).resolve()
    if not path.is_relative_to(build):
        raise ValueError("Artifact path escapes the selected build directory")
    return path


def describe_file(path: Path) -> dict:
    if not path.is_file():
        raise ValueError(f"Required build evidence missing: {path}")
    return {"path": str(path), "bytes": path.stat().st_size, "sha256": sha256_file(path)}


def verify_generated_config(build: Path, config: dict) -> dict:
    json_path = build / "config/sdkconfig.json"
    header_path = build / "config/sdkconfig.h"
    generated = json.loads(json_path.read_text(encoding="utf-8"))
    if not isinstance(generated, dict) or not generated:
        raise ValueError("Generated sdkconfig.json is empty or invalid")
    for name, value in generated.items():
        key = name if name.startswith("CONFIG_") else "CONFIG_" + name
        if config.get(key, False) != value:
            raise ValueError(f"Generated config JSON disagrees with sdkconfig: {key}")
    header = {}
    for match in re.finditer(r"^#define (CONFIG_[A-Za-z_0-9]+) (.+)$",
                             header_path.read_text(encoding="utf-8"), re.MULTILINE):
        header[match[1]] = parse_value(match[2])
    for name, value in config.items():
        if name.startswith(("CONFIG_TILTMOUSE_", "CONFIG_TINYUSB_")):
            if header.get(name, False) != value:
                raise ValueError(f"Generated config header disagrees with sdkconfig: {name}")
    return {"json": describe_file(json_path), "header": describe_file(header_path)}


def qualify(source: Path, build: Path, snapshot: Path, role: str) -> dict:
    source, build = source.resolve(), build.resolve()
    identity = verify_source_snapshot(source, snapshot)
    if role == "espnow-public-fixture" and not identity["public_wireless_fixture"]:
        raise ValueError("Wireless role requires a public-fixture source snapshot")
    description_path = build / "project_description.json"
    description = json.loads(description_path.read_text(encoding="utf-8"))
    if Path(description["project_path"]).resolve() != source:
        raise ValueError("Build metadata belongs to a different source directory")
    if Path(description["build_dir"]).resolve() != build or description["target"] != "esp32s3":
        raise ValueError("Build metadata directory or target mismatch")
    if description["git_revision"] not in ("v6.1", "v6.1.0", "6.1.0"):
        raise ValueError("Build metadata does not identify the pinned ESP-IDF v6.1 release")
    sdkconfig = Path(description["config_file"]).resolve()
    config = read_sdkconfig(sdkconfig)
    generated_config = verify_generated_config(build, config)
    lock = source / "dependencies.lock"
    versions = read_lock_versions(lock)
    for name, expected in EXPECTED_DEPENDENCIES.items():
        if versions.get(name) != expected:
            raise ValueError(f"Dependency lock must pin {name} to {expected}")
    compiler_files = sorted((build / "CMakeFiles").glob("*/CMakeCCompiler.cmake"))
    if len(compiler_files) != 1:
        raise ValueError("Require one CMake C compiler identity file")
    compiler = read_cmake_variables(compiler_files[0])
    if not compiler.get("CMAKE_C_COMPILER_VERSION") or compiler.get("CMAKE_C_COMPILER_ID") != "GNU":
        raise ValueError("Missing or unsupported build compiler identity")
    if compiler.get("CMAKE_C_COMPILER") != description["c_compiler"]:
        raise ValueError("Compiler identity disagrees with project build metadata")
    cache_path = build / "CMakeCache.txt"
    cache = cache_path.read_text(encoding="utf-8")
    compile_path = build / "compile_commands.json"
    commands = compile_path.read_text(encoding="utf-8")
    if not isinstance(json.loads(commands), list):
        raise ValueError("Compilation database must be a JSON array")
    if re.search(r"(?:^|[=;\s\"])-flto(?:[=;\s\"]|$)", cache + "\n" + commands, re.MULTILINE):
        raise ValueError("LTO prevents this symbol-presence qualification; use the pinned non-LTO build")
    elf = within_build(build, description["app_elf"])
    binary = within_build(build, description["app_bin"])
    functions = linked_functions(elf)
    if functions["machine"] != "EM_XTENSA" or functions["elf_class"] != 32 or not functions["little_endian"]:
        raise ValueError("Expected a 32-bit little-endian Xtensa application ELF")
    errors, symbol_evidence = role_policy(role, config, functions["functions"])
    artifacts = {"application_elf": describe_file(elf), "application_bin": describe_file(binary)}
    image = verify_image_binding(binary, artifacts["application_elf"]["sha256"])
    for key, metadata_key in (("project_name", "project_name"), ("project_version", "project_version"),
                              ("idf_version", "git_revision")):
        if image[key] != description[metadata_key][:31]:
            errors.append(f"Application descriptor disagrees with project metadata: {key}")
    flash_path = build / "flasher_args.json"
    flash = json.loads(flash_path.read_text(encoding="utf-8"))
    if flash.get("extra_esptool_args", {}).get("chip") != "esp32s3":
        raise ValueError("Flash metadata target is not ESP32-S3")
    flash_files = {str(int(offset, 0)): within_build(build, name)
                   for offset, name in flash["flash_files"].items()}
    for name, key in (("application_bin", "app"), ("bootloader_bin", "bootloader"),
                      ("partition_table_bin", "partition-table")):
        entry = flash[key]
        path = within_build(build, entry["file"])
        if flash_files.get(str(int(entry["offset"], 0))) != path:
            raise ValueError(f"Flash metadata offset/file disagreement: {key}")
        if name == "application_bin" and path != binary:
            raise ValueError("Flash metadata selects a different application BIN")
        artifacts[name] = describe_file(path)
        artifacts[name]["flash_offset"] = entry["offset"]
    bootloader_elf = description.get("bootloader_elf")
    if bootloader_elf:
        artifacts["bootloader_elf"] = describe_file(within_build(build, bootloader_elf))
    descriptors = None
    if role != "espnow-public-fixture":
        from check_usb_descriptors import check_configuration, symbol_bytes
        configuration = symbol_bytes(elf, "s_configuration_descriptor")
        report = symbol_bytes(elf, "s_hid_report_descriptor")
        hid = check_configuration(configuration, role != "usb")
        if report != HID_GOLDEN or int.from_bytes(hid[7:9], "little") != len(report):
            errors.append("Linked USB HID report differs from the production 24-bit golden bytes")
        descriptors = {"configuration_sha256": sha256_bytes(configuration),
                       "report_sha256": sha256_bytes(report), "report_bytes": len(report),
                       "report_bits": 24, "physical_enumeration_evidence": False}
    report = {
        "schema": 1, "kind": "tiltmouse-firmware-qualification", "role": role,
        "result": "fail" if errors else "pass", "errors": errors,
        "disposition": "Experimental / Draft / HOLD",
        "compile_only": role == "espnow-public-fixture", "physical_or_rf_evidence": False,
        "source": identity, "source_snapshot": describe_file(snapshot.resolve()),
        "sdkconfig": describe_file(sdkconfig), "generated_config": generated_config,
        "settings": {name: value for name, value in sorted(config.items())
                     if name.startswith(("CONFIG_TILTMOUSE_", "CONFIG_TINYUSB_", "CONFIG_BT_"))},
        "dependency_lock": describe_file(lock), "dependency_versions": versions,
        "component_manifest": describe_file(source / "main/idf_component.yml"),
        "build_metadata": {"project_description": describe_file(description_path),
                           "cmake_cache": describe_file(cache_path),
                           "compiler": describe_file(compiler_files[0]),
                           "compile_commands": describe_file(compile_path),
                           "flasher_args": describe_file(flash_path)},
        "toolchain": {"idf_version": description["git_revision"], "idf_path": description["idf_path"],
                      "compiler_path": description["c_compiler"],
                      "compiler_id": compiler["CMAKE_C_COMPILER_ID"],
                      "compiler_version": compiler["CMAKE_C_COMPILER_VERSION"]},
        "artifacts": artifacts, "application_descriptor": image,
        "linked_evidence": symbol_evidence, "usb_descriptors": descriptors,
        "limits": [
            "Linked presence does not prove that a runtime branch executes; absence is checked only for the pinned non-LTO build.",
            "Archive dependencies can be present without linked initializers; component lists are not used as isolation proof.",
            "The source snapshot must be taken before this build; the checker cannot independently prove the operator's invocation order.",
            "Generated configuration, dependency locks and build metadata are hashed; dependency-manager integrity remains part of the pinned build gate.",
            "No flashing, USB enumeration, hardware control quality, radio operation or device latency is established.",
        ],
    }
    compiler_path = Path(description["c_compiler"])
    if compiler_path.is_file():
        report["toolchain"]["compiler_executable"] = describe_file(compiler_path)
    return report


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=Path("."))
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--source-snapshot", type=Path, required=True)
    parser.add_argument("--role", choices=ROLES, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        report = qualify(args.source, args.build, args.source_snapshot, args.role)
    except (ValueError, OSError, KeyError, ImportError, subprocess.CalledProcessError) as error:
        report = {"schema": 1, "kind": "tiltmouse-firmware-qualification", "role": args.role,
                  "result": "fail", "errors": [str(error)], "physical_or_rf_evidence": False}
    write_json(args.output, report)
    if report["result"] != "pass":
        for error in report["errors"]:
            print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
    print(f"PASS: {args.role} linked isolation, 24-bit HID where applicable, exact build artifacts")
    print(json.dumps({
        "role": args.role, "source_commit": report["source"]["commit"],
        "source_tree": report["source"]["tree"],
        "sdkconfig_sha256": report["sdkconfig"]["sha256"],
        "application_bin_sha256": report["artifacts"]["application_bin"]["sha256"],
        "application_elf_sha256": report["artifacts"]["application_elf"]["sha256"],
    }, sort_keys=True))


if __name__ == "__main__":
    main()
