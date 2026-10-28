# mcmd2lab — banco de pruebas del formato MCMD2

Miniproyecto separado de makroncast para validar el contenedor MCMD2
(Makroncast Compressed MD2, spec en `SPEC.md`) antes de tocar el engine.

## Piezas

| Fichero | Rol | Dependencias |
|---|---|---|
| `SPEC.md` | spec del contenedor v1 | — |
| `enc_mcmd2.py` | encoder MD2 → MCMD2 | python3 |
| `mcmd2.h` / `mcmd2.c` | **decoder; el que un día entra a `src/`** | solo libc |
| `verify.c` | CLI: decode + memcmp bit-exact vs MD2 | mcmd2.c |
| `view.c` | visor SDL2+GL: playback 10 Hz, lerp como el engine, glcmds, PCX, fullbright/wireframe, selfcheck md2-vs-mcmd2 por frame | SDL2, GL |

## Uso

```
make                       # verify + view
python3 enc_mcmd2.py a.md2 # -> a.mcmd2 v1 (+ ratio)
python3 enc_mcmd2.py --q a.md2 # -> mejor de v1/v2 por fichero
./verify a.mcmd2 a.md2      # v1: 0 = bit-exact; v2: error mundo vs cap
./view a.md2 --skin s.pcx --mcmd2 a.mcmd2
make smoke                  # encode male + verify + 60 frames bajo xvfb
```

Teclas del visor: espacio pausa · n/p grupo · [ ] o ,/. paso de frame ·
t md2/mcmd2 · w wireframe · f fullbright · +/− zoom · q salir ·
r auto-rotación on/off · arrastrar ratón órbita (apaga auto) · rueda zoom.
`--frames N` rinde N frames y sale; `--shot f.ppm` guarda captura.
`--at N` frame fijo, `--angle G` ángulo fijo (comparativas).
`--skin` acepta PCX (paleta embebida) y PNG/JPG/TGA (vía `stb_image.h`,
mismo enfoque que makroncast); los .dds/.pvr del mirror no valen.

## Estado (2026-10-21)

- m0 spec: hecha (`SPEC.md` v1).
- m1 encoder: hecho; catálogo baseq2 16,23 → ~10,7 MB (−33,9%).
- m2 decoder + verify: **198/198 modelos bit-exact**. Encontró y corrigió
  un bug real (grupos no contiguos, p. ej. `attak` en boss3/rider:
  los grupos son rachas contiguas, SPEC § Grupos).
- m3 viewer: playback 10 Hz + lerp + glcmds + PCX/PNG; selfcheck maxdiff=0.
  Ambas fuentes reproducen en bucle dentro del grupo (el MD2 deriva sus
  grupos con la misma regla que el encoder). Ojo: los s,t del glcmd YA
  vienen normalizados (engine: `gl_mesh.c:161-162`); no dividir por skin.
- m4 diff vs renderer makroncast: pendiente (gold, opcional).

Notas: la iluminación no se imita en el visor (el LNI lo cubre `verify`);
`mcmd_decode` integra desde la cabeza del grupo (O(distancia), no thread-safe,
documentado en `mcmd2.h`).
