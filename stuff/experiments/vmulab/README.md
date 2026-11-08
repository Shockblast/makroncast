# vmulab — banco de pruebas del guardado VMU (formato MKVL)

Miniproyecto separado de makroncast para diseñar y afinar el formato de
guardado Dreamcast VMU **antes de reintegrarlo al engine**.

Nace del stack VMU revertido (partes 1–21, `ba3bd400`: freeze en el
boss de security, primer malo = parte 1; trabajo completo preservado en
la rama `respaldo/2026_10_31` para disección). Regla de la casa: nada de
este lab entra a `src/` hasta que el formato mida ≤ presupuesto, pase
`verify` + censo real, y corra en HW sin regresiones.

## Piezas

| Fichero | Rol | Dependencias |
|---|---|---|
| `SPEC.md` | spec del contenedor MKVL v0 + presupuesto 10 KB | — |
| `vmusave.h` / `vmusave.c` | **codec; el que un día entra a `src/`** | solo libc |
| `verify.c` | CLI: roundtrip build→parse→memcmp + bloques + simulador VMS | vmusave.c, sim_vmu.c |
| `sim_vmu.h` / `sim_vmu.c` | **simulador del contenedor VMS de KOS** (pack/unpack/CRC/nombres, espejo de `vmu_pkg.c`) | solo libc |
| `sim_world.h` / `sim_world.c` | **simulador PC guardar+cargar**: mundo jugable, build/apply/diff, stash de transición (volver al mapa anterior) | solo libc |
| `simworld.c` | CLI: escaramuza full + backtrack + unit MKLU (sale 0 si diff 0) | sim_world.c, vmusave.c |
| `wiring.py` | chequeo de cableado: qué activa cada `target_laser` (fuente del checklist HW, no se duplica) | python3 |
| `dump.py` | inspecciona un `MKQ2U` real contra su `.bsp` (pers, records, bits con classname) | python3 |
| `analyze_classic.py` | censo: `.bsp` (ents/monstruos) + `.sav` clásicos → proyección de bloques | python3 |
| `Makefile` | `all` / `smoke` / `clean` | gcc, python3 |

## Uso

```
make                  # verify + simworld
./verify              # roundtrip + tabla de bloques (0 = OK, presupuesto cumplido)
./simworld            # guardar+cargar PC: escaramuza + backtrack + unit (0 = diff 0)
python3 analyze_classic.py gamedata/assets/maps [save/dir]
python3 wiring.py gamedata/assets/maps   # cableado de láseres (checklist HW)
make smoke            # verify + simworld + censo real de los 53 .bsp
```

## Presupuesto (SPEC §1)

- VMU = 200 bloques de 512 B. Contenedor VMS = 128 B cabecera + 512 B
  icono + payload redondeado a 512.
- Objetivo v0: **unit-save típico (3 mapas) ≤ 10 KB totales (~20 bloques)**,
  peor caso (5 mapas, jail) ≤ 12 KB (~24 bloques). Un mapa solo: 2–7 bloques.
- El save clásico (~1,4 MB/mapa, 48–79 bloques gzip) queda descartado por
  medición, no por opinión: `analyze_classic.py` lo re-mide.

## Estado (2026-11-08)

- l0 spec: hecha (`SPEC.md` v0, contrastada contra el KOS de referencia).
- l1 codec: build/parse + Fletcher-16 + CRC-16/CCITT seed 0 + bloques VMS.
- l2 verify: perfiles sintéticos base1/city3/jail5 + presupuesto + corrupt.
- l3 censo real: `analyze_classic.py` (por mapa y por unidad, cortes `*`
  derivados de los lumps) + `wiring.py` (150 láseres).
- l4 simulador PC guardar+cargar (`sim_world` + `simworld`): escaramuza
  full, backtrack con stash (volver al mapa anterior), unit MKLU.
- Firmado: icono 1 frame en fichero aparte; techo v1 ≤ 10 KB típico;
  alcance v1 propuesto (slots+AUTO+SYS, sin browser).
- Pendiente: harness de captura jugando en PC (k2/k5/onground reales);
  `turret_driver` se decide jugando.

## Reglas del lab (de la sesión anterior, no repetir)

- LE explícito con cursores, nunca dereferenciar structs (UB en SH-4).
- El CRC-16 del contenedor se calcula **con su campo a cero** (estilo KOS).
- Sin zlib, sin heap obligatorio, sin tocar `src/` ni `mkdc`.
