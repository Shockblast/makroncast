#!/usr/bin/env python3
"""vmulab — wiring check: what activates each target_laser?

For each SP .bsp, list every target_laser with its activation chain
backwards (who triggers it, and who triggers that, ...).
Flag RISK when the chain goes through a one-shot (trigger_once,
trigger_counter): on restore, the already-fired trigger does not refire
and the laser returns to its spawn state.

Uso:
    python3 wiring.py <dir-maps-bsp> [--laser-only|--all]
"""

import os
import re
import struct
import sys

ONESHOT = {"trigger_once", "trigger_counter"}
# Player-activatable at any time (refireable root).
REFIRE_ROOT = {"func_button", "trigger_multiple", "func_door",
               "func_door_rotating", "func_train", "func_plat"}
LASER_FLAGS = {1: "START_ON", 2: "RED", 4: "GREEN", 8: "BLUE",
               16: "YELLOW", 32: "ORANGE", 64: "FAT"}


def parse_lump(path):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 8 or data[:4] != b"IBSP":
        return []
    (ofs, ln) = struct.unpack_from("<ii", data, 8)
    lump = data[ofs:ofs + ln].decode("ascii", "ignore")
    ents = []
    for m in re.finditer(r"\{[^{}]*\}", lump):
        d = dict(re.findall(r"\"([^\"]+)\"\s+\"([^\"]*)\"", m.group(0)))
        if "classname" in d:
            ents.append(d)
    return ents


def laser_flags(e):
    try:
        sf = int(e.get("spawnflags", "0"))
    except ValueError:
        return "?"
    on = [v for b, v in LASER_FLAGS.items() if sf & b]
    return "|".join(on) if on else "off@spawn"


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    mapdir = sys.argv[1]
    laser_only = "--all" not in sys.argv

    nrisk = nlas = 0
    for fn in sorted(os.listdir(mapdir)):
        if not fn.endswith(".bsp") or fn.startswith(("bench", "q2dm")):
            continue
        ents = parse_lump(os.path.join(mapdir, fn))
        byname = {}
        for e in ents:
            byname.setdefault(e.get("targetname", ""), []).append(e)
        lasers = [e for e in ents if e.get("classname") == "target_laser"]
        if laser_only and not lasers:
            continue
        print(f"== {fn[:-4]}: {len(lasers)} laser(s)")
        for L in lasers:
            nlas += 1
            tn = L.get("targetname", "")
            # Who activates me (one or several edges).
            srcs = [e for e in ents if e.get("target", "") == tn and tn]
            # Does anyone delete me? (killtarget)
            kills = [e.get("classname", "?") for e in ents
                     if e.get("killtarget", "") == tn and tn]
            # Walk backwards: any one-shot?
            chain, seen, stack = [], set(), list(srcs)
            risky, roots = [], []
            while stack:
                e = stack.pop()
                c = e.get("classname", "?")
                t = (c, e.get("targetname", ""))
                if t in seen:
                    continue
                seen.add(t)
                chain.append(c)
                if c in ONESHOT:
                    risky.append(c)
                if c in REFIRE_ROOT or not e.get("targetname"):
                    roots.append(c)
                else:
                    stack.extend(x for x in ents
                                 if x.get("target", "") == e.get("targetname"))
            tag = "RIESGO" if risky else ("SIN-CABLE" if not srcs else "ok")
            if risky:
                nrisk += 1
            print(f"  [{tag:9}] '{tn}' {laser_flags(L)} <- "
                  f"{[e.get('classname') for e in srcs] or ['(nadie)']}"
                  + (f" via {chain[1:]!r}" if len(chain) > 1 else "")
                  + (f" KILLBY={kills}" if kills else ""))
    print(f"-- {nlas} lasers, {nrisk} with one-shot upstream")
    return 0


if __name__ == "__main__":
    sys.exit(main())
