#!/usr/bin/env python3
"""Parse a Makroncast MLOAD load report (serial log, qconsole.log or SD file).

Device format:
  MLOAD-BEGIN map=<name> rows=<n>[ note=<tag>][ OVERFLOW]
  MLOAD <KIND> [t0 ]<ms> <bytes> <name>   (t0 = start offset, newer builds)
       KIND: TEX|MODEL|MCB|SND-LOAD|SND-LAZY|LM|MAP|PHASE
       SND-LOAD = map-load S_EndRegistration preload; SND-LAZY = runtime
       fresh S_LoadSound outside registration (legacy logs use SND).
  MLOAD-SUMMARY KIND=<k> count=.. total_ms=.. avg_ms=.. min_ms=.. ...
  MLOAD-WORST kbs=.. ms=.. bytes=.. kind=.. name=..
  MLOAD-COUNTER name=.. count=.. total=..
  MLOAD-END map=<name>

The debug DC build streams this text to /sd/quake2/MKLOADnn.txt via fs_sd
(512-row cap; OVERFLOW is reported in MLOAD-BEGIN) and also prints it to
the console/serial. With t0 the parser also builds a waterfall: rows sorted
by start, an ASCII timeline, and exclusive time per row (duration minus
nested rows), so parent windows (MODEL world, MCB texinfo) stop hiding
their children.

Usage:
  python3 loadreport.py serial.log        # full table + checks
  python3 loadreport.py MKLOADnn.txt      # SD report file (same text)
  python3 loadreport.py --check file      # exit 1 on OVERFLOW / parse error
  python3 loadreport.py --waterfall file  # timeline + exclusive times

Stdlib only. Never modifies the input.
"""

import re
import sys

KINDS = r"(?:TEX|MODEL|MCB|SND-LOAD|SND-LAZY|SND|LM|MAP|PHASE)"
ENTRY_NEW = re.compile(r"^MLOAD (" + KINDS + r") (\d+) (\d+) (\d+) (\S+)\s*$")
ENTRY_OLD = re.compile(r"^MLOAD (" + KINDS + r") (\d+) (\d+) (\S+)\s*$")
SUMMARY = re.compile(r"^MLOAD-SUMMARY (.*)$")
BEGIN = re.compile(r"^MLOAD-BEGIN (.*)$")


def parse_lines(lines):
    """Returns (entries, begins, ends, overflows).
    entries: list of (kind, t0|None, ms, bytes, name)."""
    entries = []
    for l in lines:
        m = ENTRY_NEW.match(l)
        if m:
            kind, t0, ms, by, name = m.groups()
            entries.append((kind, int(t0), int(ms), int(by), name))
            continue
        m = ENTRY_OLD.match(l)
        if m:
            kind, ms, by, name = m.groups()
            entries.append((kind, None, int(ms), int(by), name))
    begins = [m.group(1) for m in (BEGIN.match(l) for l in lines) if m]
    ends = [l for l in lines if l.startswith("MLOAD-END")]
    overflows = [l for l in lines if "OVERFLOW" in l and l.startswith("MLOAD-BEGIN")]
    return entries, begins, ends, overflows


def report_table(entries):
    by_kind = {}
    for kind, _t0, ms, _by, _name in entries:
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
    rates = []
    for kind, _t0, ms, by, name in entries:
        if kind == "MAP" or ms == 0 or by == 0:
            continue
        rates.append((by * 1000 // (ms * 1024), ms, by, kind, name))
    rates.sort()
    print("  worst KB/s:")
    for kbs, ms, by, kind, name in rates[:15]:
        print(f"    {kbs:6d} kB/s  {ms:5d}ms {by:8d}B {kind} {name}")


def report_waterfall(entries):
    timed = [(k, t0, ms, by, n) for k, t0, ms, by, n in entries if t0 is not None]
    if not timed:
        print("  (no t0 column in this file; needs a newer device build)")
        return
    end = max(t0 + ms for _k, t0, ms, _b, _n in timed)
    width = 60
    scale = end / width if end else 1

    def exclusive(idx):
        # Nesting only: subtract rows strictly contained in this one
        # (children). Siblings that merely overlap, and the MAP window
        # itself, don't count. Exact for clean parent/child nesting.
        _k, t0, ms, _b, _n = timed[idx]
        if _k == "MAP" or ms == 0:
            return 0
        lo, hi = t0, t0 + ms
        covered = []
        for j, (k2, s2, m2, _b2, _n2) in enumerate(timed):
            if j == idx or k2 == "MAP" or m2 == 0:
                continue
            if s2 >= lo and s2 + m2 <= hi:
                covered.append((s2, s2 + m2))
        cov = 0
        cur = lo
        for a, b in sorted(covered):
            if b <= cur:
                continue
            if a > cur:
                cov += b - a
                cur = b
            else:
                cov += b - cur
                cur = b
        return max(0, ms - cov)

    excl = [(exclusive(i), k, t0, ms, by, n) for i, (k, t0, ms, by, n) in enumerate(timed)]
    by_kind = {}
    for e, k, _t0, ms, _b, _n in excl:
        d = by_kind.setdefault(k, [0, 0])
        d[0] += e
        d[1] += ms
    print("  exclusive vs total per kind:")
    for k in sorted(by_kind):
        print(f"    {k}: exclusive={by_kind[k][0]}ms total={by_kind[k][1]}ms")

    print("  timeline (rows >= 50ms, # = busy):")
    shown = sorted([x for x in excl if x[3] >= 50], key=lambda x: x[2])
    hidden = len(timed) - len(shown)
    for e, k, t0, ms, _b, n in shown:
        a = int(t0 / scale)
        b = max(a + 1, int((t0 + ms) / scale))
        bar = " " * a + "#" * (b - a)
        print(f"    {t0:7d} {bar:<60s} {ms:5d}ms excl={e:5d} {k} {n[:44]}")
    print(f"  ({hidden} rows < 50ms hidden)")


def main(argv):
    check = False
    waterfall = False
    paths = []
    for a in argv[1:]:
        if a == "--check":
            check = True
        elif a == "--waterfall":
            waterfall = True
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
        entries, begins, ends, overflows = parse_lines(lines)
        print(f"== {path} ==")
        print(f"begin: {begins[-1] if begins else 'MISSING'}")
        print(f"end: {'ok' if ends else 'MISSING'}")
        print(f"entries: {len(entries)}")
        report_table(entries)
        if waterfall:
            report_waterfall(entries)
        for l in lines:
            if (SUMMARY.match(l)) and not entries:
                print(f"  {l}")  # summary-only file: echo device lines
        if not begins or not ends:
            print("  WARN: incomplete report (missing BEGIN/END)")
            if check:
                ok = False
        if overflows:
            print("  WARN: table overflowed (first-seen kept)")
            if check:
                ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
