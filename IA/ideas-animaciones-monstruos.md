# Ideas: reutilizar animaciones existentes de modelos

Nota aparcada para retomar cuando terminemos la limpieza/portado actual.
Hay animaciones ya presentes en los MD2 que el código de juego no está
aprovechando; interesa recuperarlas sin tocar los assets si es posible.

## Flyer — animación `stop01`–`stop07`

- El modelo `models/monsters/flyer/tris.md2` tiene los frames `stop01`–`stop07`
  (índices 6–12), intactos.
- El código original define `flyer_move_stop` / `flyer_frames_stop`, pero
  `flyer_stop()` nunca se llamaba y la única referencia en `flyer_melee` estaba
  comentada. Se eliminó como código muerto en la limpieza de `7fbd2e4d`.
- Cuando el jugador muere, `g_ai.c` llama a `MI(self)->stand(self)`, así que el
  flyer pasa directamente a `flyer_move_stand` (bucle `stand01`–`stand45`).
- Idea: usar `stop01`–`stop07` como transición de frenado al quedarse sin
  enemigo antes de entrar en `flyer_move_stand`. Habría que terminar el
  `mmove_t` en `flyer_move_stand` (no en `flyer_nextmove`) y valorar si se
  registra en las tablas de savegame clásico.

## Pendiente

- Revisar qué otras animaciones de MD2 existen pero no se usan en el juego
  (otros monstruos, armas, objetos) y anotarlas aquí.
