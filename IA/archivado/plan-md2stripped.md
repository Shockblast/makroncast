# MD2 Stripped — Plan de Implementacion

## Objetivo
Eliminar frames de animacion que existen en los MD2 pero que el codigo del juego jamas ejecuta (no referenciados por ningun `mmove_t`). A diferencia de `--md2lite` (reduce a la mitad todos los grupos), `--md2stripped` solo remueve frames que el state machine del juego nunca pide, por lo que **no hay perdida visual**.

---

## 1. Vision General

```
.md2 original  +  game source code (.c / .h mmove_t)
         |                    |
         |  parse mmove_t     |
         |  → used_ranges     |
         |  → unused_ranges   |
         v                    v
   .md2stripped  (solo se eliminan frames no referenciados)
         |
         v
   Engine carga como MD2 normal (IDP2 magic)
   No necesita cambios en el engine
```

- **No requiere cambios en el engine** — el archivo sigue siendo un MD2 valido con magic `IDP2`
- **No modifica la numeracion de frames** — los frames conservados mantienen su indice original
- **Requiere el codigo fuente del juego** para analizar los `mmove_t`

---

## 2. Archivo de referencia: `stuff/dreamcast/unused_md2frames.txt`

Se genera automaticamente y documenta frame por frame que se puede eliminar:

```
# berserk/tris.md2  (Berserker)  — 123 unused frames, 159.5K
  frames 42-75  (44.1K)  att_a(13f), att_b(21f)
  frames 110-198  (115.4K)  r_att(18f), r_attb(18f), slam(23f), duck(10f), fall(20f)

# soldier/tris.md2  (Soldier)  — 41 unused frames, 38.0K
  frames 105-108  (3.7K)  run(4f)
  frames 123-145  (21.3K)  runs(4f), runt(19f)
  frames 248-255  (7.4K)  walk(8f)
  frames 266-271  (5.6K)  walk(6f)
```

---

## 3. Algoritmo

### 3a. Parseo de codigo fuente (`mmove_t`)

Cada monstruo en `yquake2/src/game/monster/<name>/` tiene:

- `.h`: define `FRAME_<name> <index>` (mapea nombre simbolico a entero)
- `.c`: define `mmove_t` structs con `{ FRAME_first, FRAME_last, ... }`

```python
def parse_mmove_ranges(c_path, frame_index):
    ranges = []
    for cada mmove_t en el .c:
        extraer firstframe_name, lastframe_name
        first = frame_index[firstframe_name]
        last = frame_index[lastframe_name]
        ranges.append((first, last))
    return ranges
```

### 3b. Determinacion de frames no usados

```python
used = [False] * num_frames
for s, e in used_ranges:
    for i in range(s, e + 1):
        used[i] = True
# Cualquier i donde used[i] == False es eliminable
```

### 3c. Reconstruccion del MD2

Similar a md2lite pero sin re-indexar:

```python
keep = [i for i in range(num_frames) if used[i]]
# Eliminar frames cuyo indice no esta en keep
# Recalcular ofs_glcmds, ofs_skins, ofs_end
# Escribir header + datos filtrados
```

---

## 4. Pipeline

```
mkdc cook --md2stripped              # genera .md2stripped en staging
mkdc sync --md2stripped              # copia .md2stripped al mirror
```

O combinado (recomendado):
```
mkdc cook --md2stripped --md2lite    # strip + lite en un solo paso
```

El orden importa: `--md2stripped` primero (reduce frames no usados), `--md2lite` despues (reduce a la mitad los grupos grandes). El resultado: maximo ahorro con minimo impacto visual.

---

## 5. Ahorro real

| Monstruo | Frames totales | No usados | Ahorro |
|----------|---------------|-----------|--------|
| Berserker | 244 | 123 | 159.5K |
| Iron Maiden | 288 | 87 | 120.3K |
| Hornet | 181 | 29 | 104.3K |
| Tank | 294 | 40 | 64.8K |
| Brain | 222 | 42 | 56.9K |
| Makron | 491 | 20 | 39.3K |
| Soldier | 475 | 41 | 38.0K |
| Barracuda Shark | 160 | 21 | 26.1K |
| Gunner | 209 | 19 | 25.2K |
| Supertank | 254 | 6 | 22.2K |
| Infantry | 207 | 14 | 13.7K |
| Mutant | 149 | 7 | 9.0K |
| Medic | 237 | 2 | 2.8K |
| Insane | 282 | 1 | 1.3K |
| **Total baseq2** | **~5100** | **~460** | **~683 KB** |

- **14 de 21 monstruos** tienen frames no usados
- **Ahorro: 9.2%** del frame data total de monstruos
- **0% perdida visual** (son animaciones que el juego nunca ejecuta)
- Combinado con `--md2lite`: ~50% de ahorro total

### Nota sobre commandr

`models/monsters/commandr/` no es un monstruo vivo — es el cuerpo muerto del Tank Commander (`SP_monster_commander_body` en `g_misc.c`). Todos sus 25 frames son usados. No aplica para stripped.

---

## 6. Integracion en `assets_md2.py`

Se agrega una funcion `cmd_cook_md2stripped(args)` al archivo existente:

```python
def cmd_cook_md2stripped(args):
    force = "--force" in args
    for cada .md2 en staging:
        leer game code → obtener unused_ranges
        si no hay no usados → skip
        reconstruir .md2stripped
```

El flag en makroncast.py:

```python
md2lite_fmts = ("--md2lite", "--md2stripped")
```

Y `_cmd_cook` detecta cual flag se uso y llama a la funcion correspondiente.

Tambien se agrega `--md2stripped` a `TEX_FORMATS` en assets_sync.py con extension `{".md2stripped"}`.

---

## 7. Comparacion md2lite vs md2stripped

| Aspecto | `--md2lite` | `--md2stripped` |
|---------|-------------|-----------------|
| Que elimina | Frames pares de cada grupo | Frames no referenciados por game code |
| Ahorro | ~45% | ~9% |
| Perdida visual | Si (mitad de frames) | No |
| Requiere codigo fuente | No | Si |
| Compatibilidad engine | Magic IDL2 + anim_speed_scale | MD2 normal (IDP2) |
| Recomendado para | Todos los modelos | Solo si se tiene el source |

Se pueden combinar: `--md2stripped` primero (elimina no usados), `--md2lite` despues (reduce los restantes).

---

## 8. Archivos a modificar/crear

| Archivo | Accion |
|---------|--------|
| `stuff/dreamcast/unused_md2frames.txt` | CREADO — documentacion de frames no usados |
| `stuff/dreamcast/tools/python/assets_md2.py` | MODIFICAR — agregar `cmd_cook_md2stripped` |
| `stuff/dreamcast/tools/python/makroncast.py` | MODIFICAR — agregar flag `--md2stripped` |
| `stuff/dreamcast/tools/python/assets_sync.py` | MODIFICAR — agregar `EXTS_MD2STRIPPED` |
| `stuff/dreamcast/tools/python/build.py` | MODIFICAR — agregar `--md2stripped` al pipeline |
