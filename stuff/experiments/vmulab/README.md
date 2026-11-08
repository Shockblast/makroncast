# vmulab — VMU save test bench (MKVL format)

Standalone mini-project, separate from makroncast, to design and tune
the Dreamcast VMU save format **before reintegrating it into the engine**.

Born from the reverted VMU stack (parts 1–21, `ba3bd400`: freeze on
the security boss, first bad = part 1; full work preserved in the
`respaldo/2026_10_31` branch for dissection). House rule: nothing in
this lab enters `src/` until the format fits the budget, passes
`verify` + real census, and runs on HW without regressions.

## Pieces

| File | Role | Dependencies |
|---|---|---|
| `SPEC.md` | MKVL v0 container spec + 10 KB budget | — |
| `vmusave.h` / `vmusave.c` | **codec; the one that enters `src/`** | libc only |
| `verify.c` | CLI: build→parse→memcmp roundtrip + blocks + VMS simulator | vmusave.c, sim_vmu.c |
| `sim_vmu.h` / `sim_vmu.c` | **KOS VMS container simulator** (pack/unpack/CRC/names, mirror of `vmu_pkg.c`) | libc only |
| `sim_world.h` / `sim_world.c` | **PC save+load simulator**: playable world, build/apply/diff, transition stash (return to previous map) | libc only |
| `simworld.c` | CLI: full skirmish + backtrack + MKLU unit (exits 0 if diff 0) | sim_world.c, vmusave.c |
| `wiring.py` | wiring check: what activates each `target_laser` (source of the HW checklist, never duplicated) | python3 |
| `dump.py` | inspects a real `MKQ2U` against its `.bsp` (pers, records, bits with classname) | python3 |
| `analyze_classic.py` | census: `.bsp` (ents/monsters) + classic `.sav` → block projection | python3 |
| `Makefile` | `all` / `smoke` / `clean` | gcc, python3 |

## Usage

```
make                  # verify + simworld
./verify              # roundtrip + block table (0 = OK, budget met)
./simworld            # PC save+load: skirmish + backtrack + unit (0 = diff 0)
python3 analyze_classic.py gamedata/assets/maps [save/dir]
python3 wiring.py gamedata/assets/maps   # laser wiring (HW checklist)
make smoke            # verify + simworld + real census of the 53 .bsp files
```

## Budget (SPEC §1)

- VMU = 200 512 B blocks. VMS container = 128 B header + 512 B
  icon + payload rounded up to 512.
- v0 goal: **typical unit-save (3 maps) ≤ 10 KB total (~20 blocks)**,
  worst case (5 maps, jail) ≤ 12 KB (~24 blocks). Single map: 2–7 blocks.
- The classic save (~1.4 MB/map, 48–79 gzipped blocks) is discarded by
  measurement, not by opinion: `analyze_classic.py` re-measures it.

## Status (2026-11-08)

- l0 spec: done (`SPEC.md` v0, checked against the reference KOS).
- l1 codec: build/parse + Fletcher-16 + CRC-16/CCITT seed 0 + VMS blocks.
- l2 verify: synthetic base1/city3/jail5 profiles + budget + corrupt.
- l3 real census: `analyze_classic.py` (per map and per unit, `*`
  cuts derived from the lumps) + `wiring.py` (150 lasers).
- l4 PC save+load simulator (`sim_world` + `simworld`): full
  skirmish, backtrack with stash (return to previous map), MKLU unit.
- Signed off: 1-frame icon in a separate file; v1 ceiling ≤ 10 KB typical;
  proposed v1 scope (slots+AUTO+SYS, no browser).
- Pending: capture harness playing on PC (real k2/k5/onground);
  `turret_driver` decided by playing.

## Lab rules (from the previous session, do not repeat)

- Explicit LE with cursors, never dereference structs (UB on SH-4).
- The container CRC-16 is computed **with its field zeroed** (KOS style).
- No zlib, no mandatory heap, no touching `src/` or `mkdc`.
