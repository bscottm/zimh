#!/usr/bin/env python3
"""Sanity-check the generated Musashi opcode handler table.

m68ki_build_opcode_table() walks the generated table in groups keyed by
mask: everything until the first 0xff00 entry, then 0xff00, 0xf1f8, and
so on, ending at a {0, 0, 0} sentinel.  If the generator (m68kmake)
emits wrong masks, for example because a compiler miscompiled it, the
walk runs off the end of the table and crashes in ways that depend on
link layout.  This test fails early and obviously instead.
"""

import argparse
import re
import sys

ENTRY = re.compile(
    r"^\s*\{(m68k_op_\w+)\s*,\s*0x([0-9a-fA-F]+)\s*,\s*0x([0-9a-fA-F]+)\s*,",
    re.MULTILINE,
)

# Masks the table builder loops key on, in the order it consumes them.
REQUIRED_GROUP_MASKS = (0xFF00, 0xF1F8, 0xFFF0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("m68kops_c", help="generated m68kops.c")
    args = parser.parse_args()

    with open(args.m68kops_c, encoding="utf-8") as stream:
        entries = [
            (name, int(mask, 16), int(match, 16))
            for name, mask, match in ENTRY.findall(stream.read())
        ]

    failures = []
    if len(entries) < 1000:
        failures.append(f"only {len(entries)} table entries found")

    masks = [mask for _, mask, _ in entries]
    for required in REQUIRED_GROUP_MASKS:
        if required not in masks:
            failures.append(f"no entry has mask 0x{required:04x}")

    for name, mask, match in entries:
        if match & ~mask & 0xFFFF:
            failures.append(
                f"{name}: match 0x{match:04x} has bits outside "
                f"mask 0x{mask:04x}"
            )

    line_a = [e for e in entries if e[0] == "m68k_op_1010"]
    if line_a != [("m68k_op_1010", 0xF000, 0xA000)]:
        failures.append(f"line-A entry wrong: {line_a}")

    popcounts = [bin(mask).count("1") for mask in masks]
    if popcounts != sorted(popcounts):
        failures.append("entries are not ordered by mask bit count")

    if failures:
        for failure in failures[:20]:
            print(f"FAIL: {failure}", file=sys.stderr)
        return 1

    print(f"OK: {len(entries)} table entries")
    return 0


if __name__ == "__main__":
    sys.exit(main())
