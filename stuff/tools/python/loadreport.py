#!/usr/bin/env python3
"""Parse a Makroncast MLOAD load report (serial log or VMU MKLOAD file).

The device prints parse-friendly lines (TEMPORAL Fase 0b, see
IA/PLAN-sh4der-pvr.md):
  MLOAD-BEGIN map=<name> rows=<n> note=<run-note>[ OVERFLOW]
  MLOAD <KIND> <ms> <bytes> <name>      (full table; serial only)
  MLOAD-SUMMARY KIND=<k> count=.. total_ms=.. avg_ms=.. min_ms=.. ...
  MLOAD-WORST kbs=.. ms=.. bytes=.. kind=.. name=..
  MLOAD-COUNTER name=.. count=.. total=..
  MLOAD-END map=<name>

Usage:
  python3 loadreport.py serial.log        # full table + checks
  python3 loadreport.py MKLOAD            # VMU file (summary only)
  python3 loadreport.py --check serial.log  # exit 1 on OVERFLOW / parse error
  python3 loadreport.py --sort MKLOAD.vms > disc-sort.txt
                                          # mkdcdisc -S sort file (load order)

Stdlib only. Never modifies the input.
"""

import re
import sys

ENTRY = re.compile(r"MLOAD (TEX|MODEL|SND|MCB|LM|MAP|PHASE) (\d+) (\d+) (\S+)\s*$")
SUMMARY = re.compile(r"MLOAD-SUMMARY (.*)$")
WORST = re.compile(r"MLOAD-WORST (.*)$")
COUNTER = re.compile(r"MLOAD-COUNTER (.*)$")
BEGIN = re.compile(r"MLOAD-BEGIN (.*)$")


def parse_kv(text):
    out = {}
    for tok in text.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def sort_paths(kind, name):
    """MLOAD row -> candidate disc paths (disc-root-relative).

    Load order in the report becomes placement order: the generator
    assigns outer-edge weights in first-seen order. Unmatched candidates
    only produce mkdcdisc warnings, so ambiguous codecs emit both.
    """
    if kind == "TEX":
        return [f"/baseq2/{name}.pvr"]
    if kind == "MODEL":
        n = name[:-len(":sniff")] if name.endswith(":sniff") else name
        if not n or n.startswith("*"):
            return []
        if n.endswith(".bsp"):
            return [f"/baseq2/{n[:-len('.bsp')]}.mcbsp"]
        if n.endswith(".md2"):
            return [f"/baseq2/{n[:-len('.md2')]}.mcmd2"]
        if n.endswith(".sp2"):
            return [f"/baseq2/{n}"]
        return []
    if kind == "SND":
        n = name[1:] if name.startswith("#") else name
        for ext in (".adpcm", ".wav", ".ogg"):
            if n.lower().endswith(ext):
                n = n[: -len(ext)]
                break
        return [f"/baseq2/sound/{n}{e}" for e in (".adpcm", ".wav")]
    return []


def emit_sort(entries):
    """Print a mkdcdisc -S sort file: load order -> outer edge."""
    print("# mkdcdisc sort file generated from MLOAD load order.")
    print("# Higher lines load first; all weights negative (outer edge).")
    print("# Unmatched paths only warn; duplicates share the top weight.")
    seen = set()
    weight = -10000
    for kind, _ms, _by, name in entries:
        for p in sort_paths(kind, name):
            if p in seen:
                continue
            seen.add(p)
            print(f"{p} {weight}")
            weight += 10


def main(argv):
    check = False
    sort = False
    paths = []
    for a in argv[1:]:
        if a == "--check":
            check = True
        elif a == "--sort":
            sort = True
        elif a in ("-h", "--help"):
            print(__doc__)
            return 0
        else:
            paths.append(a)
    if not paths:
        print(__doc__)
        return 2

    ok = True
    for path in paths:
        try:
            with open(path, "r", errors="replace") as f:
                lines = f.read().splitlines()
        except OSError as e:
            print(f"{path}: cannot read: {e}")
            ok = False
            continue

        entries = [m.groups() for m in (ENTRY.search(l) for l in lines) if m]
        if sort:
            emit_sort(entries)
            continue
        begins = [m.group(1) for m in (BEGIN.search(l) for l in lines) if m]
        overflows = [l for l in lines if "OVERFLOW" in l and l.startswith("MLOAD-BEGIN")]
        ends = [l for l in lines if l.startswith("MLOAD-END")]

        print(f"== {path} ==")
        print(f"begin: {begins[-1] if begins else 'MISSING'}")
        print(f"end: {'ok' if ends else 'MISSING'}")
        print(f"entries: {len(entries)}")

        by_kind = {}
        for kind, ms, by, _name in entries:
            ms = int(ms)
            by = int(by)
            d = by_kind.setdefault(kind, {"n": 0, "tot": 0, "min": None, "max": None})
            d["n"] += 1
            d["tot"] += ms
            d["min"] = ms if d["min"] is None or ms < d["min"] else d["min"]
            d["max"] = ms if d["max"] is None or ms > d["max"] else d["max"]
        for kind in sorted(by_kind):
            d = by_kind[kind]
            avg = d["tot"] / d["n"] if d["n"] else 0
            print(f"  {kind}: n={d['n']} total={d['tot']}ms "
                  f"avg={avg:.1f}ms min={d['min']}ms max={d['max']}ms")

        # Worst throughput recomputed from entries (independent check).
        rates = []
        for kind, ms, by, name in entries:
            ms = int(ms)
            by = int(by)
            if kind == "MAP" or ms == 0 or by == 0:
                continue
            rates.append((by * 1000 // (ms * 1024), ms, by, kind, name))
        rates.sort()
        print("  worst KB/s:")
        for kbs, ms, by, kind, name in rates[:15]:
            print(f"    {kbs:6d} kB/s  {ms:5d}ms {by:8d}B {kind} {name}")

        for l in lines:
            m = SUMMARY.match(l) or WORST.match(l) or COUNTER.match(l)
            if m and not entries:
                # Summary-only file (VMU): echo device-computed lines.
                print(f"  {l}")

        if not begins or not ends:
            print("  WARN: incomplete report (missing BEGIN/END)")
            if check:
                ok = False
        if overflows:
            print("  WARN: table overflowed 1024 rows (first-seen kept)")
            if check:
                ok = False

    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
