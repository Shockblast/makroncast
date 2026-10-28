# MCMD2 — Makroncast Compressed MD2 · Spec v1

Contenedor lossless para frames de animación MD2 (id Tech 2, Quake II).
Objetivo: −30/−40% de RAM/disco en modelos animados con reconstrucción
bit-exacta. Todo little-endian. Sin compresión entrópica: solo DPCM
secuencial intra-grupo + VLC de ancho variable.

## Idea

Los frames MD2 se agrupan por nombre (`walk01..walk06` → grupo `walk`).
Dentro de cada grupo, el primer frame se guarda absoluto y el resto como
**delta contra el frame anterior del grupo** (DPCM secuencial, como ADPCM
pero sobre bytes de vértice). Cada componente del delta lleva un código
de longitud variable según magnitud. El `lightnormalindex` se guarda con
1 bit si repite el del frame referencia, 1+8 bits si cambia.

Medido sobre 124 MD2 animados de Quake II: 15,91 → 10,41 MB (−34,6%).

## Layout

```
Header (fijo, 68 B = 17 u32):
  u32 magic      = 'MCMD' (0x444D434D)
  u32 version    = 1
  u32 num_xyz, num_st, num_tris, num_glcmds, num_frames, num_groups
  u32 num_skins, skinwidth, skinheight
  u32 ofs_skins, ofs_groups, ofs_framedir
  u32 ofs_st, ofs_tris, ofs_glcmds, ofs_end

Skins:      num_skins × 64 B (nombres, copiados del MD2)
Grupos:     num_groups × { char name[16]; u32 first; u32 count; }
              first/count = índices en orden original de frames.
              Los frames [first, first+count) pertenecen al grupo.
              Cada grupo es UNA racha contigua: si un nombre reaparece
              más adelante (p. ej. `attak1xx` … `attak3xx` en boss3/rider),
              abre otro grupo con el mismo nombre. El decoder integra por
              rango contiguo desde first.
Framedir:   num_frames × u32 (offset absoluto del frame record)
Geometría:  st (num_st × 4 B), tris (num_tris × 12 B),
            glcmds (num_glcmds × 4 B) — copias verbatim del MD2.
Frames:     records variables (ver abajo).
```

## Frame record

```
u8  kind              0 = ABS (cabeza de grupo), 1 = SEQ (delta)
float scale[3]        (12 B)
float translate[3]    (12 B)
si ABS: u8 raw[num_xyz*4]      (v0,v1,v2,lni por vértice, como MD2)
si SEQ: u32 nbits
        u8  bits[ceil(nbits/8)] (empaquetado MSB-first)
```

Stream SEQ, por vértice `v` en orden (referencia = frame anterior
del grupo ya decodificado):

```
dx = vlc(), dy = vlc(), dz = vlc()
vert[v] = ref[v] + (dx,dy,dz)   (aritmética sobre los bytes 0..255)
flag = bit()
lni[v] = (flag == 0) ? ref_lni[v] : u8()
```

Códigos VLC (two's complement, rangos inclusivos):

```
delta == 0        : `0`
-8..7             : `10`  + 4 bits
-32..31           : `110` + 6 bits
resto (-255..255) : `111` + 9 bits
```

## Versión 2 / perfil Q (lossy acotado)

`version = 2` = todo el fichero usa quantización unificada por grupo:

- La entrada de grupo pasa a 48 B:
  `{ char name[16]; u32 first; u32 count; float qscale[3]; float qtrans[3]; }`
  `qscale = (max-min)/255` por eje sobre la caja unión del grupo en
  unidades mundo (si un eje es degenerado, `qscale = 1.0`, exacto).
  `qtrans` = mínimo de la caja.
- El record de frame NO lleva `scale/translate` propios:
  `u8 kind` + (ABS: `raw[num_xyz*4]` | SEQ: `u32 nbits + bits`).
  Los deltas se calculan en la rejilla unificada (requantizado con
  `round` + clamp 0..255). El decoder devuelve `qscale/qtrans` del grupo.
- Ahorro extra medido: ~24 B × num_frames + mejor encaje VLC (~+5–8%,
  total ~40%). Error medido peor caso: 0,8 u mundo (típico ~0,1 u).
- `verify` en v2 no hace memcmp: reporta error mundo máximo y falla si
  supera el cap (`--maxerr`, defecto 1,0 u).
- `--q` del encoder NO fuerza Q: construye v1 y v2 y se queda con el
  mejor **por fichero** (sin cambios de formato). Q pierde cuando hay
  gran movimiento con bboxes cambiantes (armas, rider): la rejilla v1
  se adapta por frame y la unión gruesa infla los deltas. Medido:
  32 ficheros eligen Q, 166 v1; total 34,9% (v1 solo: 32,7%).
- Micro-opt aparcada: `scale/translate` en float16 (−12 B/frame, ~2%
  catálogo). No compensa el código de conversión; revisitar si la RAM
  lo exige.

## Reglas

- El orden de frames es el original del MD2. `first` de cada grupo
  apunta a un ABS; todo no-cabeza es SEQ.
- `nbits` cuenta bits útiles; el relleno a byte es cero.
- Decodificar el frame N exige integrar desde la cabeza de su grupo
  (coste O(distancia)). Playback secuencial = 1 paso por frame.
- Si el MCMD2 resultante ≥ MD2 original, el cook debe conservar el MD2
  (hay 4–5 modelos enanos donde el VLC expande, p. ej. `deadbods/dude`).
- v1 no toca geometría, skins ni glcmds: el ahorro viene solo de frames
  (~92–97% del fichero en la práctica).
