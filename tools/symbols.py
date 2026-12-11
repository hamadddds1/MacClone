#!/usr/bin/env python3
"""Prints MacClone.exe's function list for crash reports: "rva name" lines sorted by address.

Reads `nm -C --defined-only` output on stdin. Names are cut at the parameter list. The C++
library's own functions are listed as "~" only (unknown in reports), which keeps the list small
and stops a library function from being blamed on the MacClone function placed before it."""
import re
import sys

IMAGE_BASE = 0x140000000
rows = {}
for line in sys.stdin:
    parts = line.rstrip("\n").split(" ", 2)
    if len(parts) < 3 or parts[1] not in ("t", "T"):
        continue
    full = parts[2]
    name = full.split("(", 1)[0].strip()
    lam = re.search(r"([A-Za-z_][\w:]*)\([^()]*\)(?: const)?::\{lambda", full)
    if lam and not lam.group(1).startswith("std::"):
        name = lam.group(1) + " (lambda)"
    if not name or name.startswith("."):
        continue  # section names
    if name.startswith(("std::", "__gnu", "_ZN", "__")):
        name = "~"
    rva = int(parts[0], 16) - IMAGE_BASE
    if rva <= 0:
        continue
    rows.setdefault(rva, name)
for rva in sorted(rows):
    sys.stdout.write("%x %s\n" % (rva, "".join(c if 32 <= ord(c) < 127 else "?" for c in rows[rva])))
