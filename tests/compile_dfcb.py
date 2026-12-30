#!/usr/bin/env python3
"""Compile a .dfc of any card with the app's own import plugin, so with its limits."""

import sys

from app_build import convert


def main():
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} input.dfc output.dfcb", file=sys.stderr)
        return 2
    return convert("dfc_text_import", sys.argv[1], sys.argv[2])


if __name__ == "__main__":
    raise SystemExit(main())
