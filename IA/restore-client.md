# Restore Client: Tier 3 → Tier 4 Conversion Plan

## Problema detectado

Los Tier 3 proxies (que incluyen el fuente yquake2 con `#define`/`#undef`) dejan **arrays renombrados muertos en BSS**. Esto contrarresta parte del ahorro logrado.

### Dead BSS de los proxies actuales

| Proxy | Dead BSS | Causa | Vivo o muerto |
|---|---|---|---|
| `cl_main.c` | ~115 KB | `yq_cl` (client_state_t) | Muerto (código original nunca llamado) |
| `cl_view.c` | ~40 KB | `yq_r_particles[1024]` | Muerto |
| `cl_particles.c` | ~120 KB | `yq_particles[1024]` + `yq_cl_numparticles` | Muerto |
| `cmdparser.c` | ~64 KB | `yq_cmd_text_buf[32768]` + `yq_defer_text_buf[32768]` | Muerto |
| **Total** | **~339 KB** | | |

## Solución: Tier 4 (Full Module Replacement)

Convertir los proxies a archivos independientes que **no incluyen** el fuente yquake2. Esto elimina los arrays renombrados muertos porque ya no se compila el original.

### Archivos candidatos a Tier 4

| Archivo | Líneas actuales | Esfuerzo | Dead BSS a recuperar |
|---|---|---|---|
| `src/client/cl_particles.c` | 50 (proxy) + 294 (yquake2) = 344 | **Bajo** (~50 líneas nuevas) | **120 KB** |
| `src/client/cl_view.c` | 261 (proxy) + 658 (yquake2) = 919 | **Medio** (~260 líneas) | **40 KB** |
| `src/client/cl_main.c` | 122 (proxy) + 1,044 (yquake2) = 1,166 | **Alto** (~1,166 líneas) | **115 KB** |
| `src/common/cmdparser.c` | 45 (proxy) + 240 (yquake2) = 285 | **Bajo** (~50 líneas) | **64 KB** |

### Archivos que NO necesitan cambio

| Proxy | Dead BSS | Motivo |
|---|---|---|
| `cl_console.c` | ~0 B | Solo 1 función override, dead BSS despreciable |
| `cl_entities.c` | ~0 B | Usa linker wrap, no `#define` de variables |
| `cl_input.c` | ~0 B | Solo renombra funciones, sin variables estáticas |
| `cl_keyboard.c` | ~0 B | Igual |
| `cl_screen.c` | ~0 B | 8 funciones override, sin variables estáticas grandes |
| `sv_main.c` | ~0 B | Solo renombra funciones |
| `shared.c` | ~0 B | 1 función override |

### Estrategia

1. **`cl_particles.c`** (ya Tier 4 casi, solo necesita no incluir yquake2)
2. **`cmdparser.c`** (pequeño, fácil)
3. **`cl_view.c`** (mediano, ya tenemos el override listo)
4. **`cl_main.c`** (grande, requiere cuidado con externs en client.h)

## Pendientes

### `cl_parse_entities` (84 KB BSS)

`entity_state_t cl_parse_entities[MAX_PARSE_ENTITIES]` declarado en `yquake2/src/client/cl_main.c:97`, usado como buffer circular en ~10 archivos.

**No se puede mover aisladamente** porque la definición está en el mismo archivo que `client_state_t cl`. Para sacarlo de BSS, requiere Tier 4 de `cl_main.c` completo (junto con `cl`).

**Ahorro combinado:** 199 KB (115 KB de `cl` + 84 KB de `cl_parse_entities`).
**Dificultad:** Alta (~1,166 líneas, cambio de `.` a `->` en todo el archivo, cambio de `extern` en `client.h`).

### BSS en standby (~253 KB)

| Símbolo | BSS | Motivo |
|---|---|---|
| `client_state_t cl` | 115 KB | Requiere Tier 4 de cl_main.c |
| `cl_parse_entities[1024]` | 84 KB | Mismo archivo que `cl` |
| `server_t sv` | 92 KB | Requiere Tier 4 o cambio de extern en server.h |
| `server_static_t svs` | 46 KB | Mismo archivo que `sv` |

## Ahorro proyectado total

| Etapa | BSS |
|---|---|
| Actual | 772,384 |
| + cl_particles.c Tier 4 | ~652,000 |
| + cmdparser.c Tier 4 | ~588,000 |
| + cl_view.c Tier 4 | ~548,000 |
| + cl_main.c Tier 4 (con cl + cl_parse_entities) | ~349,000 |
| + server_t / svs | ~253,000 |
| **Proyectado (todo Tier 4)** | **~349,000 (89% ↓) sin servidor** |
| | **~253,000 (92% ↓) completo** |

## Nota sobre `cl_main.c` Tier 4

Si se convierte `cl_main.c` a Tier 4, el `extern client_state_t cl;` en `client.h` DEBE cambiarse a `extern client_state_t *cl;` y todos los `cl.xxx` en el código DEBEN cambiarse a `cl->xxx`. Esto afecta a todo el codebase del cliente.

**Alternativa:** mantener `cl_main.c` como Tier 3, aceptando los 115 KB de dead BSS, y solo hacer Tier 4 de los otros 3 archivos. El ahorro sería ~224 KB en vez de ~423 KB, pero sin tocar client.h.
