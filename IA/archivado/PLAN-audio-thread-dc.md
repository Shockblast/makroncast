# PLAN — Thread de audio dedicado (Dreamcast)

> Estado: plan de implementación, sin codificar (2026-10-21).
> Contexto: el audio se desync con `busywait 1/2` pero no con `0`.
> `s_updaterate` (tope de `S_Update`/s, default 60) se probó hasta 10
> sin efecto ⇒ no es tasa, es contención: el hilo device interno de
> ALdc y el main pelean el mismo mutex por cada llamada AL, y el main
> en spin apenas lo suelta. `s_updaterate`/`vid_maxfps` no crean ventanas
> sin contención, el sleep de 5 ms sí.

## Objetivo

Sacar `S_Update` del main loop a un hilo KOS propio con su cadencia
(`thd_sleep` entre ticks). El main deja de llamar AL casi por completo
(cero contención desde ese lado) y mantiene el spin libre → FPS intactos.
Solo Dreamcast (`#ifdef PLATFORM_DC`); PC queda idéntico.

## API KOS verificada (reference/KallistiOS/include/kos/)

- `kthread_t *thd_create(bool detach, void *(*routine)(void *), void *param)` (`thread.h:402`)
- `int thd_join(kthread_t *thd, void **value_ptr)`, `void thd_pass(void)`, `void thd_sleep(unsigned ms)` (quanta ~10 ms)
- `int mutex_init(mutex_t *m, unsigned int mtype)` con `MUTEX_TYPE_NORMAL` (`mutex.h:106`, **NO recursivo**), `mutex_lock/unlock/destroy`, `mutex_trylock`
- Prioridad default `PRIO_DEFAULT 10`

## Reglas duras

1. Un solo mutex (`s_audioMutex`, KOS `mutex_t`, no recursivo → prohibido
   anidar takes). Orden global: nuestro mutex antes que los internos de
   ALdc. El device thread nunca toma el nuestro ⇒ sin deadlock.
2. Propiedad: el thread de audio es dueño de `channels[]`,
   `s_pendingplays`/`s_freeplays`, `paintedtime`, `s_framecount`,
   loops/autosounds. El hilo de juego solo: encola
   (`S_StartSound`/`S_StartLocalSound`), `S_StopSound`/`S_StopAllSounds`,
   precache (`S_LoadSound` en registro), todo bajo mutex, secciones mínimas.
3. Listener (`cl.refdef.vieworg/v_forward/...`, lo escribe el render):
   el tick lo copia bajo lock al inicio; lecturas fuera del lock, prohibidas.
   `paintedtime` lo escribe el tick (wall-clock); el hilo de juego lo lee
   sin lock (benigno, documentar: int alineado, orden de magnitud correcto).
4. `S_Update(vec3_t...)` se parte: en DC guarda snapshot de listener bajo
   lock y retorna; el tick ejecuta el cuerpo actual. En PC y fallback
   (si `thd_create` falla) todo sigue inline como hoy.
5. Ciclo de vida: crear mutex+thread en `S_Init` (solo no-dedicated);
   en `S_Shutdown`, bajar flag, `thd_join`, *después* el teardown
   existente (el tick no debe correr sin contexto AL). `S_StopAllSounds`
   y savegame bajo lock (serializan canales).
6. Tick: `while(run){ snapshot; S_UpdateBody; thd_sleep(1000/s_updaterate) }`
   reutilizando el cvar existente (default 60; 0 = `thd_sleep(1)`).
   `MUS_Update`/streams ya cuelgan de `S_Update`, se heredan.
7. NO tocar: `AL_PlayChannel` stop-before-rebind, backend ALdc, lógica de
   juego, `paintedtime` como wall-clock.
8. Exclusiones deliberadas: `S_RawSamples` de cinemáticas sigue directo
   (modo exclusivo, documentar); precache concurrente acepta doble-upload
   ocasional (documentar, no arreglar).

## Archivos a tocar (estimado)

- `src/client/sound/sound.c`: thread, tick, split de `S_Update`, locks en
  `S_Start*`/`S_Stop*`/precache.
- `src/client/sound/header/local.h`: decls.
- `src/client/cl_main.c`: saltar `S_Update` inline en DC cuando el thread corre.
- Nuevo cvar opcional `s_audiothread` (on/off para A/B, default on). Todo lo
  nuevo DC-only con `#ifdef PLATFORM_DC`.

## Puertas de salida si se tuerce

- Hitches en el hilo de juego: achicar secciones (solo unlink de pendientes
  bajo lock).
- Sin `thd_create` en el toolchain: fallback a inline (ya previsto).
- Si persiste el desync igual: el problema era el drain ARM de 10 ms, no el
  mutex — documentado como límite conocido (ver `sound/arm/main.c`,
  `timer_wait(10)`; hay parche propuesto de drenaje adaptativo pendiente
  de compilar con `DC_ARM_CC`).

## Validación (la hace el usuario, sin toolchain DC aquí)

`busywait 2` + ráfaga sostenida de blaster/chaingun + menús rápidos:
sin cortes ni "paquetes de 3". `s_show 1` solo para diagnóstico
(su spam por frame mete hitches él solo). Comparar `s_updaterate 60`
vs thread (deberían sonar igual si el thread funciona).
