# mcbsplab — visor y marcador de caras fusionables (formato MCB1)

Experimento (no es parte del build): abre un `.mcbsp`, deja volar por el
mapa, marca caras candidatas a fusión y exporta el JSON de review que
consume `cook --mcbsp --apply`. Sigue el patrón de `../mcmd2lab/view.c`
(ventana SDL+GL, `--shot`/`--frames` headless bajo xvfb).

## Uso (desde la raíz del repo)

```
stuff/experiments/mcbsplab/mcbsplab gamedata/quake2/baseq2/maps/base1.mcbsp \
  --texdir gamedata/assets --bsp gamedata/assets/maps/base1.bsp \
  --outdir /tmp/mcbsplab/base1 --mkdc ./mkdc
```

- `--texdir`: base con `textures/<nombre>.png` (por defecto el mirror
  `gamedata/quake2/baseq2`, que trae DDS/PVR: verás gris + aviso).
- `--bsp`: .bsp origen para el checksum del JSON (por defecto el hermano
  del .mcbsp). Sin checksum válido `cook` rechaza el review.
- `--mkdc`: comando de bake para `f` (por defecto `./mkdc`, corre el lab
  desde la raíz del repo).
- `--outdir`: subcarpeta del mapa (`marks.json`, `trial.mcbsp`).
- `--shot out.ppm`, `--frames N`: modo headless.
- `--pos x y z --yaw d [--pitch d]`: cámara determinista (shots).

## Controles

WASD mueve, Q/E baja/sube, Shift rápido, arrastrar = mirar, rueda = velocidad. FOV horizontal 90 (estilo Quake). Ventana redimensionable/maximizable (frustum y picking siguen al tamaño).
Click = marcar/desmarcar cara. `n` grupo nuevo, `m` cicla método
(auto→single→split→off), `c` limpia grupo, `x` limpia todo.
`f` = guardar JSON + hornear trial + cargarlo. `t` = orig/trial.
`r` = descartar trial (vuelve al original). `p` = guardar JSON (solo eso).
`TAB` cicla vista: textura → bordes (estilo showedge, solo contornos) → tris (triangulacion completa con diagonales). `v` = texturas on/off. `z` = ocultar/mostrar triggers (`trig*`). `h` = ayuda. ESC = salir.
Solo se marcan caras iluminables (ni sky ni warp); el resto se ignora.

## Flujo recomendado

1. Marca grupos con click (+`m` para método si no es `auto`).
2. `f`: fusiona y previsualiza el trial (no toca el bake real).
3. `t` alterna orig/trial, `TAB` compara aristas. Si no convence, `r`.
4. `p` persiste `marks.json`; `cook --mcbsp --apply <marks> --name <map>`
   lo aplica de verdad (tras `--force`, verificar en engine).

## Notas

- El visor dibuja TRIANGLE_FAN como el engine: lo que ves es lo que sale.
- Las marcas son índices de cara del mapa cargado; al cargar un trial
  se ocultan (pertenecen al original). El checksum invalida marks viejos.
- Sin luz (fullbright): la corrección de luz la valida el engine con A/B.
