# MKVL v0 — VMU save container spec (lab)

Derived from `IA/PLAN-vmu-saves.md` (reverted in `ba3bd400`) and
`vmu.h` v2. Checked against the reference KOS
(`reference/KallistiOS`: `util/vmu_pkg.c`, `fs/fs_vmu.c`,
`fs/vmufs.c`, `net/net_crc.c`) — §8 records what changed in the design.

## 0. Frozen decisions for v0

- One VMU file = **one unit** (unit-save: header + one payload per
  visited map, cap 8; jail has 5).
- Own **MKVL v0** format (formerly MKV1): checkpoint, not snapshot.
  1 bit/entity + records only for what the bit cannot express (live
  monsters, half-damaged walls, player drops, player pose).
- No zlib. Own checksums: Fletcher-16 of the payload + CRC-16/CCITT
  of the container (with its field zeroed, like KOS — the
  2026-10-30 mismatch was our bug, not the card's).
- `serverflags` (`0xFF` mask) and `spawnpoint` (64 B) **are saved**
  (proven softlocks without them: `base3$base2a` vs `base3$train`).
- Name/controls/graphics stay out (they live in `config.cfg`).
- Corpses/gibs/projectiles out (cosmetic). Trains reset to
  start. Half-moved doors snap to the near end.

## 1. Budget: 10 KB

VMU block = 512 B. VMS container (`vmu_pkg_build` does NOT round:
`out = 128 + 512*icon_cnt + data_len`; rounding up to blocks is done
by `vmufs_write` with `__align_up`):

```
blocks(payload, icons) = ceil((128 + 512*icons + payload) / 512)
```

Icon: **1 frame (signed off)**. The 3-frame animated variant stays
parked and, if it ever returns, the art lives in a **separate file**
(cooked `.ico`, loaded at runtime), never compiled into the executable,
so it doesn't bloat it. With 1 frame:

| Case | Payload | Total VMS | Blocks |
|---|---|---|---|
| 1 typical map (base1) | ~0.7 KB | ~1.3 KB | 3 |
| 1 worst measured map (lab: 81 mons, 1629 ents) | ~2.2 KB | ~2.8 KB | 6 |
| typical unit (3 maps) | ~4 KB | ~4.7 KB | **~10** |
| worst measured unit (jail 1–5: 6652 B + header) | ~6.7 KB | ~7.8 KB | **~16** |

With 3-frame animated icon (+1024 B): add 2 blocks to each row.
Parked (see Icon above): if it returns, the art goes in a separate
file, never compiled into the executable.

Per unit (derived from the lumps, not by hand: `analyze_classic.py`
cuts where there is a `*` transition, which is where the engine wipes
the archived maps — `SV_GameMap_f`):

| Unit | Maps | Payload | VMS 1 icon | VMS 3 icons |
|---|---|---|---|---|
| U1 base (base1-3, train) | 4 | 5190 B | 6272 B / 12 blk | 7296 B / 14 blk |
| U2 bunker (bunk1, ware1-2) | 3 | 4482 B | 5248 B / 10 blk | 6272 B / 12 blk |
| U3 jail (jail1-5, security) | 6 | 7191 B | 8320 B / 16 blk | 9344 B / 18 blk |
| U4 mines (mintro, mine1-4) | 5 | 5386 B | 6272 B / 12 blk | 7296 B / 14 blk |
| U5 factory (fact1-3) | 3 | 2628 B | 3712 B / 7 blk | 4736 B / 9 blk |
| U6 plant (power1-2, cool1, waste1-3) | 6 | 7609 B | 8320 B / 16 blk | 9344 B / 18 blk |
| U7 biggun | 1 | 528 B | 1664 B / 3 blk | 2688 B / 5 blk |
| U8 hangar (hangar1-2, lab, command, strike, space) | 6 | 8182 B | 8832 B / 17 blk | 9856 B / 19 blk |
| U9 city (city1-3) | 3 | 5785 B | 6784 B / 13 blk | 7808 B / 15 blk |
| U10 bosses (boss1-2) | 2 | 810 B | 1664 B / 3 blk | 2688 B / 5 blk |

Signed v1 ceiling: **typical ≤ 10 KB** (better than expected; the worst
real unit is 8.8 KB with 1 icon). Upper bounds: full mask + every
monster alive.

## 2. Payload layout (all LE, explicit offsets)

```
 0  magic[4]      "MKVL"
 4  version u8    (= 0)
 5  fletcher u16  Fletcher-16 of bytes [7..len)
 7  skill u8      0-3
 8  map_id u8     index into the §4 table
 9  serverflags u8
10  health u8     clamp 1-255
11  max_health u8
12  weapon u8     item index, 0 = none
13  itemcount u16 number of inventory entries that follow
15  spawnpoint[64] (never truncate: >63 → reject)
79  inventory u16[itemcount]
..  moncount u16 + 22 B records:
      spawn_idx u16, cls u8, health u16, origin 3xf32, yaw f32, mflags u8
      bit0 mflags = aggro (enemy = player, immediate hunt)
      spawner escape: spawn_idx = 0xFFFF, cls = type_id + 1 (§4 table)
..  entcount u16 + ceil(entcount/8) mask bytes
      bit i = lump entity i in alternate/consumed state (§3)
..  k2count u16 + 5 B records (kind u8=2, idx u16, health u16):
      damaged-not-destroyed walls/explosives
..  k5count u16 + 14 B records (kind u8=5, item u8, origin 3xf32):
      player-dropped items (typically 0 in SP)
..  player: origin 3xf32 + pitch,yaw 2xf32 + pflags u8 (21 B)
..  caps: 6x u16 ammo caps (bullets/shells/rockets/grenades/
      cells/slugs, 12 B). Optional tail: missing in early v0
      saves → defaults `{200,100,50,50,200,50}` (InitClientPersistant).
      The parser tolerates the missing tail but rejects leftovers of
      any other size (extensibility without a version bump). Without
      caps, apply left `max_*` at 0 and the engine rejected every
      pickup (real bug caught playing on PC).
      bit0 = onground at save; bit1 = exact-respawn allowed
      (air/falling → fallback to the level entry, never a fatal fall)
```

Sizes: `VMU_BASE_SIZE` = 79, `VMU_MONREC_SIZE` = 22,
`VMU_K2REC_SIZE` = 5, `VMU_K5REC_SIZE` = 14, `VMU_PLAYER_SIZE` = 21.
`VMU_MAX_PAYLOAD` = 4096 (one map never exceeds it; worst measured ~2 KB).

## 3. Mask semantics (bit i ↔ lump entity i, stable order)

Build: for each edict of a listed class with non-spawn state → 1.
Restore: `switch (lump classname at i)`:

- `func_door/rotating/plat/train` in alternate → snap to open/extended/end.
- Destroyed `func_wall/explosive`, fired `trigger_once/counter`,
  picked-up `item/weapon/ammo/key` → `G_FreeEdict`.
- `func_button`, relays, `target_*`, timers, water, areaportals → no
  action (stateless or derived: portals follow doors,
  `crosslevel_target` follows `serverflags`).
- Monsters → never bit (they go in records). `entcount` ≠ lump → reject.
- `target_laser` → bit = state differs from spawn (switched off or
  `killtarget`-removed). Measured with `wiring.py`: 150 lasers in
  18 maps; 27 with one-shot upstream (city3 com3–com7,
  jail1 t35–t119, mine3 t8/t9, base3 t145) + 9 boss1 ones
  removed by killtarget. Without the bit, a field switched off by an
  event would restore switched on (blocker). Zero cost: the mask is
  already fixed-size.
- `func_rotating` with START_ON → no bit (self-animated; on a fresh
  map it keeps spinning on its own). Without this exception the snap
  would freeze it.
- Sleeping monsters (`SVF_NOCLIENT`, trigger-spawn) → no record and
  the cull spares them (on fresh they wait the same; deleting them
  would break the trigger).
- `misc_explobox` (144 barrels, 22 maps) → bit = destroyed
  (otherwise they respawn). `turret_breach` (brush `*N`) → bit = destroyed;
  `turret_base` (indestructible brush) → no action; `turret_driver`
  (point entity, spawns infantry) → monster records.
  `func_clock` ignored (cosmetic). Verified in the lumps:
  breach/base carry `model: *74/*75` (jail1), the driver has no model.

## 4. Canonical tables (stable order = stable IDs)

- `map_id` ↔ 39 SP maps (`base1`…`waste3`, no `q2dm*` nor bench).
  Unknown/custom → reject with message.
- `type_id` ↔ 25 monster classes (`monster_berserk`…`misc_insane`).

## 5. Unit-save (header + N payloads)

```
 0  magic[4] "MKLU", version u8, fletcher u16 [7..len)
 7  skill u8, serverflags u8, nmaps u8, curmap u8
11  map_ids[nmaps] u8
..  lens[nmaps] u16 + concatenated payloads
```

Cap 8 payloads. Load: the current map applies full (pers+pos if
exact-respawn), the rest stays as backtrack (world-only, spawn at
entry). Backtrack rule: `game.autosaved=1` when applying stash so
`ClientConnect` doesn't reset `pers`; fresh `map` sets it to 0.

## 6. Transport (implemented in src/, lab keeps the reference)

Proposed v1 scope (to confirm): manual slots + AUTO +
`MKQ2_SYS` (finished), commands `savevmu`/`loadvmu`/`vmu_check`.
No in-game browser (menu entries stay as placeholders);
the rest of the old stack returns by iteration. The bug that killed
the old stack (security freeze) rules: the minimal testable loop
first (build→pack→write→read→apply), the chrome later.

- Game: `G_BuildVMUSave` / `G_ApplyVMUSave` (never touches the VMU).
- Server: VMS + FS + commands `savevmu`/`loadvmu`/`vmu_check`.
- DC: read via `vmufs_read` + own parse (NO `fopen`: KOS skips the
  header but reports padded sizes). Icon from a separate file
  (never compiled into the executable). No VMU/blocks → message,
  never crash.
- Memory: payload and stash live in **zone** (`TAG_SAVEGAME`,
  `memory.h`, managed heap: 2.5 MB on 16MB DC, 8 MB on 32MB DC).
  The payload (~10 KB) is freed after writing; the unit stash
  (cap ~20 KB, 8 entries with evict-oldest) lives and dies with the
  level (create on transition, wipe on new game / unit wipe /
  unit-save load; non-fatal failures). Nothing on hunk or in
  StaticPool (512 KB, for persistents).
- Edict↔lump tracking: **static** arrays sized by
  `VMU_MAX_LUMP` (2048; worst map power2 = 1658), not on zone:
  on PC the per-level `Z_TagMalloc`+wipe+realloc corrupted the
  heap free-list (deterministic crash on the 2nd `gamemap`,
  caught by bisection; zero issues in BSS). Graceful:
  out-of-range indices are ignored with a warning.
- HW checklist: not duplicated here; the source is `wiring.py`
  (always the same version): city3 com3–com7, jail1 t35–119, boss1 arena,
  barrels (22 maps), turrets (jail1/strike).

## Lab exit criteria

1. `verify` + `simworld` green; worst synthetic (city3) ≤ 6 blocks.
2. `analyze_classic.py` over the 39 real `.bsp` files: all within budget.
3. Byte-identical roundtrip except CRC; differing `entcount` → reject.
4. Run on HW (flycast + formatted VMU, serial): blocks, `base3$train`,
   persisting open door, non-returning destroyed wall + `wiring.py`
   checklist (not duplicated: the script generates it).
5. Signed v1 ceiling: typical ≤ 10 KB (worst real unit: U8, 8.8 KB).

## 8. Notes against the reference KOS (2026-11-08)

Sources: `kernel/arch/dreamcast/util/vmu_pkg.c`,
`fs/fs_vmu.c`, `fs/vmufs.c`, `kernel/net/net_crc.c`,
`include/dc/vmu_pkg.h`, `include/dc/vmufs.h`.

- **CRC with seed 0.** `vmu_pkg_build`/`parse` call
  `net_crc16ccitt(buf, n, 0)` — the third parameter is the seed, and it is 0,
  not 0xFFFF. The lab copied the loop literally (`mkvl_crc16`); vector
  "123456789" → **0x31C3** (XModem). A CRC with FFFF init (0x29B1)
  would have failed against `vmu_pkg_parse` on HW — the lab would have
  caught it before touching `src/`, which is what it is for.
- **`vmu_pkg_build` does not round to 512.** `out_size = 128 +
  512*icon_cnt + data_len` exact; the `__align_up` to blocks is done by
  `vmufs_write`. The old formula `2 + ceil(payload/512)` truncated wrong
  (gave 2 blocks for 1088 B, which are 3); the correct one is §1.
- **Header = exactly 128 B** (`sizeof(vmu_hdr_t)`: 16+32+16+6+4+20+32;
  space-padded descs, zeroed app_id, `data_len` u32 = exact payload).
- **Read: `data_len` rules.** `vmu_open` parses the header and sets
  `fd->start` past it, but `filesize` is in blocks → `fread`/`ftell`
  see padding. Exactness only via header, as the plan already said.
- **512 B/frame icons, 4bpp + ARGB4444 palette** (`icon_cnt` ≥ 1;
  the old stack used 3 animated ones). `sim_vmu.c` parametrizes the count.
- **Names ≤ 12, UPPERCASE** (`VMU_FILENAME_SIZE`; `simvms_name_ok`).
- **Write only on close** (`vmu_write_close` → `vmufs_write` with
  `VMUFS_OVERWRITE`): each save rewrites the whole file, negligible
  wear at this size. No VMU/blocks → error, never crash.
