#!/usr/bin/env python3
"""Keep the copyable GUI example identical to the GUI case the tests execute.

`test/cases/gui/` is the claim: eighteen ctest cases exercise its frame clock, op stream,
reconciler, focus, IME and two painters. `examples/gui/` is the same source without the assertions,
so a consumer can lift it into a project. Two copies are normally a drift bug - this is the tool
that makes them one artifact, not two.

The check is deliberately byte-for-byte. A comment edit, a changed constant or a new feature has to
be made on both sides or lint fails; there is no "close enough" for code a consumer copies.

Usage:

    python3 tools/check_gui_example.py            # compare the two directories
    python3 tools/check_gui_example.py --self-check   # prove the comparison detects a change
"""

from __future__ import annotations

import argparse
import pathlib
import sys
import tempfile

SHARED = (
    "core.cpp",
    "display_list.h",
    "framework.js",
    "main.cpp",
    "demo.js",
    "window.cpp",
    "window-app.js",
    "renderer.h",
    "render_gdi.cpp",
    "render_skia.cpp",
)

CASE = pathlib.Path("test/cases/gui")
EXAMPLE = pathlib.Path("examples/gui")


def check(root: pathlib.Path) -> list[str]:
    errors: list[str] = []
    case = root / CASE
    example = root / EXAMPLE
    for name in SHARED:
        left = case / name
        right = example / name
        if not left.is_file():
            errors.append(f"::error file={left.as_posix()}::missing: the case owns this file")
            continue
        if not right.is_file():
            errors.append(f"::error file={right.as_posix()}::missing: copy the file from {left.as_posix()}")
            continue
        if left.read_bytes() != right.read_bytes():
            errors.append(
                f"::error file={right.as_posix()}::differs from {left.as_posix()} - "
                "the example must be the code the tests execute"
            )
    return errors


def self_check() -> int:
    """Prove both halves: identical trees pass, and one changed byte fails."""
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        for base in (CASE, EXAMPLE):
            (root / base).mkdir(parents=True)
        for name in SHARED:
            (root / CASE / name).write_bytes(b"// same\n")
            (root / EXAMPLE / name).write_bytes(b"// same\n")
        if check(root):
            print("self-check failed: identical copies were reported as drift")
            return 1
        with (root / EXAMPLE / SHARED[0]).open("ab") as handle:
            handle.write(b"// drift\n")
        if not check(root):
            print("self-check failed: a changed byte was not reported")
            return 1
    print("self-check ok: nine files compared, one changed byte detected")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-check", action="store_true", help="prove the check detects drift")
    args = parser.parse_args()

    if args.self_check:
        return self_check()

    root = pathlib.Path(__file__).resolve().parent.parent
    errors = check(root)
    for error in errors:
        print(error)
    if errors:
        print(f"::error::{len(errors)} file(s) drifted between the GUI case and the example")
        return 1
    print(f"gui example: {len(SHARED)} files identical to the case")
    return 0


if __name__ == "__main__":
    sys.exit(main())
