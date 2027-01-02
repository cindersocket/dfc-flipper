#!/usr/bin/env python3
"""Verify that lib/tiny-crypto-c satisfies lib/dfc-core's Flipper package requirements.

Both submodules use orphan Flipper source-package branches (e.g. flipper-v2.3.0
and flipper-v5.0.0), so git ancestry checks fail even when the packaged sources
match. Instead, validate the core manifest's required source files, the minimum
tiny-crypto-c version declared in common.h, and required FAST S-box / CRC headers.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys


MIN_CORE_VERSION = (2, 3, 0)
MIN_CRYPTO_VERSION = (5, 0, 0)


def _parse_semver(text: str) -> tuple[int, int, int]:
    match = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", text.strip())
    if not match:
        raise ValueError(f"invalid semantic version: {text!r}")
    return tuple(int(part) for part in match.groups())


def _read_tc_version(crypto_dir: Path) -> tuple[int, int, int]:
    common_h = crypto_dir / "src/tiny_crypto/common.h"
    if not common_h.is_file():
        raise ValueError(f"missing {common_h}")
    text = common_h.read_text(encoding="utf-8")
    parts = []
    for name in ("TC_VERSION_MAJOR", "TC_VERSION_MINOR", "TC_VERSION_PATCH"):
        match = re.search(rf"^\s*#define\s+{name}\s+(\d+)\b", text, re.M)
        if not match:
            raise ValueError(f"missing {name} in {common_h}")
        parts.append(int(match.group(1)))
    return tuple(parts)


def verify_pins(core_dir: Path, crypto_dir: Path) -> list[str]:
    errors: list[str] = []
    manifest_path = core_dir / "manifest.json"
    if not manifest_path.is_file():
        return [f"missing dfc-core manifest: {manifest_path}"]

    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("schema") != 1:
        errors.append(f"unsupported dfc-core manifest schema: {manifest.get('schema')!r}")

    try:
        core_version = _parse_semver(str(manifest.get("version", "")))
        if core_version < MIN_CORE_VERSION:
            errors.append(
                f"dfc-core version {core_version} is older than required {MIN_CORE_VERSION}"
            )
    except ValueError as exc:
        errors.append(str(exc))

    try:
        crypto_version = _read_tc_version(crypto_dir)
        if crypto_version < MIN_CRYPTO_VERSION:
            errors.append(
                f"tiny-crypto-c version {crypto_version} is older than required {MIN_CRYPTO_VERSION}"
            )
    except ValueError as exc:
        errors.append(str(exc))

    plugins = manifest.get("plugins")
    if not isinstance(plugins, dict) or not plugins:
        errors.append("dfc-core manifest has no plugins")
        plugins = {}
    required_sources: set[str] = set()
    for plugin in plugins.values():
        required_sources.update(plugin.get("tiny_crypto_sources", ()))
    for rel in sorted(required_sources):
        if not (crypto_dir / rel).is_file():
            errors.append(f"tiny-crypto-c is missing required source {rel}")

    required_headers = (
        ("src/tiny_crypto/crc.h", "TC_CRC32_update"),
        ("src/tiny_crypto/config_aes.h", "TC_AES_SBOX_MODE_FAST"),
        ("src/tiny_crypto/config_aes.h", "TC_AES_SBOX_MODE_CONSTANT_TIME"),
        ("src/tiny_crypto/config_des.h", "TC_DES_SBOX_MODE_FAST"),
        ("src/tiny_crypto/config_des.h", "TC_DES_SBOX_MODE_CONSTANT_TIME"),
    )
    for rel, symbol in required_headers:
        path = crypto_dir / rel
        if not path.is_file():
            errors.append(f"tiny-crypto-c is missing required header {rel}")
        elif symbol not in path.read_text(encoding="utf-8"):
            errors.append(f"{rel} does not define {symbol}")

    return errors


def main(argv: list[str] | None = None) -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core", type=Path, default=root / "lib/dfc-core")
    parser.add_argument("--crypto", type=Path, default=root / "lib/tiny-crypto-c")
    args = parser.parse_args(argv)

    errors = verify_pins(args.core, args.crypto)
    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
