# sdlab — KOS + ramcast SD probe (Makroncast memory layout replica)

Minimal Dreamcast program that isolates one question: **with
Makroncast's exact 16 MB carve-out (StaticPool 512 KiB + ManagedHeap
2.5 MiB + HunkPool remainder + stack_margin), can a KOS app still
mount the SD card and read/write nested game files?** Born from the
HW-only train-load freeze (see `IA/PLAN-bss-optimization.md` §35–37):
PC and Flycast load train fine; real HW from SD freezes inside
`ED_ParseEdict` with no message. If the SD/FAT layer itself is the
problem (mount needs KOS heap that the carve-out left at ~80 KiB
headroom), this lab reproduces it without the game.

## What it does

1. Prints KOS sbrk headroom, then replicates Makroncast's
   `MEM_InitIslands` carve (pool 16 MiB, heap 2 MiB + 512 KiB,
   stack_margin = 64 KiB + 64 + 16 KiB) and prints headroom again.
2. Probes `opendir("/sd")` *before* mounting (was it left mounted by
   the loader?), then mounts via `sd_init_ex` (SCI, then SCIF) +
   `sd_blockdev_for_partition(0, …)` (whole-device fallback for
   unpartitioned cards) + `fs_fat_mount("/sd")` — the exact sequence
   `Metrics_WriteTextToSD` uses — printing every return code.
   (v1–v6 used `sd_blockdev_for_device`, start_block=0: on a
   partitioned card libkosfat then reads the MBR as the FAT boot
   sector, `bps=0`, and every mount returns -1 — see PLAN §47.)
3. Directory probes, shallow to nested: `/sd`, `/sd/quake2`,
   `/sd/quake2/baseq2`, `/sd/quake2/baseq2/pics`, `/sd/baseq2`,
   `/sd/baseq2/pics`.
4. Streamed FNV-1a reads (8 KiB chunks, bounded RAM):
   `conchars.pcx` and `train.mcbsp` under both layouts.
5. Write tests: the accumulated screen log as text to the first free
   `/sd/quake2/sdlabNN.log` (read back and byte-compared), and an
   8192-byte pattern to the first free `/sd/quake2/sdtestNN.bin`
   (`fs_fat_sync` + readback verify). Slots are scan-allocated, so
   runs never overwrite each other's outputs.
6. Final headroom. Screen stays up until reboot.

## Build

Inside the KOSAIO container (same toolchain as Makroncast):

```
podman exec KOSAIO bash -c 'source /opt/kosaio/scripts/common/env.sh && \
  source /opt/toolchains/dc/kos/environ.sh && \
  cd /opt/projects/makroncast/stuff/experiments/sdlab && make'
```

Produces `sdlab.bin` (plain binary for DreamShell SD loader) and
`sdlab.elf` (symbols, for reference).

## Variants

- `sdlab.bin` — faithful replica: 16 MiB pool, heap 2.5 MiB, Makroncast
  headroom (~80 KiB). This is the one that matters.
- `sdlab_big.bin` (`make big`) — same probe with the ramcast pool
  shrunk to 4 MiB (heap 1 MiB), leaving KOS >10 MiB of sbrk headroom.
  A/B pair: if the big variant mounts/reads/verifies cleanly while
  the replica fails, KOS heap starvation under the carve-out is the
  root cause; if both fail identically, headroom is exonerated.

## Run

Copy `sdlab.bin` to the SD (e.g. `/sd/quake2/sdlab.bin` next to the
game files), boot DreamShell from the SD and run the `.bin` from the
file manager. Every screen line is also accumulated and flushed to
the VMU (slots `SDLB00`…, same 128 B VMS packing as the game's
freeze reports) after the mount phases and at exit — dump the VMU
(e.g. DreamShell) and extract with
`python3 stuff/tools/python/vmu_extract.py <vmu image> SDLB00`
for the exact text; a photo of the screen works too.

## Expected values (host-side, this repo's files)

| File | Size | FNV-1a 32 |
|---|---:|---|
| `baseq2/pics/conchars.pcx` | 29768 | `6c90a255` |
| `baseq2/maps/train.mcbsp` | 2936560 | `2209b6ff` |

## Reading the results

- **Mount rc != 0 / dirs FAIL**: SD init/mount itself fails under the
  reduced headroom → KOS heap starvation is the root area; the game
  only ever worked via CDI because `/cd` needs no mount.
- **Dirs OK, read sizes short or FNV mismatch** only on SD layout:
  data corruption in the read path (driver/sector), not stored data
  (host MD5 of the card files matches the repo).
- **Write verify FAIL**: SD write path broken under the carve-out.
- **Everything OK** (mount rc=0, nested dirs OK, hashes match, write
  verifies): KOS+SD+ramcast carve is innocent; the train freeze is
  game-side (allocator/parse loop) and the canary/heartbeat route
  (PLAN §30/§31) is the way.
