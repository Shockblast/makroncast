# Investigación: crash de audio en Dreamcast — assert de mutex (ALdc + KOS)

> Estado: **RESUELTO — fix aplicado en `al_dc.c` (workaround, opción 3).**
> Fecha: 2026-08-24 (investigación) / 2026-09-04 (fix).
> Herramientas: Flycast (log), `sh-elf-addr2line` sobre `build/makroncast_dc_gl_debug.elf`,
> `git fetch` del upstream de KallistiOS y de ALdc (simulant/aldc).

## Síntoma

Al iniciar el sonido en Dreamcast, el sistema aborta inmediatamente después de imprimir:

```
Sound Backend: Initializing Bridge...
Snd_OpenAL_DC: Initializing ALDC...
```

con:

```
*** ASSERTION FAILURE ***
Assertion "m->holder == thd && m->count > 0" failed at mutex.c:184 in `mutex_unlock'
```

Es un assert del kernel de KallistiOS (`kernel/thread/mutex.c`). No es un crash de corrupción de
memoria: es una condición de protocolo de mutex violada.

## Stack trace resuelto (`sh-elf-addr2line -i`)

```
mutex_unlock              kernel/thread/mutex.c:186        <- aborta aquí
alInitDevices             kos-ports/libAL src/context.c:115  (init_spu)
alInitDevices             kos-ports/libAL src/context.c:105  (_alInitDevices)
alcOpenDevice             kos-ports/libAL src/context.c:569  (ThreadCreate/init)
SND_Init                  src/backends/sound/AL/al_dc.c:36   (alcOpenDevice)
Backend_Snd_Init          src/backends/sound/snd_main.c:23
S_Init                    src/client/sound/sound.c:1664
CL_Init                   src/client/cl_main.c:974
Qcommon_Init              src/common/frame.c:367
main                      src/backends/os/main_dc.c:155
arch_main                 kernel/arch/dreamcast/kernel/init.c:319
```

## Causa raíz

Cadena de llamadas:

1. `SND_Init()` (`al_dc.c:36`) → `alcOpenDevice(NULL)`.
2. `alcOpenDevice` llama `_alInitDevices()` (`context.c:105`).
3. `_alInitDevices` llama `init_spu()` (`context.c:115`).
4. En la variante Dreamcast, `init_spu()` de ALdc (`platform.c`, bloque `_arch_dreamcast`):

   ```c
   void init_spu() {
       snd_init();                // KOS: carga el driver ARM a la AICA
       snd_sh4_to_aica_start();   // <-- mutex_unlock SIN haber bloqueado antes
   }
   ```

5. `snd_sh4_to_aica_start()` de KOS (`kernel/arch/dreamcast/sound/snd_iface.c`):

   ```c
   void snd_sh4_to_aica_start(void) {
       g2_write_32(... process_ok ..., 1);
       mutex_unlock(&queue_proc_mutex);     // <-- AQUÍ
   }
   ```

6. `queue_proc_mutex` se declara como un mutex **estático nunca bloqueado**:

   ```c
   static mutex_t queue_proc_mutex = MUTEX_INITIALIZER;   // { MUTEX_TYPE_NORMAL, NULL, 0 }
   ```

   Es decir `holder = NULL`, `count = 0`.

7. `mutex_unlock` aborta con `assert(m->holder == thd && m->count > 0)`:
   - `holder` es `NULL` (el mutex jamás fue tomado), y `count` es `0`.
   - Ningún hilo puede ser "el holder", así que la aserción falla siempre.

### Diseño que ALdc viola

El contrato de KOS asume que `snd_sh4_to_aica_stop()` toma `queue_proc_mutex` y que
`snd_sh4_to_aica_start()` lo libera (patrón stop/start emparejado):

```c
void snd_sh4_to_aica_stop(void) {
    mutex_lock(&queue_proc_mutex);
    g2_write_32(... process_ok ..., 0);
}
```

ALdc llama a `snd_sh4_to_aica_start()` **directamente**, sin haber llamado antes a `stop()`,
intentando desbloquear un mutex que nunca se bloqueó. En KOS con asserts estrictos
("pristine" v2.3.0), esto aborta el sistema.

### Por qué funciona en PC

El backend PC de ALdc no pasa por `init_spu()`/KOS; usa OpenAL nativo del sistema. Este camino
solo existe en Dreamcast.

## ¿Actualizar KallistiOS arregla el crash? — NO

Se hizo `git fetch origin` en el clon de KallistiOS (upstream GitHub) y se comparó la revisión
del contenedor contra el master actual:

| Punto | Valor |
|-------|-------|
| Revisión del contenedor | `1c6398f` (`kos-chain: Fix parallel libgcc build race...`) |
| Master tras fetch | `c22f26c9` (al día, 0 commits detrás) |
| Commits entre ambos | 29 |
| Commits tocando `kernel/arch/dreamcast/sound/` | 0 |
| Commits tocando `kernel/thread/` (mutex.c) | 0 |

Los 29 commits entre `1c6398f..HEAD` son de `browse`, `dcload`, `kos-chain` (toolchain), `pvr`
y `treewide` (headers). **Ninguno** toca el subsistema de audio/AICA ni el código de mutex.

Además, en el master actual `snd_sh4_to_aica_start()` sigue haciendo el `mutex_unlock` sin
bloquear primero el mutex. **Actualizar KOS del contenedor no resolverá este crash.**

### ALdc upstream tampoco tiene fix

`git fetch origin` en el clon de ALdc (`https://gitlab.com/simulant/aldc.git`, rama `main`):
- Ya está al día (0 commits detrás).
- `init_spu()` DC (`src/platform.c`) sigue llamando `snd_sh4_to_aica_start()` directamente.
- Los últimos cambios en `platform.c` son de PSP/estéreo/panning, nada del problema del mutex.

## Conclusión

El bug vive en ALdc (biblioteca externa de kos-ports, enlazada con `-lAL`). No hay fix aguas
arriba (ni KOS ni ALdc). El arreglo debe hacerse en ALdc.

## Opciones de arreglo (pendiente de decisión)

1. **Parchear ALdc `init_spu()` DC (recomendado)** — balancear el mutex:
   ```c
   void init_spu() {
       snd_init();
       snd_sh4_to_aica_stop();    // toma queue_proc_mutex
       snd_sh4_to_aica_start();   // lo libera -> mutex_unlock válido
   }
   ```
   Luego reconstruir `libAL.a` del port y relinkear makroncast.

2. **Parchear KOS `snd_iface.c`** — hacer `snd_sh4_to_aica_start()` robusto (p. ej. solo
   `mutex_unlock` si `mutex_is_locked()`). Más invasivo: cambia el toolchain y afecta a todo
   lo que use el driver de sonido de KOS.

3. **Alternativa sin tocar ALdc** — investigar si es evitable desde el lado makroncast
   (`al_dc.c`), p. ej. precargando el driver de sonido de KOS para que el estado del mutex sea
   correcto antes de `alcOpenDevice`.

## Decisión (2026-09-04): opción 3 aplicada

Se eligió el workaround en el lado makroncast **sin tocar el toolchain** (contenedor KOSAIO
efímero, patch en biblioteca externa difícil de persistir).

**Cambio en `src/backends/sound/AL/al_dc.c` `SND_Init()`:**

```c
#include <dc/sound/sound.h>
...
snd_sh4_to_aica_stop();   // pre-bloquea queue_proc_mutex
al_device = alcOpenDevice(NULL);
```

- `snd_sh4_to_aica_stop()` → `mutex_lock(&queue_proc_mutex)` (holder=hilo actual, count=1).
- `alcOpenDevice` → ALdc `init_spu()` → `snd_init()` (no toca el mutex) →
  `snd_sh4_to_aica_start()` → `mutex_unlock` ahora es válido (mismo hilo, count>0).
- El mutex queda balanceado; el driver ARM ya fija `process_ok=1` en boot
  (`arm/main.c:201`), así que el estado final de la cola es correcto.
- En rutas de fallo posteriores a `init_spu`, ALdc ya hizo su `start()`, así que no queda
  lock colgando.

**Riesgo asumido:** el fix depende de la secuencia interna de ALdc
(`alcOpenDevice → _alInitDevices → init_spu → snd_sh4_to_aica_start`). Si ALdc se arregla
upstream (p. ej. emparejando `stop()`+`start()`, opción 1), este pre-lock quedaría colgando:
quitar la línea 41 de `al_dc.c` y re-testear.

## Seguimiento (2026-09-04): crashes y lentitud posteriores al fix del mutex

Una vez el audio inicializaba (fix anterior), aparecieron nuevos problemas que se
investigaron y resolvieron:

### Crash 2: `source_queue_at` (private.h:180) — durante las cinemáticas

```
Assertion "i < MAX_BUFFERS_PER_QUEUE" failed at src/private.h:180 in `source_queue_at'
```

**Causa:** `AL_RawSamples` (`al_shared.c`) encolaba un buffer nuevo en `al_music_source`
por cada chunk de audio del RoQ **sin desencolar nunca los ya reproducidos**. La cola de ALdc
(`MAX_BUFFERS_PER_QUEUE = 8`) se desborda y su iterador (`queue_index`) se pasa del tamaño
(el reset `== source_queue_size` no dispara mientras la cola crece) → assert.

**Fix:** streaming acotado en `AL_RawSamples` — antes de encolar, desencolar (`AL_BUFFERS_PROCESSED`)
y borrar los buffers ya reproducidos. Es la misma disciplina que el streaming de música.

### Crash 3 (potencial) + lentitud en gameplay: `AL_BUFFERS_QUEUED` no soportado por ALdc

`MUS_Update` / `flush_buffers` (`music_main.c`) consultaban `alGetSourcei(AL_BUFFERS_QUEUED)`,
que **ALdc no implementa** (devuelve `AL_INVALID_ENUM` sin escribir el valor). El `queued`
quedaba con basura de pila: el bucle `while (queued < 4)` podía decodificar y encolar
varios chunks de ADPCM (hasta 4×16KB) **cada frame** → SH-4 saturado (juego lento) y riesgo
de desbordar la cola de ALdc igual que en el crash 2.

**Fix:** contador `al_music_queued` mantenido por makroncast (al_shared.c + music_main.c),
que sustituye a `AL_BUFFERS_QUEUED`. `flush_buffers` ahora hace `alSourceStop` primero
(lo que marca todos los buffers como procesados) y desencola `al_music_queued` buffers.

### Sin sonidos en gameplay: `s_numchannels == 0` en DC + `AL_Platform_Update` no-op

- `s_numchannels` solo se fijaba en el backend PC (`al_pc.c:1337`). En DC quedaba en 0 →
  `S_PickChannel()` nunca encontraba canal → ningún SFX.
- `AL_Platform_Update` era un no-op en DC → el driver por-frame (que en PC procesa la lista de
  `playsound_t` pendientes vía `S_IssuePlaysound`, gestiona canales, espacializa, añade
  loopsounds y llama `Music_Stream()`) nunca se ejecutaba → ni SFX ni música en gameplay.
  De ahí que `S_IssuePlaysound`/`AL_PlayChannel` ni siquiera se linkearan en DC (gc-sections).

**Fix:** se portó el driver por-frame de `al_pc.c` a `al_dc.c` (sin extensiones EFX):
- `SND_Init` fija `s_numchannels = generated_sources`.
- `AL_PlayChannel` / `AL_StopChannel` / `AL_Spatialize` (fuentes por canal `al_sources[]`).
- `AL_FindLoopingSound` / `AL_AddLoopSounds` / `AL_IssuePlaysounds`.
- `AL_Platform_Update` implementado (gestión de canales + loopsounds + `Music_Stream` +
  `AL_IssuePlaysounds`).

**Nota ALdc:** `alDistanceModel`, doppler, reverb y EFX no están implementados en ALdc; la
atenuación usa el modelo por defecto de ALdc (`AL_INVERSE_DISTANCE_CLAMPED`). El límite de 64
voces de la AICA degrada con gracia (`_alPlayEntry` no asigna canal y marca STOPPED).

### Archivos tocados (2026-09-04)

| Archivo | Cambio |
|---|---|
| `src/backends/sound/AL/al_common.h` | `extern int al_music_queued` |
| `src/backends/sound/AL/al_shared.c` | `AL_RawSamples` streaming acotado; define `al_music_queued` |
| `src/backends/sound/music/music_main.c` | `flush_buffers`/`MUS_Update` usan `al_music_queued` |
| `src/backends/sound/AL/al_dc.c` | `s_numchannels`; `AL_PlayChannel`/`AL_StopChannel`/`AL_Spatialize`; `AL_FindLoopingSound`/`AL_AddLoopSounds`/`AL_IssuePlaysounds`; `AL_Platform_Update` real |

## Referencias

- `kos-ports/libAL/dist/libAL-1.0.0/src/context.c` — `_alInitDevices` / `init_spu` / `alcOpenDevice`.
- `kos-ports/libAL/dist/libAL-1.0.0/src/platform.c` — `init_spu` (variante `_arch_dreamcast`).
- `KallistiOS/kernel/arch/dreamcast/sound/snd_iface.c` — `snd_sh4_to_aica_start` / `queue_proc_mutex`.
- `KallistiOS/kernel/thread/mutex.c` — `mutex_unlock` (assert línea 186/184).
- `KallistiOS/include/kos/mutex.h` — `MUTEX_INITIALIZER { NORMAL, NULL, 0 }`.
