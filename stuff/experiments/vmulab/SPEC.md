# MKVL v1 — VMU save container spec (lab)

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
- Gibs/projectiles out (cosmetic). Trains reset to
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
| U1 base (base1-3, train) | 4 | 5962 B | 6784 B / 13 blk | 7808 B / 15 blk |
| U2 bunker (bunk1, ware1-2) | 3 | 5154 B | 6272 B / 12 blk | 7296 B / 14 blk |
| U3 jail (jail1-5, security) | 6 | 8235 B | 9344 B / 18 blk | 10368 B / 20 blk |
| U4 mines (mintro, mine1-4) | 5 | 6154 B | 7296 B / 14 blk | 8320 B / 16 blk |
| U5 factory (fact1-3) | 3 | 2984 B | 3712 B / 7 blk | 4736 B / 9 blk |
| U6 plant (power1-2, cool1, waste1-3) | 6 | 8725 B | 9856 B / 19 blk | 10880 B / 21 blk |
| U7 biggun | 1 | 588 B | 1664 B / 3 blk | 2688 B / 5 blk |
| U8 hangar (hangar1-2, lab, command, strike, space) | 6 | 9390 B | 10368 B / 20 blk | 11392 B / 22 blk |
| U9 city (city1-3) | 3 | 6689 B | 7808 B / 15 blk | 8832 B / 17 blk |
| U10 bosses (boss1-2) | 2 | 882 B | 1664 B / 3 blk | 2688 B / 5 blk |

Signed v1 ceiling: **typical ≤ 10 KB** (worst real unit U8: 10.1 KB
with 1 icon — at the edge; typical units sit at 4–8 KB). Upper bounds:
full mask + every monster alive.

## 2. Payload layout (all LE, explicit offsets)

```
 0  magic[4]      "MKVL"
 4  version u8    (= 1; older rejected loudly, never shipped)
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
..  moncount u16 + records (26 B v1 / 22 B v0):
      spawn_idx u16, cls u8, health u16, origin 3xf32, yaw f32,
      mflags u8, frame u16, skin u16 (frame/skin v1 only)
      bit0 mflags = aggro (enemy = player, immediate hunt via
      FoundTarget on apply); bit1 = corpse (health ignored, exact
      pose + death frame, no AI)
      spawner escape: spawn_idx = 0xFFFF, cls = type_id + 1 (§4 table)
..  entcount u16 + ceil(entcount/8) mask bytes
      bit i = lump entity i in alternate/consumed state (§3)
..  k2count u16 + 5 B records (kind u8=2, idx u16, health u16):
      damaged-not-destroyed walls/explosives
..  k5count u16 + 14 B records (kind u8=5, item u8, origin 3xf32):
      player-dropped items (typically 0 in SP; cap 32, a GOD-mode
      inventory shuffle parks 20+)
..  player: origin 3xf32 + pitch,yaw 2xf32 + pflags u8 (21 B)
      bit0 = onground; bit1 = exact-respawn; testing cheats:
      bit2 ducked, bit3 god, bit4 notarget, bit5 powerarmor,
      bit6 noclip (zero size cost)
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

Sizes: `VMU_BASE_SIZE` = 79, `VMU_MONREC_SIZE` = 26,
`VMU_K2REC_SIZE` = 5, `VMU_K5REC_SIZE` = 14, `VMU_K6REC_SIZE` = 22,
`VMU_K7REC_SIZE` = 16, `VMU_K10REC_SIZE` = 4, `VMU_K11REC_SIZE` = 67,
`VMU_K12REC_SIZE` = 38, `VMU_K13REC_SIZE` = 44,
`VMU_K14REC_SIZE` = 10, `VMU_K15REC_SIZE` = 5,
`VMU_K16REC_SIZE` = 5, `VMU_K17REC_SIZE` = 15,
`VMU_K18REC_SIZE` = 10, `VMU_K19REC_SIZE` = 34,
`VMU_K20REC_SIZE` = 8, `VMU_K21REC_SIZE` = 12,
`VMU_PLAYER_SIZE` = 21.
`VMU_MAX_PAYLOAD` = 8192 (raised from 4096: the security supertank
event peaks near 4 KB with a full k9 alone costing 16x198 B; worst
measured then ~4.5 KB, worst synthetic (81 mons + full k9) ~6.2 KB).
Table caps (all sized from a static sweep of the 39 maps — absolute
upper bounds, not tuning): mons 320 (max 81), k2 24 (max 17),
k5 48 (max 32 monster-dropped + player tosses), k6 48 (max 40),
k8 32 (max 11, jail1 killtarget-freed lasers; max 3 in normal
play before that), k10 512 (max 259 before lights; 466 static upper
bound with targeted switchable lights in space), k11 48 (max 31),
k12 96 (security keeps ~60 simple delayed uses live in its laser
relay loops), k13 16 active viper bombs, k14 16 clocks, k15 64
target_character frames, k16 16 killboxes, k17 32 lightramps,
k18 64 animated props, k19 8 commander bodies, k20 96 pending
target_explosions, k21 32 active earthquakes. k7 (8) falls back to the
mask bit instead of failing; k9 (16) and k12 (96) truncate
(transient delays) instead of failing; everything else aborts the
build loudly with the table name (`VMU build abort`).
Tail after the player: caps (`6x u16`, tolerant: absent in old saves →
defaults) + stats (`found_secrets u16` + `found_goals u16`, tolerant:
absent → 0, keep the fresh counts) + k6 (`u16` count + `k6`
records, tolerant: absent → 0) + k7 (`u16` count + `k7`
records, tolerant: absent → 0) + kills (`u16 level.killed_monsters`,
tolerant: absent → keep the fresh count like the rest) + k8
(`u16` count + `k8` records [`kind u8` = 8 + `spawn_idx u16`],
tolerant: absent → 0) + k9 (`u16` count + `k9` DelayedUse records,
tolerant: absent → 0) + k10 (`u16` count + `k10` toggle records
[`kind u8` = 10 + `spawn_idx u16` + `state u8`], tolerant:
absent → 0) + k11 (`u16` count + `k11` light-style records
[`kind u8` = 11 + `style u8` + `len u8` + 64 B NUL-padded text],
tolerant: absent → 0) + k12 (`u16` count + compact `k12` delayed-use
records [`kind u8` = 12 + `act u8` + `target[32]` + `waitleft f32`],
tolerant: absent → 0) + k13 (active viper bombs: `kind u8` = 13 +
`act u8` + `idx u16` + `origin[3]` + `velocity[3]` + `dir[3]` +
`phase f32`, tolerant: absent → 0) + k14 (`func_clock`: `kind u8`
= 14 + `idx u16` + `flags u8` + `health u16` + `waitleft f32`,
tolerant: absent → 0) + k15 (`target_character` frames: `kind u8`
= 15 + `idx u16` + `frame u16`, tolerant: absent → 0) + k16
(`func_killbox` count: `kind u8` = 16 + `idx u16` + `count i16`,
tolerant: absent → 0) + k17 (`target_lightramp`: `kind u8` = 17 +
`idx u16` + `movedir[3] f32`, tolerant: absent → 0) + k18 (animated
props: `kind u8` = 18 + `idx u16` + `flags u8` + `frame u16` +
`waitleft f32`, tolerant: absent → 0) + k19
(`monster_commander_body`: `kind u8` = 19 + `idx u16` + `flags u8` +
`frame u16` + `origin[3]` + `velocity[3]` + `waitleft f32`, tolerant:
absent → 0) + k20 (pending `target_explosion`: `kind u8` = 20 +
`idx u16` + `act u8` + `waitleft f32`, tolerant: absent → 0) + k21
(active `target_earthquake`: `kind u8` = 21 + `idx u16` + `act u8` +
`waitleft f32` + `midleft f32`, tolerant: absent → 0).
Totals are recomputed by the fresh
spawn; only the found counts persist.

## 3. Mask semantics (bit i ↔ lump entity i, stable order)

Build: for each edict of a listed class with non-spawn state → 1.
Restore: `switch (lump classname at i)`:

- `func_door/rotating/plat` in alternate → snap to the
  alternate end (open/end side; untargeted plats rest at end).
  Doors: open end = TOP + portal open + auto-close
  relaunched like `door_hit_top` (killing the think would freeze an
  auto-close door open forever); closed end = BOTTOM + portal closed.
  Mid-travel movers (state UP/DOWN at save) take a k7 record
  (`spawn_idx u16` + `dest u8`, 1 = end side + exact `origin[3]`,
  `s.angles` for rotating): the apply puts them back on the saved
  spot and resumes the same leg via `Move_Calc`/`AngleMove_Calc`
  (PC-like), so a half-open door neither snaps nor reopens.
  Backtrack entries leave lifts at rest instead (`VMU_IsLift`:
  `func_plat*` or vertical `func_door` with a `blocked` callback,
  except `wait -1` stay-open gates and `func_water` which persist;
  k7 + mask skipped on
  world-only): entries are authored expecting them there, and
  resuming mid-shaft strands the player. Explicit loads keep k7.
  `func_water` (renamed `func_door`, no `blocked` callback) is a
  liquid volume, not a lift or passage door: wait != -1 waters
  (base3 t22, fact2 t275, fact3 t7/t8) keep their state on
  backtrack.
  Doors already at an end keep the old rule: displaced-from-rest
  sets the bit (snap + relaunch), moving back toward rest sets no
  bit (fresh already matches). Unmarked plain/rotating doors are
  forced to rest anyway (`snap_rest`: the 2 settle frames before
  PostSpawn already simulated the fresh map and a spawn touch —
  e.g. a monster born overlapping the trigger field, like base1
  lump 250's soldier — may have set a shut door moving).
  START_OPEN doors rest open, so
  their home-bound direction is inverted (`spawnflags & 1` is
  already recorded per lump). Secrets keep the mask path (their
  5-step cycle always completes to open).
  Plats: TOP = up end, BOTTOM = down end; untargeted loopers resume
  their cycle (`plat_go_up/down` in 3 s like the hit funcs). Targeted
  plats snapped down resume upward like `plat_hit_bottom` unless
  they hold there (`wait -1`); a killed think would freeze a
  wait-and-return lift down forever (ware2 elevators rest UP). No
  anti-trap freeze: a relaunch that would hit the exactly-placed
  player is resolved the vanilla way (`door_blocked`/`plat_blocked`
  damage + reverse instead of telefragging or trapping; `KillBox`
  only runs before the player is placed, so it can never hit them).
  Exact placement inside a snapped brush is walked straight up until free
  (`KillBox` only clears edicts, never brushes).
- `func_train` engaged (target corner latched) → k6 record
  (`spawn_idx u16` + `flags u8`, bit0 = waiting, bit1 = stopped +
  `corner u16`, lump of the target `path_corner` + `origin[3]` +
  `waitleft f32`, remaining dwell): resume toward that corner
  (`Move_Calc` mirrors `train_next`; waiting re-arms `train_next`
  after the remaining dwell; stopped stays put). Stopped = engaged
  with nothing scheduled (one-shot run over at a wait -1 corner:
  stale `Move_Begin/Final` think, `nextthink` 0). The old test keyed
  on the `START_ON` flag, which `train_next` sets on the first leg,
  so a finished train never qualified and re-ran as rolling on load
  (the mine4 drill train fell again). Never-engaged
  trains carry nothing (fresh spawns wait the same); missing
  (killtarget-freed) ones free their fresh copy via mask bit.
  `misc_viper` flybys and `misc_strogg_ship` (base1) ride the same
  k6 once used (their use swaps in `train_use` and they fly
  `path_corner`s like trains): dormant ones need nothing, engaged
  ones resume, killtarget-freed ones (e.g. strike t146 cut by its
  relay) free their fresh copy via mask. The apply unhides them
  (`SVF_NOCLIENT` off, `use` to `train_use`) since fresh spawns
  dormant. `misc_viper_bomb`
  (dropped bomb: use arms it, touch explodes via `BossExplode`-style
  `BecomeExplosion2` which frees it) → bit = missing (exploded),
  apply frees.
- `func_object` rock (e.g. mine4 *60 above the tank: `dmg 9999`,
  rests on the ceiling doors, then crushes): `VMUCLS_NONE` never
  recorded it, so every load respawned it at the ceiling and it
  fell again. Now a k6 record with `flags` bit2 + `corner 0xFFFF`
  (static placement, no corner): the apply parks it at the saved
  origin (`MOVETYPE_TOSS`, velocity cleared, `touch =
  func_object_touch`). Untriggered trigger-spawns carry nothing;
  missing (killtarget-freed) ones free their fresh copy via mask.
- Backtrack re-entry (world-only, no pending): the player is
  placed by `PutClientInServer` at the entry spot
  (`game.spawnpoint` from the `map$spot`), i.e. vanilla transition
  placement. (The PostSpawn shell would otherwise short-circuit
  `ClientBegin` and leave the player at the shell origin.) World
  comes from the stash; `AUTO` still refreshes (now with a real
  player position).
- `func_button` pressed at save → bit: restore depressed (`pos2`,
  TOP + return relaunch, `wait -1` holds with no think). A spent
  one-shot secret behind it can't be re-earned after load; a
  missing (killtarget-freed) button (train `trigbut`) rides k8 and
  the apply frees its fresh copy (the bit means pressed, not gone).
  Untouched
  buttons need nothing (fresh spawns out). A button caught
  mid-press/return (state UP/DOWN) takes a k7 record instead and
  finishes the stroke after load.
- Destroyed `func_wall/explosive`, fired `trigger_once/counter`
  (live with `think == G_FreeEdict` counts as fired: the free is
  already scheduled — closes the 1-frame save/load race;
  `trigger_key` never frees itself, so live with `use == NULL`
  counts as fired, e.g. the base3 t138 key door), fired
  `target_crosslevel_target/trigger` (one-shot entry logic: freed
  after firing, so missing counts as fired; without the bit every
  load would re-run the entry wake and resurrect gibbed
  trigger-spawns, e.g. the base2 t77 flyers),
  fired `target_secret` (frees itself on fire, so missing counts
  as fired; without the bit every load resurrects it live and a
  stale trigger re-fire double-counts, e.g. waste3 t117 at 5/4),
  counts as fired, e.g. the base3 t138 key door),
  picked-up `item/weapon/ammo/key` → `G_FreeEdict`. A live wall
  with `think == barrel_explode` counts as destroyed too (fuse
  lit via `barrel_delay`, blows in 0.2 s; benign persistent thinks
  like `M_droptofloor` on resting barrels or `turret_breach_think`
  never count).
- Damaged-not-destroyed walls → k2 with exact health, compared
  against SPAWN health (exploboxes never set `max_health`). A lit
  fuse (`think == barrel_explode`) can't be unfired. Trigger-spawned walls
  (`spawnflags & 1`, not `START_ON`)
  that are missing were never triggered — no bit (fresh copies lack
  them too); if solid at save they get a bit and the apply respawns
  them instead of freeing. `START_ON` `func_wall`s toggled OFF at
  save get a bit too and the apply restores OFF (`SOLID_NOT` +
  `NOCLIENT`, `TOGGLE` keeps `use`, one-shots clear it); a solid
  `START_ON` wall with cleared `use` marks as well (only a previous
  apply could have cleared it: pre-v10 damage, repaired to OFF).
  Without the bit every load resurrects the field (jail3 t72);
  without the restore the apply freed the wall and severed the
  door↔wall linkage. This needs the low 3 spawnflag bits recorded
  per lump (impl v10: `SP_func_wall` forces `TRIGGER_SPAWN` on every
  non-plain wall, so bit 0 alone can't tell them apart) and bumps
  the payload to MKVL v2: old payloads are rejected as version
  mismatch, never half-applied.
- `target_laser` toggled on/off → mask bit (differs from spawn);
  killtarget-freed lasers (boss1 t168/t169/ge1/ge2/la1, jail1
  t35/t36/t37/t119, mine3 t8/t9) ride k8 and the apply frees the
  fresh copy. The mask bit can't mean both: applying it to an
  absent laser toggled the fresh copy (turning jail1/mine3's
  spawn-OFF lasers ON right after they were disabled).
- `func_water` is renamed `func_door` by `SP_func_water` (see DOOR
  rules) and is excluded from B3/lift via its missing `blocked`
  callback. Water `wait != -1` (base3 t22, fact2 t275, fact3
  t7/t8) persists on backtrack instead of resetting as a lift.
- Relays, `target_*` NONE, water → no action beyond the rules
  above (stateless or derived: `crosslevel_target` follows
  `serverflags`). `point_combat` killed via pathtarget → mask bit,
  apply frees. Exceptions (killed infrastructure that never
  unspawns itself):
  a `func_timer` missing live was `killtarget`-freed
  (e.g. the mine1 t162 ambience timer stopped by the t77 button),
  and a missing `trigger_hurt` was `killtarget`-freed too
  (e.g. the mine1 kp1 acid damage drained by ventilation) → bit,
  and the apply frees the fresh copy instead of resurrecting it
  (running / dealing invisible damage over a drained pool).
- `trigger_multiple` armed (`TRIGGER_SPAWN` dormant at spawn, live
  and `SOLID_TRIGGER` at save) → k10 record (`state` 1); the apply
  re-arms it. Without the record every load disarms it with the
  armer already spent (bunk1 t165 elevator). Repeatables never
  free themselves, so live + dormant-at-spawn + solid can only
  mean armed. Missing (killtarget-freed, e.g. the train
  redkeygate/trig1 pair cut by their relays) → mask bit, the
  apply frees the fresh copy. The bit can't serve both: it already
  means gone, so a shared bit would re-arm a should-be-gone
  trigger (resurrected armed otherwise).
- `trigger_once` armed (`TRIGGERED` dormant at spawn, live and
  `SOLID_TRIGGER` at save) → same k10 record (`state` 1); the apply
  re-arms it. Its armer is typically a spent one-shot (crosslevel
  timers: city2 *87 bigredoor, city3 *86, power2 *22/*34/*35;
  trigger_key slots: city3 t163) that is absent after firing and
  whose fresh copy the mask pass frees, so without the record the
  trigger stays dormant forever (bigredoor never opens even with
  the Data Spinner). Fired (`think == G_FreeEdict`) still takes
  the mask bit and frees the fresh copy; a live unarmed trigger
  stays unarmed (its still-live armer fires again on load). Old
  payloads without the k10 record are repaired offline with
  `stuff/tools/python/vmu_repair.py` (no legacy heal path in the
  engine).
- Trigger-spawned items revealed but not picked up → k8 record
  (`spawn_idx`); the apply re-reveals (`Use_Item` mirror, one-shot
  `use` stays NULL). The mask bit can't express it: missing already
  means picked up. Without the record every load hides the item
  again with the relay already spent (ware2 power cubes).
  Killtarget-freed movers/buttons/lasers (doors/plats/spinners cut
  by relays: fact1 t23, biggun t76 x5, city2 trap_gun, power2 t359,
  strike podkill; train trigbut button; boss1/jail1/mine3 lasers)
  ride k8 too (`spawn_idx`; the apply frees the fresh copy): the
  mask bit already means moved/pressed/toggled and fresh always
  respawns the entity, so one bit can't say state vs free.
- One-shot `misc_blackhole` teleporter flashes (freed on first use)
  → bit = missing, apply frees (same fired-gone rule as TRIG1).
- Pending delayed uses (`G_UseTargets` with `delay`, `DelayedUse`
  edicts) → k9 records (`act u8`, nul-padded `target[32]` +
  `killtarget[32]` + `message[128]` + remaining `waitleft f32`);
  the apply respawns them with `Think_Delay` at now + remaining
  (player as activator when a client caused it, else world).
  Without them a save between press and fire swallows the toggle
  (e.g. the mine4 laser relays at +1/+10s: the laser would stay
  however it was at save time instead of completing the sequence).
  Over-long strings are skipped (best-effort transient, never fail
  the save); at most 16 ride along. Simple delayed uses with no
  killtarget and no message (target ≤31 chars) use compact k12
  records (cap 96) instead: security's intermittent laser relays
  (t181/t172/t130/t102 loops) keep up to ~60 pending simultaneously,
  and the 16-slot k9 table truncated them, desynchronizing or
  freezing the pulse patterns after backtrack/load. Complex k9 keeps
  priority; k12 overflows are ignored (never abort the build).
- Active `misc_viper_bomb` (strike): k13 record carries exact
  origin/velocity/MV dir and the prethink phase (`timestamp -
  level.time` clamped [-1,0]) plus actplayer; the apply re-arms the
  fresh copy (visible SOLID_BBOX, MOVETYPE_TOSS, prethink/touch,
  EF_ROCKET) instead of leaving it dormant. Missing/exploded still
  ride the mask and free the fresh copy.
- `func_clock` (biggun/fact3 countdowns): k14 carries current health
  (counter value), running phase (remaining time to next tick),
  actplayer and whether `use` is still available (bits 0/1/2);
  stopped clocks restore `nextthink=0`, running clocks resume the
  same phase. A clock with `think == G_FreeEdict` (finished
  one-shot, free already scheduled) or missing marks the mask and
  frees the fresh copy.
- `target_string` display: k15 records `target_character` `s.frame`
  per lump (biggun/fact3 countdown glyphs) and the apply restores
  them, so the visible countdown matches the restored clock value
  immediately (even before the next tick).
- `func_killbox` (biggun): k16 stores its int16 `count` (each use
  decrements it; 0 schedules free, maps without an explicit count
  go 0→-1 and persist). Scheduled-free or missing marks the mask and
  frees the fresh copy.
- `func_areaportal` opened by `use` (relay/explosive-toggled, never
  door-driven: doors set server state directly without touching
  `count`) → bit when open at save; the apply reopens it. Without
  the bit every load shuts it for good while its one-shot opener
  is already spent (cool1 t157 black window). Door-driven portals
  need nothing: the door snaps already drive them.
- Monsters → never bit by themselves (live ones go in records with
  pose + frame + pain skin; dead-but-present ones go as corpse records
  with exact pose + death frame + lying box, no AI). Exception:
  `monster_commander_body` (lab's Tank Commander decapitated body) is
  a decorative non-AI prop whose health/gib_health stay 0, so it is
  excluded from monster classification: fresh copy stays untouched on
  load (old saves' mask bits/records for it are ignored and heal).
  `monster_boss3_stand` (boss1's fake Makron: health 0, decorative
  prop freed by `Use_Boss3`) is excluded too and classified as
  TRIG1: present = fresh copy stays, freed = absent bit frees it.
  Also except dead
  BossExplode bosses (`monster_supertank`, `monster_boss2`,
  `monster_jorg`): their death move always ends with `BossExplode` →
  `ThrowHead`, which recycles the edict into the head gib and frees
  it, so no corpse ever remains live (security supertank: anim,
  explosions, gibs, then nothing). A dead one leaves no record and
  marks its lump gone-for-good (an absent one marks too: a dormant
  one is present, never absent); the apply frees the fresh copy even
  if still dormant (the cull keeps dormant copies, which would
  otherwise re-wake at full health). Pre-fix DEAD records for these
  classes (MIDDEATH or settled) free on load too, so old saves heal.
  Gibbed (health <= gib_health, same threshold the die funcs use)
  leave no record: vaporized, the cull keeps them gone. Mid-death corpses
  (death move still running at save: frame < lastframe of
  currentmove) complete the death synchronously on load instead
  of freezing mid-fall: run `die()` to pick the death move, snap
  to its end pose and run its endfunc (skipping the frame actions,
  so no per-load gib shower). A
  think-based replay is fragile (dormant spawns never establish
  `monster_think`, and anything that clears it freezes the corpse
  mid-anim — then every save re-captures MIDDEATH and every load
  replays forever). Settled corpses keep think NULL and stay put;
  `die()` never fires deathtarget (only `Killed()` does), so this
  is safe for endboss-style monsters too.
  Gibbed/freed ones stay culled (gone). `entcount` ≠ lump → reject.
  Lying bbox like the `*_dead` endfuncs (`maxs[2] = mins[2] + 16`,
  TOSS to settle); a tall standing box would absorb shots that
  visually miss. Gibbed/freed ones stay culled (gone).
  Aggro restores via `FoundTarget` (hunt/run/sight), not by just
  setting `enemy`: a set enemy with a fresh stand move never re-engages
  (`ai_stand` without `AI_STAND_GROUND` only calls `FindTarget`,
  which returns true without hunting when the enemy is already set).
  Trigger-spawned (dormant) fresh copies with a record are promoted
  with the vanilla wake delta (`SOLID_BBOX`/`STEP`, clear `NOCLIENT`,
  `use = monster_use`, `monster_start_go` for think/move): a record
  exists iff awake at save, so the still-dormant stay dormant.
  Without it the restored monster keeps `NOCLIENT`+`NONE` forever
  (invisible; `MIDDEATH` replays freeze) and only a crosslevel re-wake
  would accidentally fix it. Corpses inherit the promotion (visible).
  Explicit loads set `serverflags` via `PreSpawn` AFTER `SV_InitGame`:
  the restart zeroes the game struct, before it the flags never
  reached the spawn and crosslevels never fired.
- Consumed trigger-spawns (woken live, then gibbed: no corpse record,
  no live edict) → bit = gone-for-good. The wake runs through
  `monster_triggered_spawn_use`, which marks a per-lump woken bit
  (cleared per map): absent + woken means consumed, absent without it
  means the fresh copy waits dormant as usual. Without the bit every
  load respawns the consumed spawn dormant into a still-armed trigger
  zone and the next touch re-fires the whole sequence (city1 hovers
  farmed the kill counter this way: 72 vs 66 countable). The apply
  frees the fresh copy on the bit instead of leaving it dormant.
  Refined: a gibbed husk is still live (seen), so the absentee rule
  never runs for it — the build sets the bit directly on a gibbed-live
  monster (the cull only covers awake fresh copies). And the apply
  re-stamps `woken` when freeing on the bit (it is cleared per map),
  or the next save loses the mask and the following load resurrects.
- `target_laser` → bit = state differs from spawn (switched off or
  `killtarget`-removed). Measured with `wiring.py`: 150 lasers in
  18 maps; 27 with one-shot upstream (city3 com3–com7,
  jail1 t35–t119, mine3 t8/t9, base3 t145) + 9 boss1 ones
  removed by killtarget. Without the bit, a field switched off by an
  event would restore switched on (blocker). Zero cost: the mask is
  already fixed-size.
- `func_rotating` spinners → bit = spinning state differs from spawn
  (START_ON or not: angles wrap forever so position is meaningless,
  only on/off matters). The apply toggles once via `rotating_use`
  (fresh already spins/rests correctly, so unmarked need nothing).
  Without this the generic door snap zeroes the angles and parks a
  linear-door think on the spinner (the mine1 ventilation fans
  vanished that way).
- `func_door_secret` (renamed to `func_door` by its SP, runs on
  offsets from rest 0,0,0: `origin == pos1` never holds) → bit =
  `origin != 0` only, detected via `use == door_secret_use`.
  Without this an untouched secret reads as moved on every save.
  Restore completes the opening (`pos2`, portals open) and resumes
  the close timer (`door_secret_move4` + `wait`, `wait -1` holds);
  a generic snap would force portals open + replay sounds on an
  unmoved door seconds after load.
- `func_door/rotating` with START_OPEN (rest = open `pos1`) saved
  shut → snap shut with portals closed and no relaunch (vanilla
  stays shut until used); relaunching `door_go_down` there would
  reopen it by itself after `wait` seconds. B3 rescue: only for
  START_OPEN doors actually shut (marked) with no viable opener left
  (no live edict targeting it that can still fire — spent one-shots,
  corpses, dormant-without-armer and key slots without a live user
  don't count; in-flight thinks, shootable doors and untargeted doors
  keep the player or the motion as the opener): restore open via the
  rest snap (pos1). Shut + exhausted openers is a dead end no load
  can ever leave (city3 t145) and vanilla only avoids it because
  every visit spawns fresh. Ordinary (non-START_OPEN) doors rest
  shut, so a marked bit means the mask pass restored them open; B3
  must NOT touch them (rest snap would close them again — power2's
  reactor cylinder *97 is a wait -1 named door opened by a spent
  one-shot chain). B3 also skips entities without a `blocked`
  callback: `func_water` is renamed `func_door` by `SP_func_water`
  but is a liquid volume, not a passage door. Its one-shot openers
  are spent by design and its moved pose is gameplay state (power2
  t175 acid raised by the waste3 crosslevel flag); snapping it back
  to rest (pos1) drains/hides the acid on VMU load/backtrack.
- Sleeping monsters (`SVF_NOCLIENT`, trigger-spawn) → no record and
  the cull spares them (on fresh they wait the same; deleting them
  would break the trigger).
- `misc_explobox` (144 barrels, 22 maps) → bit = destroyed
  (otherwise they respawn). `turret_breach` (brush `*N`) → bit = destroyed;
  `turret_base` (indestructible brush) → no action; `turret_driver`
  (point entity, spawns infantry) → monster records.
  `func_clock` ignored (cosmetic). Verified in the lumps:
  breach/base carry `model: *74/*75` (jail1), the driver has no model.
- `func_timer` on/off → k10 record (`kind` 10 + lump + `state`:
  running vs `START_ON` mismatch). A mask bit can't carry it (the
  bit already means gone, and the apply frees on it). The apply
  sets the state explicitly (running reschedules one period out,
  stopped parks `nextthink` 0): no toggle, so turning on never
  fires the targets immediately. Missing (killtarget-freed) keeps
  the old mask path (free the fresh copy). 383 timers, 272 START_ON.
- TOGGLE `trigger_hurt` on/off (lever-flipped, e.g. the fact1 t77
  lava field) → k10 record (`state` = live `SOLID_TRIGGER` vs
  `START_OFF` mismatch): fresh always spawns the spawn state (a
  parse-time `trigger_always` hits nothing, its targets spawn
  later), so without the record every load forces the spawn state
  (damage where the drained lava was, or silence where it burns).
  The apply sets `solid` + relinks (enabling also runs one
  immediate damage pass like `hurt_use`). Non-TOGGLE hurts never
  change (SP gives them no `use`); missing (killtarget-freed) keeps
  the mask path. 6 in 39 maps.
- Armed `trigger_multiple` (dormant at spawn, live + solid) → k10
  record (`state` 1, same reason: the mask bit means gone, see the
  §3 bullet). 203 in 39 maps.
- `trigger_counter` absolute remaining count → k10 record (`state` =
  count: spawn default is 2 unless the map sets `count`, max seen 4).
  Partial progress has no other record (fired ones keep the mask
  path); a fresh spawn always resets to the map default, so without
  it leaving with one input done and coming back with the other can
  never complete the counter (city2 t184 needs both keys).
- Rewritten light styles (`CS_LIGHTS+n` changed by `target_lightramp`
  runs or switchable-light toggles, e.g. the ware1 bank going dark
  on the first power cube) → k11 record (`kind` 11 + `style` +
  exact live string, NUL-padded to 64 B). Without it every load
  resets the lighting to the spawn defaults. A ramp caught
  mid-flight records its END char instead of the mid value: the
  one-shot upstream is spent and vanilla would only complete it,
  so freezing mid-way would leave the bank half-lit forever. A later
  manual toggle of a `light_use` light after a save/load may invert
  (the spawnflags START_OFF bit is not carried); re-firing a TOGGLE
  ramp replays leg-1 instead of the reversed leg-2 (movedir is spawn
  state on the fresh map). Settled ramps are exact. 10 lightramps
  in 5 maps + switchables.
- Looped `target_speaker` on/off → k10 record (sounding vs
  looped-on mismatch; non-looped one-shots have no state). Apply
  sets `s.sound` directly. Missing (killtarget-freed, e.g. the
  mine4 drill cut by the rock relay) keeps the mask path. 3452
  looped-on, 191 looped-off, 474 one-shots.
- Switchable `light` → k10 record for its live START_OFF bit when it
  differs from spawn; the visible style string lives in k11. Apply
  restores the bit so the next `light_use` toggle has the right
  direction (without it the first toggle after load was inverted).
- `target_lightramp` → k17 stores `movedir[3]` (already swapped for
  TOGGLE when the ramp was mid-flight and k11 completed it to END).
  Apply parks `nextthink=0` and resets `enemy`, cancelling any
  trigger_always restart in the settle frames; k11 then restores the
  style. Fixes both ramp replay and TOGGLE leg inversion.
- Animated cosmetic props (`misc_satellite_dish`, `misc_banner`,
  `misc_eastertank/chick/chick2`) → k18 stores `s.frame`, active
  flag and remaining tick; apply restores the exact frame and resumes
  the matching think (or stops satellite dish after completion).
- `monster_commander_body` (lab) → k19 stores origin/velocity/frame
  and state bits (drop pending, anim running, MOVETYPE_TOSS) plus
  remaining tick; apply restores drop/fall/animation state; absent
  (freed) marks the mask and frees the fresh copy.
- Pending delayed `target_explosion` → k20 stores remaining delay and
  actplayer; apply reschedules `target_explosion_explode` (activator
  player or self), preserving delayed radius-damage/target chains.
  Missing/killtarget-freed still ride the generic target_* mask.
- Active `target_earthquake` → k21 stores remaining shake (`wait`)
  and next mid-loop retrigger (`delay`) plus actplayer; the restore
  helper reconstructs `last_move_time`, resumes the think timeline
  and restarts the matching start/mid sound segment. Missing/ended
  earthquakes need no state.
- `trigger_relay`, `target_spawner/explosion/...` (any `target_*`
  that stays `VMUCLS_NONE`: lasers/secrets/crosslevels keep their
  own rules) and killtarget-freed `light` banks (e.g. the lab t277
  style-34 bank cut by its t58 relay) → bit = missing
  (killtarget-freed; none of them unspawn themselves, so missing
  means removed), apply frees. Without it every load resurrects
  spent infrastructure and it can double-fire.

## 4. Canonical tables (stable order = stable IDs)

- `map_id` ↔ 39 SP maps (`base1`…`waste3`, no `q2dm*` nor bench).
  Unknown/custom → reject with message.
- `type_id` ↔ 26 monster classes (`monster_berserk`…`misc_insane`,
  plus `turret_driver` last: the missile-turret gunner is a real enemy,
  saved as a lump-bound record like any monster; it always gibs, so the
  apply unchains it from the breach when culled).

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

Proposed v1 scope (to confirm): manual slots SLOT0..SLOT7 + AUTO +
`MKQ2_SYS` (finished), commands `savevmu`/`loadvmu`/`vmu_check`/`vmu_dir`/`vmu_stat`/`vmu_audit`.
Browser-lite: [loadgame]/[savegame] wire the 8 slots as actions
(one save per file, no per-slot menu state); "refresh list" shows the
per-file summary (skill/maps/cur) + free blocks, the BIOS tells saves
apart by per-slot descs. `vmu_dir` stays as the console alias. The card is picked with
`vmu_port` (same A1..D2 set in the menus, default A1, archived):
each VMU holds its own AUTO + slots.
Overwriting a slot reuses its own blocks in the free-space check.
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
  Every spawn path clears the slot (`G_InitEdict` is the choke
  point: gibs/debris/noise bypass `G_Spawn` via
  `G_SpawnOptional`, and a stale lump would fake a freed entity
  as present and clear its mask bit on the next save).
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
