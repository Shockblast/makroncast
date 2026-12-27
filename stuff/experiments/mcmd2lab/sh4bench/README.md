# sh4bench — microbenchmark SH-4 del decoder MCMD2

Banco usado para la investigación `IA/investigacion-mcmd2-coste-cpu-ram-2026-12-27.md`.

- Compila el decoder real modificado (`mcmd_opt.c`, copia de `src/backends/video/models/mcmd2.c`)
  con el `sh-elf-gcc` de KOSAIO (`-O2 -m4-single -ml ...`) y lo ejecuta bajo `qemu-sh4` (modo
  usuario Linux SH4, sin KOS).
- `make_v3.py` transforma un `.mcmd2` v2 al layout alineado v3 usado por las variantes
  rápidas (sólo para el banco; no forma parte del engine).
- `bench_main.c` decodifica soldier y escribe checksum; `parse_q.py` cuenta instrucciones
  dinámicas desde `qemu-sh4 -d in_asm,exec,nochain -D log`.
- Variantes: `OPT_VARIANT=0` branchy, `1` tabla 12-bit, `2` tabla 10-bit; `OPT_UNROLL=0/1`;
  `OPT_LNI_BL=0/1`.
- Requiere el contenedor `KOSAIO` (toolchain `/opt/toolchains/dc/sh-elf` + `qemu-sh4`).
