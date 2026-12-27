#!/usr/bin/env python3
"""
monster_census.py -- per-map monster entity census for Makroncast.

Reads campaign .mcbsp containers (MCB1, sec 12 entity lump), groups the
monster classnames onto the model they actually load (soldier variants,
beta aliases, boss3 rider/jorg, etc.), and reports:

  - per-map monster counts,
  - campaign-wide appearances (entities and maps) per model,
  - model disk size from the cooked asset tree.

Priority is by total entity appearances across the campaign, matching the
question "which monster models should be pinned/preloaded first?".

Usage:
  monster_census.py [--maps DIR] [--base DIR] [--order maps.lst]
                    [--all] [--json PATH]

Defaults assume:
  maps  = gamedata/quake2/baseq2/maps
  base  = gamedata/quake2/baseq2
  order = <base>/maps.lst
Stdlib only; reuses mapbudget.py's MCBSP reader and model_info().
"""

import argparse
import json
import os
import re
import sys
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mapbudget as mb  # noqa: E402

# classname -> model actually passed to SV_ModelIndex() by the game code.
# Verified against src/game/monster/*, src/game/g_misc.c and g_turret.c.
CLASS_TO_MODEL = {
    "monster_berserk": "models/monsters/berserk/tris.md2",
    "monster_boss2": "models/monsters/boss2/tris.md2",
    "monster_boss3_stand": "models/monsters/boss3/rider/tris.md2",
    "monster_brain": "models/monsters/brain/tris.md2",
    "monster_chick": "models/monsters/bitch/tris.md2",
    "monster_commander_body": "models/monsters/commandr/tris.md2",
    "monster_flipper": "models/monsters/flipper/tris.md2",
    "monster_floater": "models/monsters/float/tris.md2",
    "monster_flyer": "models/monsters/flyer/tris.md2",
    "monster_gladiator": "models/monsters/gladiatr/tris.md2",
    "monster_gunner": "models/monsters/gunner/tris.md2",
    "monster_hover": "models/monsters/hover/tris.md2",
    "monster_infantry": "models/monsters/infantry/tris.md2",
    "monster_jorg": "models/monsters/boss3/jorg/tris.md2",
    "monster_makron": "models/monsters/boss3/rider/tris.md2",
    "monster_medic": "models/monsters/medic/tris.md2",
    "monster_mutant": "models/monsters/mutant/tris.md2",
    "monster_parasite": "models/monsters/parasite/tris.md2",
    "monster_soldier": "models/monsters/soldier/tris.md2",
    "monster_soldier_light": "models/monsters/soldier/tris.md2",
    "monster_soldier_ss": "models/monsters/soldier/tris.md2",
    "monster_supertank": "models/monsters/boss1/tris.md2",
    "monster_tank": "models/monsters/tank/tris.md2",
    "monster_tank_commander": "models/monsters/tank/tris.md2",
    "misc_insane": "models/monsters/insane/tris.md2",
    "misc_deadsoldier": "models/deadbods/dude/tris.md2",
    "misc_eastertank": "models/monsters/tank/tris.md2",
    "misc_easterchick": "models/monsters/bitch/tris.md2",
    "misc_easterchick2": "models/monsters/bitch/tris.md2",
    "turret_driver": "models/monsters/infantry/tris.md2",
}

# Not active AI enemies; shown separately so they do not skew monster ranking.
NON_AI = {
    "misc_deadsoldier", "monster_commander_body",
    "misc_eastertank", "misc_easterchick", "misc_easterchick2",
}


def model_label(ref):
    if ref.startswith("models/monsters/"):
        return ref[len("models/monsters/"):].split("/tris.md2")[0]
    if ref.startswith("models/"):
        return ref[len("models/"):].split("/tris.md2")[0]
    return ref


def parse_entities(blob):
    text = blob.decode("latin-1", "replace")
    ents = []
    for m in re.finditer(r"\{([^{}]*)\}", text):
        pairs = dict(mb.PAIR.findall(m.group(1)))
        if pairs.get("classname"):
            ents.append(pairs)
    return ents


def read_campaign_order(order_path, available):
    order = []
    if order_path and os.path.exists(order_path):
        with open(order_path, encoding="latin-1") as f:
            for line in f:
                line = line.strip()
                if line and not line.startswith("#"):
                    order.append(line.split()[0])
    if not order:
        order = sorted(available)
    return [m for m in order if m in available]


def scan_map(path):
    data, secs = mb.read_mcbsp(path)
    blob = mb.section_blob(data, secs, mb.SEC_ENTSTRING)
    ents = parse_entities(blob)
    classes = Counter(e.get("classname", "") for e in ents)
    by_model = Counter()
    by_class = Counter()
    unmapped = Counter()
    for cls, n in classes.items():
        if cls in CLASS_TO_MODEL:
            ref = CLASS_TO_MODEL[cls]
            by_model[model_label(ref)] += n
            by_class[(cls, ref)] += n
        elif cls.startswith(("monster_", "misc_easter", "turret_")):
            unmapped[cls] += n
    return by_model, by_class, unmapped


def kb(n):
    return n / 1024.0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[1].strip())
    ap.add_argument("--maps", default="gamedata/quake2/baseq2/maps")
    ap.add_argument("--base", default="gamedata/quake2/baseq2")
    ap.add_argument("--order", default=None,
                    help="maps.lst (default: <base>/maps.lst)")
    ap.add_argument("--all", action="store_true",
                    help="include non-campaign/bench maps in --maps")
    ap.add_argument("--json", default=None,
                    help="write raw scan results as JSON to this path")
    args = ap.parse_args()

    if not os.path.isdir(args.maps):
        ap.error("maps directory not found: %s" % args.maps)
    order_path = args.order or os.path.join(args.base, "maps.lst")

    available = {}
    for fn in os.listdir(args.maps):
        if fn.endswith(".mcbsp"):
            available[os.path.splitext(fn)[0]] = os.path.join(args.maps, fn)
    if args.all:
        names = sorted(available)
    else:
        names = read_campaign_order(order_path, available)

    maps = []
    all_models = set()
    all_classes = defaultdict(Counter)  # class -> map counts
    unmapped_all = Counter()

    for name in names:
        try:
            by_model, by_class, unmapped = scan_map(available[name])
        except Exception as e:  # noqa: BLE001
            print("# skip %s: %s" % (name, e), file=sys.stderr)
            continue
        maps.append({
            "map": name,
            "by_model": dict(by_model),
            "by_class": {cls: {"model": ref, "count": n}
                         for (cls, ref), n in by_class.items()},
            "unmapped": dict(unmapped),
        })
        all_models.update(by_model)
        for (cls, ref), n in by_class.items():
            all_classes[(cls, ref)][name] += n
        unmapped_all.update(unmapped)

    if not maps:
        print("No maps scanned.", file=sys.stderr)
        return 1

    # Per-model aggregate ranking. jorg spawns also precache rider via
    # MakronPrecache(); keep the direct entity counts as the primary key.
    model_rows = []
    for label in sorted(all_models):
        # resolve reference from whichever class maps to this label
        ref = None
        for cls, mref in CLASS_TO_MODEL.items():
            if model_label(mref) == label:
                ref = mref
                break
        size, nxyz = mb.model_info(args.base, ref) if ref else (None, None)
        counts = [(m["map"], m["by_model"].get(label, 0))
                  for m in maps if m["by_model"].get(label, 0)]
        total = sum(c for _, c in counts)
        maps_with = len(counts)
        max_map, max_n = max(counts, key=lambda t: (t[1], t[0])) if counts else ("", 0)
        variants = []
        for cls, mref in sorted(CLASS_TO_MODEL.items()):
            if model_label(mref) != label:
                continue
            c = sum(all_classes[(cls, mref)].values())
            if c:
                variants.append((cls, c))
        ai_only = not all(cls in NON_AI for cls, _ in variants)
        model_rows.append({
            "label": label,
            "ref": ref,
            "occurrences": total,
            "maps": maps_with,
            "max_map": max_map,
            "max_count": max_n,
            "size": size or 0,
            "nxyz": nxyz,
            "variants": variants,
            "ai": ai_only,
        })

    print("# monster census: %d maps (%s%s)" % (
        len(maps), "all in dir" if args.all else "maps.lst",
        ", order=%s" % order_path if not args.all else ""))
    print("# source: %s ; base: %s" % (args.maps, args.base))

    for title, rows in (
        ("ACTIVE MONSTER MODELS (ranked by total entity appearances)",
         [r for r in model_rows if r["ai"]]),
        ("NON-AI MONSTER/CORPSE MODELS", [r for r in model_rows if not r["ai"]]),
    ):
        print("\n## " + title)
        print("%-3s %-18s %6s %5s %5s %6s %9s %8s  %s" % (
            "#", "model", "occ", "maps", "max", "map", "model_KB", "MBxmaps", "class variants"))
        for i, r in enumerate(sorted(rows, key=lambda x: (-x["occurrences"], x["label"])), 1):
            variants = ", ".join("%s=%d" % (c.replace("monster_", ""), n)
                                 for c, n in sorted(r["variants"], key=lambda t: -t[1]))
            mbx = kb(r["size"]) * r["maps"] / 1024.0
            print("%-3d %-18s %6d %5d %5d %6s %9.1f %8.2f  %s" % (
                i, r["label"], r["occurrences"], r["maps"], r["max_count"],
                r["max_map"], kb(r["size"]), mbx, variants))

    print("\n## PER-MAP MONSTER COUNTS")
    print("%-10s %5s  %s" % ("map", "mons", "models (count)"))
    for m in maps:
        parts = []
        for label, n in sorted(m["by_model"].items(), key=lambda t: (-t[1], t[0])):
            if n:
                parts.append("%s:%d" % (label, n))
        print("%-10s %5d  %s" % (
            m["map"], sum(m["by_model"].values()), ", ".join(parts)))

    if unmapped_all:
        print("\n## UNMAPPED CLASSNAMES (not counted above)")
        for cls, n in unmapped_all.most_common():
            print("  %-24s %d" % (cls, n))

    if args.json:
        out = {
            "maps": maps,
            "models": model_rows,
            "unmapped": dict(unmapped_all),
        }
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(out, f, indent=2, sort_keys=True)
        print("\n# JSON written: %s" % args.json)

    return 0


if __name__ == "__main__":
    sys.exit(main())
