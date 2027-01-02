#!/usr/bin/env python3
"""Generate a small ladder of credentials for on-device memory testing."""

from pathlib import Path
import subprocess
import sys
import tempfile

from app_build import ROOT, build, flipper_defines


def main():
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} output-directory", file=sys.stderr)
        return 2
    output = Path(sys.argv[1]).resolve()
    output.mkdir(parents=True, exist_ok=True)
    definitions = dict(definition[2:].split("=", 1) for definition in flipper_defines())
    pool_size = int(definitions["DFC_FILE_POOL_SIZE"])
    max_apps = int(definitions["DFC_MAX_APPS"])
    has_8k = definitions["DFC_ENABLE_STORAGE_8K"] == "1"
    cases = [
        (1, 0, None),
        (1, 512, None),
        (1, 1024, None),
        (1, 2048, None),
        (1, 3072, None),
        (1, 4096, None),
        (2, 2048, None),
        (4, 3072, None),
        (4, 4096, None),
        (8, 4096, None),
        (16, 3740, 28),
    ]
    if has_8k and pool_size >= 8192:
        cases.extend(((1, 8192, None), (8, 8192, None)))
    with tempfile.TemporaryDirectory(prefix="dfc-stress-") as tmp:
        executable = Path(tmp) / "make_stress_dfcb"
        build("dfc_codec_desfire", [ROOT / "tests/make_stress_dfcb.c"], executable, plugin=False)
        for apps, payload, file_count in cases:
            if apps > max_apps or payload > pool_size:
                continue
            file_suffix = f"-f{file_count}" if file_count is not None else ""
            path = output / f"stress-a{apps}{file_suffix}-d{payload}.dfcb"
            command = [str(executable), str(path), str(apps), str(payload), "3"]
            if file_count is not None:
                command.append(str(file_count))
            subprocess.run(command, check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
