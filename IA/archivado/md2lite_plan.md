# MD2 Lite — Plan de Implementación

## Objetivo
Reducir el peso en RAM de los modelos MD2 eliminando frames impares dentro de cada grupo de animación y compensando la duración en el engine.

---

## 1. Visión General

```
Archivo .md2 original
        │
        ├── mkdc cook --md2lite   (genera .md2 lite en staging)
        │
        ├── mkdc sync --md2lite   (copia .md2 lite al mirror de salida)
        │
        ▼
Archivo .md2 (con magic IDMD2LITE_HEADER, ~50% frames)
        │
        ▼
Engine carga como MD2 normal  →  ent.frame /= 2  →  animación a mitad de velocidad
```

- El formato es **100% compatible con MD2** (misma estructura, solo menos frames)
- Se diferencia por **un nuevo magic number** `IDMD2LITE_HEADER = "IDL2"`
- Los renderers (GL y Software) **no necesitan cambios**

---

## 2. Script Python: `stuff/dreamcast/tools/python/cook_md2lite.py`

### Integración al pipeline
```
mkdc cook --md2lite [--jobs N]
mkdc sync --md2lite
```

### Algoritmo

```
cook_md2lite(src) → dst:
  1. Leer header dmdl_t
  2. Si ident == IDMD2LITE_HEADER → skip (idempotencia)
  3. Si num_frames <= 2 → skip (modelo sin animacion)
  4. Leer glcmds, tris, st, skins (sin modificar)
  5. Leer todos los frames y sus nombres (name[16])
  6. Agrupar frames por prefijo del nombre:
     - Extraer solo caracteres alfabeticos del name[16] (ej: "run01" → "run")
     - Frames consecutivos con el mismo prefijo = mismo grupo
  7. Para cada grupo:
     - Si len(grupo) <= 2 → conservar TODOS los frames (saltar reduccion)
     - Si len(grupo) >= 3 → conservar solo frames con índice PAR dentro del grupo
       (0, 2, 4...). Si el grupo es impar, el ultimo se conserva.
  8. Reconstruir header:
     - ident = IDMD2LITE_HEADER
     - num_frames = total frames conservados
     - ofs_end = nuevo tamaño total
     - framesize, ofs_frames: sin cambios
  9. Escribir dst_path con header + datos filtrados
```

### Edge cases

| Condicion | Accion | Motivo |
|-----------|--------|--------|
| `ident == IDMD2LITE_HEADER` | Skip todo | Idempotencia: evitar doble conversion |
| `num_frames <= 2` totales | Skip todo | Modelo estatico (items, gibs), 0% ahorro |
| Grupo con <= 2 frames | Conservar intacto | Evita perder animaciones cortas on/off |
| Grupo con >= 3 frames | Strip odds (0,2,4...) | Ahorro 44-48% en monstruos |
| `num_frames` final == original | No escribir archivo | Sin cambios, no vale la pena |

### Verificacion de heuristica (119 modelos reales)

| Metrica | Resultado |
|---------|-----------|
| Total grupos examinados | ~200+ |
| Colisiones de prefijo detectadas | 0 |
| Grupos con exactamente 2 frames | 0 (solo en objects/flash con 2 total) |
| Grupo mas pequeno en monstruos | 4 frames (boss1 paina, painb, painc) |
| Grupo mas grande | 203 frames (soldier death) |
| Prefijos verificados | stand, run, walk, pain, death, attak, duck, active, idle, etc. |

### Ejemplo

```
Original:          run01, run02, run03, run04, run05, run06, stand01, stand02, stand03, stand04
Indices original:  0      1      2      3      4      5      6        7        8        9
Grupo run (6>=3):  run01,        run03,        run05,
Grupo stand (4>=3):                                      stand01,          stand03,
Nuevos indices:    0             1             2        3                 4
```

---

## 3. Cambios en el Engine

### 3.1 Nueva constante → `yquake2/src/common/header/files.h`

```c
#define IDMD2LITE_HEADER (('2' << 24) + ('L' << 16) + ('D' << 8) + 'I')  // 0x32444C49
```

(Lugar: junto a `IDALIASHEADER`, línea ~70)

### 3.2 Nuevo campo en `model_t` → `src/client/refresh/r_shared.h`

```c
typedef struct model_s
{
    // ... campos existentes ...
    int extradatasize;
    void *extradata;
    
    int anim_speed_scale;   // <--- NUEVO: 1 = normal, 2 = md2lite

    vec3_t origin;  // for sounds or lights
} model_t;
```

(Lugar: después de `extradata`, línea ~420)
Se inicializa a 1 automáticamente vía `Mem_Zero` en `Mod_Init`.

### 3.3 Dispatch en `Mod_ForName` → `src/client/refresh/r_model.c`

```c
case IDALIASHEADER:
case IDMD2LITE_HEADER:
    mod->extradata = Mod_LoadMD2(mod->name, buf, modfilelen,
        mod->mins, mod->maxs, (struct image_s **)mod->skins,
        (findimage_t)R_FindImage, &(mod->type));
    mod->anim_speed_scale = (*(unsigned *)buf == IDMD2LITE_HEADER) ? 2 : 1;
    break;
```

(Lugar: reemplazar el `case IDALIASHEADER:` actual, líneas ~117-121)

### 3.4 Ajuste de frames en `CL_AddPacketEntities` → `yquake2/src/client/cl_entities.c`

```c
ent.oldframe = cent->prev.frame;
ent.backlerp = 1.0f - cl.lerpfrac;

/* md2lite: halve frame indices to map to reduced frame set */
if (ent.model && ent.model->type == mod_alias && ent.model->anim_speed_scale > 1)
{
    int scale = ent.model->anim_speed_scale;
    ent.frame /= scale;
    ent.oldframe /= scale;
}
```

(Lugar: después de `ent.backlerp = 1.0f - cl.lerpfrac;`, línea ~135)

#### Casos cubiertos por este cambio:

| Caso | Comportamiento original | Con md2lite |
|------|------------------------|-------------|
| `EF_ANIM_ALL` | `ent.frame = autoanim` (avanza cada 500ms) | `ent.frame = autoanim/2` (avanza cada 1000ms) |
| `EF_ANIM_ALLFAST` | `ent.frame = cl.time/100` (cada 100ms) | `ent.frame = (cl.time/100)/2` (cada 200ms) |
| Server frame | `ent.frame = s1->frame` | `ent.frame = s1->frame/2` |
| Weapon frame | `ent.frame = ps->gunframe` | `ent.frame = ps->gunframe/2` |

**Nota**: `EF_ANIM01` y `EF_ANIM23` son usados solo por `func_button` (modelos brush/BSP), no por MD2. El chequeo `ent.model->type == mod_alias` los excluye automáticamente.

### 3.5 Frame clamping (sin cambios)
El clamping existente en los renderers ya maneja `frame >= num_frames`:
- `gl1_mesh.c`: `if (e->frame >= paliashdr->num_frames) e->frame = 0;`
- `sw_alias.c`: `if (thisframe >= pmdl->num_frames) thisframe = 0;`

Con md2lite, `num_frames` es la mitad, pero `ent.frame /= 2` garantiza que el índice esté siempre en rango.

---

## 4. Archivos modificados/creados

| Archivo | Acción | Cambio |
|---------|--------|--------|
| `stuff/dreamcast/tools/python/cook_md2lite.py` | **CREAR** | Script de precocinado |
| `stuff/dreamcast/tools/python/makroncast.py` | MODIFICAR | Agregar flags `cook --md2lite` y `sync --md2lite` |
| `stuff/dreamcast/tools/python/assets_sync.py` | MODIFICAR | Agregar handler para `--md2lite` |
| `stuff/dreamcast/tools/python/build.py` | MODIFICAR | Agregar `"md2lite": True` a la build list |
| `yquake2/src/common/header/files.h` | MODIFICAR | +1 línea: `#define IDMD2LITE_HEADER` |
| `src/client/refresh/r_shared.h` | MODIFICAR | +1 línea: `int anim_speed_scale` |
| `src/client/refresh/r_model.c` | MODIFICAR | Modificar dispatch de carga |
| `yquake2/src/client/cl_entities.c` | MODIFICAR | +8 líneas: ajuste de frames |

---

## 5. Ahorro real de RAM

Medido sobre **119 modelos MD2** de baseq2 completo (monstruos, armas, objetos, gibs, naves, items).

### Tabla por archivo

| Archivo | Verts | Frames | FrameSz | FrameData | FData% | Original | MD2 Lite | Ahorro | Ahorro% |
|---------|------:|-------:|--------:|----------:|-------:|---------:|---------:|-------:|--------:|
| models/deadbods/dude/tris.md2 | 209 | 6 | 876 | 5.1K | 27.8% | 18.4K | 15.9K | 2.6K | 13.9% |
| models/items/adrenal/tris.md2 | 36 | 1 | 184 | 0.2K | 7.0% | 2.6K | 2.6K | 0.0K | 0.0% |
| models/items/ammo/bullets/medium/tris.md2 | 8 | 1 | 72 | 0.1K | 10.4% | 0.7K | 0.7K | 0.0K | 0.0% |
| models/items/ammo/cells/medium/tris.md2 | 12 | 1 | 88 | 0.1K | 9.0% | 1.0K | 1.0K | 0.0K | 0.0% |
| models/items/ammo/grenades/medium/tris.md2 | 32 | 1 | 168 | 0.2K | 7.4% | 2.2K | 2.2K | 0.0K | 0.0% |
| models/items/ammo/mines/tris.md2 | 16 | 1 | 104 | 0.1K | 8.4% | 1.2K | 1.2K | 0.0K | 0.0% |
| models/items/ammo/nuke/tris.md2 | 18 | 1 | 112 | 0.1K | 8.0% | 1.4K | 1.4K | 0.0K | 0.0% |
| models/items/ammo/rockets/medium/tris.md2 | 12 | 1 | 88 | 0.1K | 8.7% | 1.0K | 1.0K | 0.0K | 0.0% |
| models/items/ammo/shells/medium/tris.md2 | 8 | 1 | 72 | 0.1K | 10.8% | 0.6K | 0.6K | 0.0K | 0.0% |
| models/items/ammo/slugs/medium/tris.md2 | 28 | 1 | 152 | 0.1K | 7.4% | 2.0K | 2.0K | 0.0K | 0.0% |
| models/items/armor/body/tris.md2 | 113 | 1 | 492 | 0.5K | 5.9% | 8.1K | 8.1K | 0.0K | 0.0% |
| models/items/armor/combat/tris.md2 | 92 | 1 | 408 | 0.4K | 5.8% | 6.8K | 6.8K | 0.0K | 0.0% |
| models/items/armor/effect/tris.md2 | 8 | 1 | 72 | 0.1K | 11.5% | 0.6K | 0.6K | 0.0K | 0.0% |
| models/items/armor/jacket/tris.md2 | 96 | 1 | 424 | 0.4K | 6.0% | 7.0K | 7.0K | 0.0K | 0.0% |
| models/items/armor/screen/tris.md2 | 116 | 1 | 504 | 0.5K | 5.8% | 8.4K | 8.4K | 0.0K | 0.0% |
| models/items/armor/shard/tris.md2 | 12 | 1 | 88 | 0.1K | 9.4% | 0.9K | 0.9K | 0.0K | 0.0% |
| models/items/armor/shield/tris.md2 | 164 | 1 | 696 | 0.7K | 6.0% | 11.3K | 11.3K | 0.0K | 0.0% |
| models/items/band/tris.md2 | 158 | 1 | 672 | 0.7K | 5.4% | 12.2K | 12.2K | 0.0K | 0.0% |
| models/items/breather/tris.md2 | 194 | 1 | 816 | 0.8K | 5.6% | 14.2K | 14.2K | 0.0K | 0.0% |
| models/items/c_head/tris.md2 | 40 | 1 | 200 | 0.2K | 5.1% | 3.8K | 3.8K | 0.0K | 0.0% |
| models/items/enviro/tris.md2 | 244 | 1 | 1016 | 1.0K | 5.6% | 17.9K | 17.9K | 0.0K | 0.0% |
| models/items/healing/large/tris.md2 | 8 | 1 | 72 | 0.1K | 11.5% | 0.6K | 0.6K | 0.0K | 0.0% |
| models/items/healing/medium/tris.md2 | 8 | 1 | 72 | 0.1K | 11.5% | 0.6K | 0.6K | 0.0K | 0.0% |
| models/items/healing/stimpack/tris.md2 | 36 | 1 | 184 | 0.2K | 7.0% | 2.6K | 2.6K | 0.0K | 0.0% |
| models/items/invulner/tris.md2 | 124 | 1 | 536 | 0.5K | 5.8% | 9.0K | 9.0K | 0.0K | 0.0% |
| models/items/keys/data_cd/tris.md2 | 44 | 1 | 216 | 0.2K | 7.3% | 2.9K | 2.9K | 0.0K | 0.0% |
| models/items/keys/key/tris.md2 | 28 | 1 | 152 | 0.1K | 7.2% | 2.1K | 2.1K | 0.0K | 0.0% |
| models/items/keys/pass/tris.md2 | 40 | 1 | 200 | 0.2K | 7.0% | 2.8K | 2.8K | 0.0K | 0.0% |
| models/items/keys/power/tris.md2 | 128 | 1 | 552 | 0.5K | 6.2% | 8.7K | 8.7K | 0.0K | 0.0% |
| models/items/keys/pyramid/tris.md2 | 66 | 1 | 304 | 0.3K | 6.3% | 4.7K | 4.7K | 0.0K | 0.0% |
| models/items/keys/red_key/tris.md2 | 28 | 1 | 152 | 0.1K | 7.2% | 2.1K | 2.1K | 0.0K | 0.0% |
| models/items/keys/spinner/tris.md2 | 65 | 1 | 300 | 0.3K | 7.0% | 4.2K | 4.2K | 0.0K | 0.0% |
| models/items/keys/target/tris.md2 | 108 | 1 | 472 | 0.5K | 6.3% | 7.3K | 7.3K | 0.0K | 0.0% |
| models/items/mega_h/tris.md2 | 22 | 1 | 128 | 0.1K | 5.9% | 2.1K | 2.1K | 0.0K | 0.0% |
| models/items/pack/tris.md2 | 114 | 1 | 496 | 0.5K | 6.5% | 7.4K | 7.4K | 0.0K | 0.0% |
| models/items/quaddama/tris.md2 | 78 | 1 | 352 | 0.3K | 6.6% | 5.2K | 5.2K | 0.0K | 0.0% |
| models/items/silencer/tris.md2 | 42 | 1 | 208 | 0.2K | 6.8% | 3.0K | 3.0K | 0.0K | 0.0% |
| models/monsters/berserk/tris.md2 | 322 | 244 | 1328 | 316.4K | 93.7% | 337.7K | 179.5K | 158.2K | 46.8% |
| models/monsters/bitch/tris.md2 | 344 | 288 | 1416 | 398.2K | 94.7% | 420.3K | 221.2K | 199.1K | 47.4% |
| models/monsters/boss1/tris.md2 | 936 | 254 | 3784 | 938.6K | 94.3% | 995.0K | 525.7K | 469.3K | 47.2% |
| models/monsters/boss2/tris.md2 | 911 | 181 | 3684 | 651.2K | 92.0% | 708.1K | 384.3K | 323.8K | 45.7% |
| models/monsters/boss3/jorg/tris.md2 | 686 | 188 | 2784 | 511.1K | 92.3% | 553.5K | 298.0K | 255.6K | 46.2% |
| models/monsters/boss3/rider/tris.md2 | 493 | 491 | 2012 | 964.7K | 97.0% | 995.0K | 513.6K | 481.4K | 48.4% |
| models/monsters/brain/tris.md2 | 337 | 222 | 1388 | 300.9K | 93.5% | 322.0K | 171.5K | 150.5K | 46.7% |
| models/monsters/commandr/head/tris.md2 | 52 | 1 | 248 | 0.2K | 6.6% | 3.7K | 3.7K | 0.0K | 0.0% |
| models/monsters/commandr/tris.md2 | 381 | 25 | 1564 | 38.2K | 61.5% | 62.1K | 43.8K | 18.3K | 29.5% |
| models/monsters/flipper/tris.md2 | 308 | 160 | 1272 | 198.8K | 91.0% | 218.5K | 119.1K | 99.4K | 45.5% |
| models/monsters/float/tris.md2 | 230 | 248 | 960 | 232.5K | 94.4% | 246.4K | 130.1K | 116.2K | 47.2% |
| models/monsters/flyer/tris.md2 | 215 | 151 | 900 | 132.7K | 91.0% | 145.8K | 79.9K | 65.9K | 45.2% |
| models/monsters/gladiatr/tris.md2 | 342 | 90 | 1408 | 123.8K | 85.2% | 145.3K | 83.4K | 61.9K | 42.6% |
| models/monsters/gunner/tris.md2 | 329 | 209 | 1356 | 276.8K | 92.8% | 298.2K | 160.5K | 137.7K | 46.2% |
| models/monsters/hover/tris.md2 | 296 | 205 | 1224 | 245.0K | 92.8% | 264.0K | 142.1K | 121.9K | 46.2% |
| models/monsters/infantry/tris.md2 | 240 | 207 | 1000 | 202.1K | 92.6% | 218.3K | 117.7K | 100.6K | 46.1% |
| models/monsters/insane/tris.md2 | 315 | 282 | 1300 | 358.0K | 94.5% | 378.9K | 199.9K | 179.0K | 47.2% |
| models/monsters/medic/tris.md2 | 354 | 237 | 1456 | 337.0K | 93.6% | 360.0K | 192.2K | 167.8K | 46.6% |
| models/monsters/mutant/tris.md2 | 318 | 149 | 1312 | 190.9K | 90.0% | 212.0K | 117.2K | 94.8K | 44.7% |
| models/monsters/parasite/segment/tris.md2 | 15 | 1 | 100 | 0.1K | 8.3% | 1.2K | 1.2K | 0.0K | 0.0% |
| models/monsters/parasite/tip/tris.md2 | 7 | 1 | 68 | 0.1K | 11.9% | 0.6K | 0.6K | 0.0K | 0.0% |
| models/monsters/parasite/tris.md2 | 287 | 118 | 1188 | 136.9K | 88.4% | 154.9K | 86.5K | 68.4K | 44.2% |
| models/monsters/soldier/tris.md2 | 227 | 475 | 948 | 439.7K | 96.6% | 455.3K | 235.9K | 219.4K | 48.2% |
| models/monsters/tank/tris.md2 | 405 | 294 | 1660 | 476.6K | 94.9% | 502.1K | 263.8K | 238.3K | 47.5% |
| models/objects/banner/tris.md2 | 102 | 16 | 448 | 7.0K | 53.4% | 13.1K | 9.6K | 3.5K | 26.7% |
| models/objects/barrels/tris.md2 | 92 | 4 | 408 | 1.6K | 21.7% | 7.4K | 6.6K | 0.8K | 10.8% |
| models/objects/black/tris.md2 | 324 | 19 | 1336 | 24.8K | 58.6% | 42.3K | 30.5K | 11.7K | 27.8% |
| models/objects/bomb/tris.md2 | 37 | 1 | 188 | 0.2K | 6.8% | 2.7K | 2.7K | 0.0K | 0.0% |
| models/objects/debris1/tris.md2 | 12 | 1 | 88 | 0.1K | 9.0% | 1.0K | 1.0K | 0.0K | 0.0% |
| models/objects/debris2/tris.md2 | 4 | 1 | 56 | 0.1K | 11.9% | 0.5K | 0.5K | 0.0K | 0.0% |
| models/objects/debris3/tris.md2 | 14 | 1 | 96 | 0.1K | 9.6% | 1.0K | 1.0K | 0.0K | 0.0% |
| models/objects/dmspot/tris.md2 | 15 | 1 | 100 | 0.1K | 8.7% | 1.1K | 1.1K | 0.0K | 0.0% |
| models/objects/explode/tris.md2 | 26 | 5 | 144 | 0.7K | 27.7% | 2.5K | 2.3K | 0.3K | 11.1% |
| models/objects/flash/tris.md2 | 26 | 2 | 144 | 0.3K | 14.3% | 2.0K | 1.8K | 0.1K | 7.1% |
| models/objects/gibs/arm/tris.md2 | 49 | 1 | 236 | 0.2K | 6.4% | 3.6K | 3.6K | 0.0K | 0.0% |
| models/objects/gibs/bone/tris.md2 | 36 | 1 | 184 | 0.2K | 7.1% | 2.5K | 2.5K | 0.0K | 0.0% |
| models/objects/gibs/bone2/tris.md2 | 39 | 1 | 196 | 0.2K | 6.6% | 2.9K | 2.9K | 0.0K | 0.0% |
| models/objects/gibs/chest/tris.md2 | 70 | 1 | 320 | 0.3K | 3.9% | 8.1K | 8.1K | 0.0K | 0.0% |
| models/objects/gibs/gear/tris.md2 | 20 | 1 | 120 | 0.1K | 8.6% | 1.4K | 1.4K | 0.0K | 0.0% |
| models/objects/gibs/head/tris.md2 | 55 | 1 | 260 | 0.3K | 6.7% | 3.8K | 3.8K | 0.0K | 0.0% |
| models/objects/gibs/head2/tris.md2 | 55 | 1 | 260 | 0.3K | 6.6% | 3.8K | 3.8K | 0.0K | 0.0% |
| models/objects/gibs/leg/tris.md2 | 43 | 1 | 212 | 0.2K | 6.6% | 3.1K | 3.1K | 0.0K | 0.0% |
| models/objects/gibs/skull/tris.md2 | 32 | 1 | 168 | 0.2K | 7.0% | 2.3K | 2.3K | 0.0K | 0.0% |
| models/objects/gibs/sm_meat/tris.md2 | 26 | 11 | 144 | 1.5K | 50.8% | 3.0K | 2.3K | 0.7K | 23.1% |
| models/objects/gibs/sm_metal/tris.md2 | 4 | 1 | 56 | 0.1K | 11.9% | 0.5K | 0.5K | 0.0K | 0.0% |
| models/objects/grenade/tris.md2 | 9 | 1 | 76 | 0.1K | 8.0% | 0.9K | 0.9K | 0.0K | 0.0% |
| models/objects/grenade2/tris.md2 | 40 | 1 | 200 | 0.2K | 7.0% | 2.8K | 2.8K | 0.0K | 0.0% |
| models/objects/laser/tris.md2 | 8 | 1 | 72 | 0.1K | 11.5% | 0.6K | 0.6K | 0.0K | 0.0% |
| models/objects/minelite/light1/tris.md2 | 34 | 1 | 176 | 0.2K | 7.1% | 2.4K | 2.4K | 0.0K | 0.0% |
| models/objects/minelite/light2/tris.md2 | 42 | 1 | 208 | 0.2K | 7.0% | 2.9K | 2.9K | 0.0K | 0.0% |
| models/objects/r_explode/tris.md2 | 140 | 49 | 600 | 28.7K | 78.5% | 36.6K | 22.5K | 14.1K | 38.4% |
| models/objects/rocket/tris.md2 | 37 | 1 | 188 | 0.2K | 6.8% | 2.7K | 2.7K | 0.0K | 0.0% |
| models/objects/satellite/tris.md2 | 148 | 39 | 632 | 24.1K | 71.8% | 33.5K | 21.8K | 11.7K | 35.0% |
| models/objects/smoke/tris.md2 | 26 | 4 | 144 | 0.6K | 25.0% | 2.3K | 2.0K | 0.3K | 12.5% |
| models/ships/bigviper/tris.md2 | 148 | 1 | 632 | 0.6K | 6.2% | 10.0K | 10.0K | 0.0K | 0.0% |
| models/ships/strogg1/tris.md2 | 264 | 1 | 1096 | 1.1K | 6.0% | 17.9K | 17.9K | 0.0K | 0.0% |
| models/ships/viper/tris.md2 | 148 | 1 | 632 | 0.6K | 6.2% | 10.0K | 10.0K | 0.0K | 0.0% |
| models/weapons/g_bfg/tris.md2 | 118 | 1 | 512 | 0.5K | 6.3% | 8.0K | 8.0K | 0.0K | 0.0% |
| models/weapons/g_blast/tris.md2 | 101 | 1 | 444 | 0.4K | 6.5% | 6.7K | 6.7K | 0.0K | 0.0% |
| models/weapons/g_chain/tris.md2 | 74 | 1 | 336 | 0.3K | 6.4% | 5.2K | 5.2K | 0.0K | 0.0% |
| models/weapons/g_disint/tris.md2 | 118 | 1 | 512 | 0.5K | 6.3% | 8.0K | 8.0K | 0.0K | 0.0% |
| models/weapons/g_flareg/tris.md2 | 73 | 1 | 332 | 0.3K | 6.3% | 5.2K | 5.2K | 0.0K | 0.0% |
| models/weapons/g_hyperb/tris.md2 | 85 | 1 | 380 | 0.4K | 6.5% | 5.7K | 5.7K | 0.0K | 0.0% |
| models/weapons/g_launch/tris.md2 | 111 | 1 | 484 | 0.5K | 6.2% | 7.6K | 7.6K | 0.0K | 0.0% |
| models/weapons/g_machn/tris.md2 | 77 | 1 | 348 | 0.3K | 6.6% | 5.1K | 5.1K | 0.0K | 0.0% |
| models/weapons/g_rail/tris.md2 | 112 | 1 | 488 | 0.5K | 6.3% | 7.6K | 7.6K | 0.0K | 0.0% |
| models/weapons/g_rocket/tris.md2 | 119 | 1 | 516 | 0.5K | 6.5% | 7.8K | 7.8K | 0.0K | 0.0% |
| models/weapons/g_shotg/tris.md2 | 84 | 1 | 376 | 0.4K | 6.4% | 5.7K | 5.7K | 0.0K | 0.0% |
| models/weapons/g_shotg2/tris.md2 | 115 | 1 | 500 | 0.5K | 6.2% | 7.9K | 7.9K | 0.0K | 0.0% |
| models/weapons/v_bfg/tris.md2 | 193 | 59 | 812 | 46.8K | 79.6% | 58.8K | 35.8K | 23.0K | 39.1% |
| models/weapons/v_blast/tris.md2 | 158 | 56 | 672 | 36.8K | 79.4% | 46.3K | 27.9K | 18.4K | 39.7% |
| models/weapons/v_chain/tris.md2 | 136 | 65 | 584 | 37.1K | 81.5% | 45.5K | 27.2K | 18.2K | 40.1% |
| models/weapons/v_disint/tris.md2 | 193 | 51 | 812 | 40.4K | 77.1% | 52.4K | 32.6K | 19.8K | 37.8% |
| models/weapons/v_flareg/tris.md2 | 188 | 54 | 792 | 41.8K | 77.3% | 54.1K | 33.2K | 20.9K | 38.6% |
| models/weapons/v_handgr/tris.md2 | 213 | 49 | 892 | 42.7K | 75.1% | 56.9K | 36.0K | 20.9K | 36.8% |
| models/weapons/v_hyperb/tris.md2 | 175 | 54 | 740 | 39.0K | 78.4% | 49.8K | 30.2K | 19.5K | 39.2% |
| models/weapons/v_launch/tris.md2 | 208 | 66 | 872 | 56.2K | 80.9% | 69.5K | 41.4K | 28.1K | 40.4% |
| models/weapons/v_machn/tris.md2 | 203 | 50 | 852 | 41.6K | 76.8% | 54.2K | 33.4K | 20.8K | 38.4% |
| models/weapons/v_rail/tris.md2 | 185 | 62 | 780 | 47.2K | 79.8% | 59.2K | 35.6K | 23.6K | 39.9% |
| models/weapons/v_rocket/tris.md2 | 197 | 55 | 828 | 44.5K | 78.1% | 57.0K | 35.1K | 21.8K | 38.3% |
| models/weapons/v_shotg/tris.md2 | 138 | 40 | 592 | 23.1K | 71.5% | 32.4K | 20.8K | 11.6K | 35.7% |
| models/weapons/v_shotg2/tris.md2 | 221 | 62 | 924 | 55.9K | 80.3% | 69.6K | 41.7K | 28.0K | 40.2% |
| **TOTAL (119 modelos)** | | | | | | **9203.4K** | **5155.4K** | **4048.0K** | **44.0%** |

### Notas

- **Modelos con 1 frame** (items, gibs, pickups estáticos): 0% de ahorro. No tienen animación que reducir.
- **Monstruos**: 44-48% de ahorro. Frame data = 90-97% del archivo. Aquí está el impacto real.
- **Armas (v_\*)** : 36-40% de ahorro. Frame data = 70-81% del archivo.
- **Modelos mixtos** (commandr, banner): 14-30%. Tienen menos frames relativo al overhead.
- **Ahorro total en baseq2: ~4.0 MB (44%)**. En un mapa típico cargando ~30 modelos animados: **~1.5-2.0 MB de RAM liberada**.

---

## 6. Trade-offs y mitigaciones

| Aspecto | Evaluación |
|---------|------------|
| **Calidad visual** | La animación tiene la mitad de resolución temporal. El lerp entre frames suaviza la transición. A 30-60fps la diferencia es sutil. |
| **EF_ANIM01/23** | Solo usado por brush models (func_button). Irrelevante para MD2. |
| **Server frame indices non-pares** | `/2` trunca: frames 4 y 5 → ambos mapean a frame 2. Cada pose base se muestra 2 server ticks. Aceptable para port DC. |
| **Modelos con 1 frame** | `/2` = 0. Sin impacto (modelo estático). |

---

### Fórmula de ahorro por modelo
```
ahorro_bytes = (num_frames / 2) × (16 + 4 × num_xyz)
frame_data_pct ≈ 1 - (54 + num_st*4 + num_tris*12 + num_glcmds*4) / ofs_end
```

Para una estimación rápida: el frame data ocupa típicamente **90-97%** del archivo en monstruos, así que el ahorro real ronda el **45-48%** del tamaño original.

---

## 7. Pruebas

1. **Unit (Python)**: Parsear MD2 conocido, verificar que output tiene `num_frames / 2` frames
2. **Visual**: Comparar animación de modelo .md2 vs .md2lite en PC build
3. **Memory**: Verificar `modellist` console command muestra `anim_speed_scale: 2` para modelos lite
4. **Regression**: Asegurar que modelos .md2 normales siguen funcionando (`anim_speed_scale = 1`)
