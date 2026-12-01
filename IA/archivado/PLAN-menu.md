# PLAN: formato y layout de menús (.menu v2)

> Sesión larga. Estado: borrador afinado 2026-10-23 (rev 2).
> Principio rector: el `.menu` es fuente editable a mano; nada de compilador
> (decisión tomada: el ahorro de ~30 KB no compensa).

## 0. Contexto y decisiones ya tomadas

- `.menu` se carga con `FS_LoadFile` (buffer transitorio `TAG_VAR`, liberado
  en `Parse_File:513`) y lo parseado vive en `ManagedHeap` (`ui_menus`,
  structs `TAG_UI` + strings `TAG_VAR`). Solo un `.menu` residente cada vez.
  (`src/client/menu/ui_script.c:299-330`, `ui_main.c:7`).
- Grilla ya implementada: `grid/row/cell/align` (`ui_script.c`, `ui_main.c`
  `Menu_Size` + `UI_CellCenterX` + `UI_MoveGrid` + caché por resolución).
  Demo en `testfx` (`mkdc_dev.menu`): `grid 2` + `space char 6` + `space x 32`
  (pitch vertical = `item_h + space y`; a 320px las celdas son `~140px`).
- Prod (`mkdc.menu`) = gameplay normal; dev (`mkdc_dev.menu`) = debug
  avanzado (memoria, video, entidades). **No son idénticos** (verificado por
  diff): comparten 7 nombres de menú pero el contenido diverge a propósito.
  No hay `common.menu` compartido.
- Sintaxis: secciones `[nombre]`, sigilo `$cvar`, `clave = valor` para
  ajustes, filas explícitas. Sin fallback v1. Detalle abajo.

## 1. Sintaxis objetivo (v2)

```ini
[global]
background = dither
char_w = 6
val_x = 32

[testfx]
grid = 2
separator "flares & lens"
row
toggle "flares" $r_flare
toggle "lens ghosts" $r_lens
row
range "flare intensity" $r_flare_intens 0 3 0.1
range "lens intensity" $r_lens_intens 0 3 0.1
wide
range "lens distance" $r_lens_dist 0 1024 32
separator "dynamic lights"
```

### 1.1 Reglas

| Elemento | Regla |
|---|---|
| `[nombre]` | Abre menú. Reemplaza `begin X`/`end`. Sin `end`: el menú se cierra con la próxima sección o EOF (elimina la pérdida silenciosa por `begin` sin cerrar, hoy en `ui_script.c:414`). |
| `[global]` | Sección reservada para configuración (reemplaza los ajustes sueltos de cabecera: `space/color/cursor/background/font`). |
| `clave = valor` | Solo ajustes (`grid/char_w/val_x/spacing/item_h/background/title/...`). Reemplaza `space char 6`, `space x 80`, `item_h 2`, `background dither`. El parser parte por el primer `=`. |
| `$cvar` | Referencia a cvar. El parser pela el `$`. Desnudo = comando (`quit`), entrecomillado = etiqueta (`"flares"`), desnudo numérico = valor. |
| `grid = N` | N columnas (2–8); ausente o 1 = columna única legacy. Sin pads (heredan spacing global). |
| `grid = 40 60` | Columnas ponderadas (proporciones, se normalizan por suma). P. ej. principal con pics al 60%. Implementado positional (`grid 40 60`); en v2 `grid = 40 60` mapea al mismo handler. |
| `row` | Abre grupo horizontal. Cierre implícito: próximo `row`, `separator`, `blank`, `wide`, fin de sección. REDEFINE el `row` actual (hoy = salto de línea). Crece a la derecha y envuelve según `grid`. |
| `wide` | El siguiente item ocupa todo el ancho. Sustituye a `cell 0 R N`. |
| pinned | `valign top/bottom` en bitmaps (o cualquier widget) = overlay
   relativo a pantalla (x por `halign`, y = `origin_y`/borde inferior),
   sin espacio en flujo. `UI_PlacePinned` en `Menu_Size` + `UI_BitmapBox`
   en draw/cursor. Implementado 2026-10-24 para el main estilo yquake2. |
| columna legacy | En columna única, bitmaps `align left` comparten x =
   centro(más ancho) + 35, como `InitMainMenu` de yquake2
   (`(width - widest + 70) / 2`). Textos `align left` usan la misma
   columna. Implementado 2026-10-24 (revisado contra captura Flycast). |
| `flow = row\|col` | `row` (defecto): auto-flow horizontal. `col`: pilas
   independientes por columna desde `origin_y`; `col` cambia de columna,
   `row`/separadores/`wide` resincronizan. Para el main yquake2
   (logos izq + botones der). Implementado 2026-10-24, verificado a 320x240:
   placa (16,16) + logo (16,184) dcha-centro, botones x=136 y=16..152,
   `content_h=226` sin scroll. |
| `origin = N` | Top del menú en px (× escala); 0 = auto (banner/título/60).
   El main usa `origin = 16` (como yquake2: `height/2 - 110` ≈ 10 a 240p). |
| `margin = N` | Margen lateral en px (× escala) para grilla y pineados;
   default 16, hereda global→menú. Implementado 2026-10-24. |
| `pad_x/pad_y = N` | Espaciado interior entre celdas en px (× escala), por menú.
   Defaults: 8 / `spacing_y`. Era lo que faltaba del `grid 2 8 4` v1.
   Implementado 2026-10-24, verificado a 320x240 (`margin=30,pad_x=20`
   → cols x=30/146). |
| `blank` en col | En `flow = col`, `blank` (separador sin nombre) es un hueco
   dentro de la columna (sin resync ni full-width). Verificado con menú
   scratch a 320x240: huecos en y=190/26 dentro de sus columnas. En
   `flow = row`/legacy mantiene su comportamiento (fila completa). |
| `col` | Cambia a la siguiente columna (modal desde ese punto). Solo con
   `grid` (el linter avisa si no). |
| `--flag` | SOLO modificadores opcionales (`--align=`, `--span=`…). Precedente: `--width`, `--compact` ya existen. NO `--cvar=` (lo cubre `$`) ni `--values=` (listas con comas = parseo extra en SH-4 sin ganancia). |
| `align l\|c\|r` | Bitmask: cualquier combo h+v (`align left top`,
   `align right\|bottom`, `align center`), en cualquier orden, pegajoso.
   h posiciona en celda (textos: implementado vía `UI_LabelX`; bitmaps en
   flujo: vía `UI_BitmapBox`), v `top/bottom` pinea overlays relativos a
   pantalla (ver abajo). `middle` = en flujo. Implementado 2026-10-24. |
| `bitmap pic [cmd]` | Sin comando = decorativo (`QMF_DISABLED`, no seleccionable).
   Pineado + decorativo = esquinas (placa/logo del main). |
| `cell C R [span]` | SE ELIMINA (coordenadas mágicas frágiles). |
| `_loadgame/_savegame/_strings` | Widgets internos (nunca comandos ni cvars: el `_` lo marca). `_loadgame/_savegame` = un item por slot (`_loadgame save0`); `_strings` = spin con opciones dinámicas desde variable (vs `values` literales). IMPLEMENTADO como placeholder deshabilitado (`QMF_GRAYED\|QMF_DISABLED`, sin backend) para que el menú siga visible por estética; backend real (lectura VMU en Dreamcast) pendiente. Aviso único por fichero + nº de línea. Nombres legacy sin `_` → aviso "rename". |
| `pic --align` | Fase 2: unificar `banner/plaque/bitmap` con alineación (hoy banner siempre arriba centrado). No entra en esta pasada. |
| Resto | Sin cambios: `action/range/toggle/values/pairs/field/bind/bitmap/blank/separator/title/background/banner/plaque/style/color/cursor`, `#ifdef/#ifndef/#else/#endif`. Comentarios `//` y `;` (`#` reservado al preprocesador). |

### 1.2 Compatibilidad

- Los ficheros v1 (`begin/end`, sin `$`, `cell`) **dejan de soportarse** tras
  migrar ambos `.menu` (son 2 ficheros, migración mecánica). Sin fallback.
- `menu_load` y `UI_DEFAULT_FILE` (`local.h:26`) sin cambios.

## 2. Cambios de código (IMPLEMENTADO 2026-10-24, verificado en PC32)

### 2.1 Parser (`src/client/menu/ui_script.c`)

1. `Parse_File`: detectar `^[nombre]` (tras strip de comentarios). Al abrir
   sección nueva, linkar el menú anterior si tiene items (misma regla que el
   `end` actual) + `UI_ResetGridPending()`. Contador de línea para errores.
   `[global]` escribe en `uis` en vez de crear menú.
2. `clave = valor`: split por el primer `=`; mapa a los mismos campos que
   `space/item_h/background/title/...` actuales.
3. `cell` → error "obsoleto, usa row/wide" (con línea). `begin/end` → error
   "formato v1, migrar" (con línea).
4. Strip `$` líder en argv que denote cvar (todas las posiciones de cvar en
   `Parse_*`).
5. `row` → modo grupo: flag `in_row` por menú en parseo; cada `Menu_AddItem`
   con `in_row` activo fluye en horizontal; `separator/blank/wide` y próxima
   sección lo cierran. `wide` = item con `grid_span=cols` explícito y
   `auto_col=0` previo (reutiliza camino `explicit` existente).
   `grid` YA ACEPTA pesos (`grid 40 60` → `grid_weight[]`, se normalizan;
   un solo número = columnas iguales). `Menu_Size` reparte el ancho por
   columna (`col_x/col_ww`, resto del redondeo a la última).
6. `--flag`: generalizar el `UI_SkipFlags` existente (`--width`) a
   `--clave=valor` para modificadores. Solo donde aporte.
7. Avisos con línea: IMPLEMENTADOS en runtime para widgets internos,
   legacy, unknown (ambos scopes), settings desconocidas y aridad mínima.
   Falta: moverlo al linter `mkdc lint-menu` (fase 1).

### 2.2 Layout (`src/client/menu/ui_main.c`)

- Sin cambios de arquitectura. `row`-grupo lo cubre el auto-flow actual si
  el parser emite los items en orden y marca `wide` como full-span.
  Verificar que `separator` en modo grupo no deja fila a medias
  (hoy fuerza `span=cols` y envuelve: OK).

### 2.3 Scrolling (IMPLEMENTADO 2026-10-24, verificado en PC32 a 320x240)

- `scroll` + `content_h` en `menuFrameWork_t`; `content_h` se calcula en
  `Menu_Size` (ambas ramas), `scroll` se resetea en `UI_PushMenu`.
- `UI_ClampScrollToCursor` cada frame en `Menu_Draw`: el cursor siempre
  visible; snap a fondo/techo cuando no hay nada seleccionable más allá
  (evita que el gap final mantenga el marcador `v` encendido).
- `Menu_Draw` dibuja la ventana `[scroll, scroll+vid]` (mutación temporal
  de `item->y`, restaurada en el mismo frame) + marcadores `^`/`v`
  (glifos seguros de conchars) cuando hay contenido fuera de vista.
- Comandos dev `menu_goto <n>` + `menu_info` (layout: items, y, scroll,
  content_h) para verificar sin screenshots (stub en PC).
- Verificado: `keys` (24 binds, content_h=300) a 320x240 → goto 23 =
  scroll 60, goto 0 = 0, goto 12 = 0.
- §7.5 RESUELTA: marcadores `^`/`v` (no scrollbar).

### 2.4 Estructuras (`src/client/menu/header/local.h`)

- Añadir `scroll` (+ quizás `scroll_h` cacheado) a `menuFrameWork_t`.
  Los campos `grid_*` ya existen; no tocar.

## 3. Tooling (`stuff/tools/python/`)

1. **Linter `mkdc lint-menu [--fix]`** (nuevo, o subcomando de `lint`):
   comando desconocido, aridad insuficiente, `[` mal formada,
   `begin/end/cell` (v1), `#ifdef` sin `#endif`, items fuera de sección,
   sección vacía (como `savegame` hoy). Salida `fichero:línea`.
2. **`doctor`**: chequeo `menus.prod-dev-diff` — lista menús con igual nombre
   en prod/dev y muestra diff resumido (divergencia intencional pero visible).
3. Migrador v1→v2 de un solo uso (script, no parte del build): `begin→[ ]`,
   `end`→(nada), `cell 0 R N`→`wide`, `row`(salto)→`row` (grupo),
   `space X N`→`clave = valor`, prefijar `$` a cvars por posición según
   directiva. Revisión manual posterior del diff.

## 4. Migración de contenidos

1. `stuff/q2stuff/configs/mkdc_dev.menu`: `testfx` como piloto v2
   (reescribir a `row/wide` + `$` + `[ ]` + `clave=valor`).
2. Resto de `mkdc_dev.menu` → v2 con el migrador + revisión.
3. `stuff/q2stuff/configs/mkdc.menu` → v2 igual.
4. Widgets internos con convención `_` (YA RENOMBRADOS en `mkdc.menu`:
   16 `_loadgame` + 15 `_savegame` + 1 `_strings`; nombres de sección y
   `pushmenu` intactos porque son IDs). YA IMPLEMENTADO placeholder
   deshabilitado (`Parse_Placeholder`, cursor lo salta): menú visible por
   estética sin backend. Backend real (lectura VMU) pendiente, fase posterior.
   `font/weapon` ELIMINADOS en la migración (nadie los leía).
   `[main]` prod reescrito estilo yquake2, verificado en PC32 a 320x240:
   placa top-left + logo bottom-right pineados decorativos, 5 botones
   centrados en orden original (game→singleplayer, multiplayer, options,
   video, quit), `spacing_y = 2` (content_h=230, sin scroll a 240p).
5. `[global]` en ambos ficheros (sustituye cabeceras actuales). HECHO.
6. MIGRACIÓN COMPLETA 2026-10-24: ambos ficheros a v2 con
   `stuff/tools/python/lint/menumigrate.py` (idempotente) + revisión manual
   del diff (quotes preservadas, `--center/--integer` eliminados por no
   soportados). Verificado en PC32: prod 20 menús con conteos idénticos al
   v1, dev 11 menús sin avisos.
6. `sync --cfg` + probar `menu_load` en ambas.

## 5. Testing

- `gcc -fsyntax-only` (TU PC) + `./mkdc lint` (macros SH-4) tras cada cambio.
- `./mkdc sync --cfg`, `cdi --update-bin`, en emulador:
  `menu_load mkdc_dev.menu` → `pushmenu testfx` (grilla 2 col),
  navegar 2D (D-pad/flechas), `menu_load mkdc.menu` (regresión),
  resoluciones 320x240 y 640x480 (caché `sized_w/h`),
  menú largo (`keys`) para scrolling.
- Sin HW: captura del emulador para verificar solapes
  (pitch vertical = `item_h + space y`, celdas `~140px` a 320px con
  `char_w 6` + `val_x 32` como en el piloto).

## 6. Fases (estado 2026-10-24)

1. Linter (3.1) + decisión muertos (4.4). HECHO linter (`./mkdc lint-menu`:
   secciones, settings, aridades, v1, ifdef, destinos pushmenu/menu_load,
   `$` estilo, quote-aware `//` igual que el motor); muertos hechos.
   HALLAZGO: 4 enlaces rotos en prod (`servers` x2, `demos`, `players`
   no existen como sección) — bug de contenido preexistente, pendiente
   decisión (quitar o crear menús). El `if ... then ...` de startserver
   tampoco tiene comando `if` registrado (roto, pendiente).
2. Parser v2 (2.1: secciones + `clave=valor` + `$` + `row/wide`) + structs (2.4). HECHO.
3. Scrolling (2.3). HECHO (clamp + snap + `^/v` + `menu_goto/menu_info`).
   Fix extra: corte `//` con noción de comillas (rompía URLs en actions).
4. Piloto `testfx` + pruebas en emulador. HECHO en PC32 (parse + conteos).
5. Migración total (4.2–4.3, 4.5–4.6) + `doctor` diff prod/dev. HECHA migración;
   HECHO `doctor` (`menus.prod-dev-diff`: 7 compartidas, 7 difieren, con
   conteo de líneas; exit 0).
6. (Opcional, posterior) Unificar `values/pairs/toggle` en `option`;
   `pic --align` (unificar banner/plaque/bitmap). HECHO `pic --align`
   parcial: `bitmap $skin` = preview live del icono (`/players/<skin>_i`;
   el `/` inicial evita el prefijo `pics/` de `R_FindPic`).

## 8. Menú player setup `[players]` (IMPLEMENTADO 2026-10-24)

Réplica de `PlayerConfig_MenuInit` de yquake2 (nombre, icono, model,
skin, handedness, rate, download). Adaptado a lo que el motor soporta:

* `field "name" $name` (solo muestra; edición por charevent pendiente).
* `bitmap $skin` decorativo: preview live del icono (`/players/<skin>_i`;
  el `/` inicial evita el prefijo `pics/` de `R_FindPic`). Bug encontrado
  al revisar: el draw pasaba `"$skin"` literal en vez de la ruta resuelta
  (el layout medía bien, el draw no dibujaba nada) — corregido.
* Preview 3D `model $skin` (IMPLEMENTADO 2026-10-24, estilo
  `PlayerConfig_ModelDraw`: refdef 144x168 fov 40, 2 entities FULLBRIGHT
  con giro 360°/3s + salute 84-94 por `cl_model_preview_start/end`,
  `RDF_NOWORLDMODEL`). Verificado headless en PC32 (`menu_info` resuelve
  model+skin+weapon `[ok]`, render anidado sin errores). Bug encontrado al
  revisar "todo negro": el `R_RenderFrame` anidado dejaba el viewport en la
  caja 144x168 con proyección perspectiva y el 2D posterior dibujaba roto;
  corregido restaurando `R_SetGL2D()` al salir (como `roq_dc.c`). En
  Dreamcast queda el icono 2D (el `R_RenderFrame` anidado rompería la
  disciplina TA del PVR; `#ifdef PLATFORM_PC`, item sin altura en DC).
* `pairs "skin" <28 pares>`: REEMPLAZADO por `models $skin` + `skins $skin`
  automáticos (adiós lista hardcodeada, el "desastre" del .menu): inventario
  escaneado de `players/` estilo `PlayerModel_Load` de q2repro (dir con
  `tris.md2/.mcmd2` + skins con icono `_i.*` y cuerpo existente, orden
  male/female/alfabético). La skin listada sigue al modelo (`UI_SyncSkins`);
  cambiar de modelo resetea a su primera skin. Verificado headless: ciclos,
  wrap y resets (`male/grunt→cipher→claymore`, `cyborg/oni911→...→tyr574`,
  wrap a `male/cipher`).
* `values "hand" $hand right left center`, `pairs "rate"` numérico.
* Sin menú download (no existe destino): omitido. Crea `[players]`,
  con lo que el `pushmenu players` de multiplayer deja de fallar.
* Modelos: male(15) + female(10) + cyborg(3); crakhor sin skins.
* FS: escaneo por search paths (`FS_NextPath`), no CWD. Bugs encontrados:
  buffer `MAX_QPATH` truncaba rutas absolutas → `MAX_OSPATH`;
  duplicados por extensión → dedup por nombre pelado.
* Pendiente: `if` de startserver.
* Edición de `field` IMPLEMENTADA 2026-10-24: buffer init en `UI_PushMenu`,
  `Field_Keydown` completo (imprimibles 32-126 con cap 60, backspace/del,
  cursor izq/der; `Cvar_Set` en vivo), `Field_Draw` con buffer + cursor
  `_` parpadeante + ventana de 24 chars. Verificado headless con
  `menu_key <código>`: `Player`+AB→`PlayerAB`, backspace→`PlayerA`.

## 7. Preguntas abiertas para afinar

1. ~~¿`loadgame/savegame/strings` se implementan como listas o se eliminan
   del formato?~~ RESUELTO: widgets `_loadgame/_savegame/_strings` con
   placeholder visible; backend VMU pendiente (no se toca hasta implementar
   lectura de saves en Dreamcast).
2. ~~¿`font/weapon` se eliminan?~~ RESUELTO: eliminados en la migración
   (nadie los leía; `cursor` sí se usa y sigue).
3. ¿`align` se conserva o se elimina también? RESUELTO: se conserva y se
   extiende a bitmask h+v (`left|center|right` × `top|middle|bottom`, con
   `|`), con pineado de overlays y `halign` cableado en draws.
4. ¿Migración con o sin fallback v1? Propuesta: sin fallback.
5. ¿Scrollbar gráfico o indicador `↑↓` en fase 1 de scrolling?
6. ¿El `option` unificado (fase 6) entra en esta sesión o queda fuera?
