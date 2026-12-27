#!/usr/bin/env python3
"""Compare two PET_REPLAY_OUT logs and fail on any hash mismatch (M0)."""
import re
import sys

LINE = re.compile(r"^\[replay\]\s+step=(\d+)\s+label=(\S+)\s+hash=([0-9a-f]{16})\s*$")


def load(path: str):
    out = {}
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            m = LINE.match(line.strip())
            if m:
                out[(int(m.group(1)), m.group(2))] = m.group(3)
    return out


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: replay_compare.py A.log B.log")
        return 2
    a = load(sys.argv[1])
    b = load(sys.argv[2])
    if not a or not b:
        print(f"missing state lines: A={len(a)} B={len(b)}")
        return 2
    ok = True
    for key in sorted(set(a) | set(b)):
        if a.get(key) != b.get(key):
            print(f"MISMATCH step={key[0]} label={key[1]} A={a.get(key)} B={b.get(key)}")
            ok = False
    print(f"compared {len(a)} state lines: {'OK' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
