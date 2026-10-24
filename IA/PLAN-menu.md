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
| `--flag` | SOLO modificadores opcionales (`--align=`, `--span=`…). Precedente: `--width`, `--compact` ya existen. NO `--cvar=` (lo cubre `$`) ni `--values=` (listas con comas = parseo extra en SH-4 sin ganancia). |
| `align l\|c\|r` | Se mantiene, pegajoso, uso raro. |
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

### 2.3 Scrolling (nuevo, bug real)

- Hoy lo que desborda se corta (`if (item->y + item->height > viddef.height)
  break` en `Menu_Draw`): `keys` (24 binds) ya desborda a 320x240.
- Diseño mínimo: `scroll` por menú (`menuFrameWork_t`), ventana visible =
  `[scroll, scroll+viddef.height]`; el cursor arrastra la ventana (siempre
  visible). Sin paginación en fase 1 (PgUp/PgDn opcional después).
- Indicador: scrollbar simple o `↑↓` si hay más items (a decidir, barato
  con `R_DrawFill`).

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

1. Linter (3.1) + decisión muertos (4.4). PENDIENTE linter; muertos hechos.
2. Parser v2 (2.1: secciones + `clave=valor` + `$` + `row/wide`) + structs (2.4). HECHO.
3. Scrolling (2.3). PENDIENTE.
4. Piloto `testfx` + pruebas en emulador. HECHO en PC32 (parse + conteos).
5. Migración total (4.2–4.3, 4.5–4.6) + `doctor` diff prod/dev. HECHA migración; `doctor` pendiente.
6. (Opcional, posterior) Unificar `values/pairs/toggle` en `option`;
   `pic --align` (unificar banner/plaque/bitmap).

## 7. Preguntas abiertas para afinar

1. ~~¿`loadgame/savegame/strings` se implementan como listas o se eliminan
   del formato?~~ RESUELTO: widgets `_loadgame/_savegame/_strings` con
   placeholder visible; backend VMU pendiente (no se toca hasta implementar
   lectura de saves en Dreamcast).
2. ~~¿`font/weapon` se eliminan?~~ RESUELTO: eliminados en la migración
   (nadie los leía; `cursor` sí se usa y sigue).
3. ¿`align` se conserva o se elimina también? (Hoy casi sin uso).
4. ¿Migración con o sin fallback v1? Propuesta: sin fallback.
5. ¿Scrollbar gráfico o indicador `↑↓` en fase 1 de scrolling?
6. ¿El `option` unificado (fase 6) entra en esta sesión o queda fuera?
