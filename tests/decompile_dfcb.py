#!/usr/bin/env python3
"""Decode a binary .dfcb back to readable text .dfc (the reverse of compile_dfcb)."""

import sys

from app_build import convert


def main():
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} input.dfcb output.dfc", file=sys.stderr)
        return 2
    return convert("dfc_text_export", sys.argv[1], sys.argv[2])


if __name__ == "__main__":
    raise SystemExit(main())
