#!/usr/bin/env python3
"""Capture the source inputs that must remain unchanged across a firmware build.

Outputs belong in an ignored build directory. No private provisioning values are
written. The optional wireless input must be the exact published CI fixture.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


PUBLIC_FIXTURE_PATH = "main/tiltmouse_sender_config.local.h"
PUBLIC_FIXTURE = """#ifndef TILTMOUSE_LOCAL_TEST_CONFIGURATION_H
#define TILTMOUSE_LOCAL_TEST_CONFIGURATION_H
#define TM_ESPNOW_LOCAL_CONFIG { .sender_mac = {2, 3, 4, 5, 6, 7}, .receiver_mac = {10, 11, 12, 13, 14, 15}, .peer_key = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, .channel = 6, .config_id = UINT64_C(0x123456789abcdef0), .generation = 1u }
#endif
"""


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def canonical_digest(value: object) -> str:
    return sha256_bytes(json.dumps(value, sort_keys=True,
                                   separators=(",", ":")).encode("utf-8"))


def blob_digest(data: bytes, algorithm: str) -> str:
    digest = hashlib.new(algorithm)
    digest.update(f"blob {len(data)}\0".encode("ascii"))
    digest.update(data)
    return digest.hexdigest()


def git(root: Path, *arguments: str) -> bytes:
    return subprocess.run(["git", "-C", str(root), *arguments], check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout


def output_is_ignored(root: Path, relative: str) -> bool:
    result = subprocess.run(["git", "-C", str(root), "check-ignore", "--quiet", relative],
                            check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode not in (0, 1):
        detail = result.stderr.decode("utf-8", errors="replace").strip()
        raise ValueError(f"Git could not check the snapshot output path: {detail}")
    return result.returncode == 0


def fixture_tokens(text: str) -> list[str]:
    # Compare tokens, including preprocessor line boundaries: a changed macro,
    # extra directive or private key must never receive the public-fixture label.
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", "", text)
    lines = []
    for line in text.splitlines():
        if line.strip():
            lines.append(re.findall(r"[A-Za-z_][A-Za-z_0-9]*|0[xX][0-9a-fA-F]+|[0-9]+|[^\s]", line))
    return [json.dumps(line) for line in lines]


def verify_public_fixture(root: Path) -> None:
    path = root / PUBLIC_FIXTURE_PATH
    if not path.is_file() or path.is_symlink():
        raise ValueError("Public wireless fixture header is missing or is a symlink")
    if fixture_tokens(path.read_text(encoding="utf-8")) != fixture_tokens(PUBLIC_FIXTURE):
        raise ValueError("Refusing public-fixture label: provisioning header differs from the published CI fixture")


def capture_source(root: Path, public_wireless_fixture: bool = False) -> dict:
    root = root.resolve()
    top = Path(git(root, "rev-parse", "--show-toplevel").decode().strip()).resolve()
    if top != root:
        raise ValueError("--source must be the repository root")
    commit = git(root, "rev-parse", "HEAD").decode().strip()
    tree = git(root, "rev-parse", "HEAD^{tree}").decode().strip()
    status = git(root, "status", "--porcelain=v1", "-z", "--untracked-files=all")
    object_format = git(root, "rev-parse", "--show-object-format").decode().strip()
    if object_format not in ("sha1", "sha256"):
        raise ValueError("Unsupported Git object format")
    committed = {}
    for entry in git(root, "ls-tree", "-rz", "--full-tree", "HEAD").decode("utf-8").split("\0"):
        if entry:
            metadata, name = entry.split("\t", 1)
            mode, kind, digest = metadata.split(" ")
            committed[name] = (mode, kind, digest)
    names = set(git(root, "ls-files", "-z", "--cached", "--others",
                    "--exclude-standard").decode("utf-8").split("\0"))
    names.discard("")
    if public_wireless_fixture:
        verify_public_fixture(root)
        names.add(PUBLIC_FIXTURE_PATH)
    inputs = {}
    current_blobs = {}
    for name in sorted(names):
        path = root / name
        if path.is_symlink():
            data = os.readlink(path).encode("utf-8")
            inputs[name] = {"kind": "symlink", "sha256":
                            sha256_bytes(data)}
            current_blobs[name] = ("120000", "blob", blob_digest(data, object_format))
        elif path.is_file():
            data = path.read_bytes()
            executable = bool(path.stat().st_mode & 0o111)
            inputs[name] = {"kind": "file", "sha256": sha256_bytes(data), "executable": executable}
            current_blobs[name] = ("100755" if executable else "100644", "blob",
                                   blob_digest(data, object_format))
        elif not path.exists():
            inputs[name] = {"kind": "missing"}
        else:
            raise ValueError(f"Unsupported source input (directory or submodule): {name}")
    mismatches = sorted(name for name, value in committed.items() if current_blobs.get(name) != value)
    return {
        "root": str(root),
        "commit": commit,
        "tree": tree,
        "dirty": bool(status) or bool(mismatches),
        "git_reported_dirty": bool(status),
        "tracked_matches_commit": not mismatches,
        "nonmatching_tracked_inputs": mismatches,
        "status_sha256": sha256_bytes(status),
        "status_porcelain": [entry for entry in status.decode("utf-8").split("\0") if entry],
        "public_wireless_fixture": public_wireless_fixture,
        "inputs": inputs,
        "inputs_sha256": canonical_digest(inputs),
    }


def verify_source_snapshot(root: Path, snapshot_path: Path) -> dict:
    snapshot = json.loads(snapshot_path.read_text(encoding="utf-8"))
    if snapshot.get("schema") != 1 or snapshot.get("kind") != "tiltmouse-source-snapshot":
        raise ValueError("Unsupported source snapshot")
    before = snapshot["source"]
    if canonical_digest(before["inputs"]) != before["inputs_sha256"]:
        raise ValueError("Source snapshot input digest does not match its contents")
    after = capture_source(root, before.get("public_wireless_fixture", False))
    for key in ("commit", "tree", "dirty", "status_sha256", "inputs_sha256"):
        if before[key] != after[key]:
            raise ValueError(f"Source changed after the pre-build snapshot: {key}")
    return after


def write_json(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    snapshot = commands.add_parser("snapshot", help="Run immediately before the build")
    snapshot.add_argument("--source", type=Path, default=Path("."))
    snapshot.add_argument("--output", type=Path, required=True)
    snapshot.add_argument("--require-clean", action="store_true")
    snapshot.add_argument("--public-wireless-fixture", action="store_true")
    args = parser.parse_args()
    try:
        root = args.source.resolve()
        output = args.output.resolve()
        if output.is_relative_to(root):
            relative = str(output.relative_to(root))
            if not output_is_ignored(root, relative):
                raise ValueError("Snapshot output inside the repository must be gitignored")
        source = capture_source(root, args.public_wireless_fixture)
        if args.require_clean and source["dirty"]:
            raise ValueError("Source snapshot requires a clean checkout")
        write_json(output, {"schema": 1, "kind": "tiltmouse-source-snapshot", "source": source})
        print(f"PASS: source snapshot {source['commit']} inputs={len(source['inputs'])} dirty={source['dirty']}")
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"FAIL: {error}\n")


if __name__ == "__main__":
    main()
