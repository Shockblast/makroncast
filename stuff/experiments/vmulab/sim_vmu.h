/*
 * vmulab — sim_vmu: simulador del contenedor VMS de KOS (solo libc).
 *
 * Espejo byte-exacto de la semántica de
 *   reference/KallistiOS/kernel/arch/dreamcast/util/vmu_pkg.c
 * (vmu_pkg_build / vmu_pkg_parse) + fs/vmufs.c (padding a bloques):
 *
 *  - cabecera plana de 128 B (vmu_hdr_t): desc_short[16] y
 *    desc_long[32] con espacios, app_id[16] con ceros, icon_cnt/
 *    anim/eyecatch u16 LE, crc u16 (calculado con el campo a cero),
 *    data_len u32 = payload EXACTO, 20 B reservados, paleta 16x u16.
 *  - iconos: 512 B/frame, 4bpp 32x32 (el contenido lo pone el engine;
 *    aquí patrón determinista). Sin eyecatch (EC_NONE).
 *  - en "tarjeta": align_up(128 + 512*icon_cnt + payload) — el simulador
 *    rellena con ceros (KOS escribe slack de malloc; el contenido del
 *    padding es irrelevante porque data_len manda).
 *  - lectura: valida total = data_len + hdr_size <= tamaño fichero y
 *    el CRC; devuelve el payload exacto (NO el fichero con padding —
 *    la trampa que rompía `fopen`/`ftell` en el stack anterior).
 */

#ifndef VMULAB_SIM_VMU_H
#define VMULAB_SIM_VMU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIMVMS_HDR_SIZE 128
#define SIMVMS_ICON_FRAME 512
#define SIMVMS_BLOCK 512
#define SIMVMS_FNAME_MAX 12	/* VMU_FILENAME_SIZE, MAYÚSCULAS, sin NUL */

/* Empaqueta: devuelve bytes totales del flat (0 si error).
   out debe tener al menos simvms_packed_size(payload, icon_cnt). */
size_t simvms_packed_size(size_t payload_len, int icon_cnt);
size_t simvms_pack(uint8_t *out, size_t cap,
	const char *desc_short, const char *desc_long, const char *app_id,
	int icon_cnt, const uint16_t icon_pal[16],
	const uint8_t *payload, uint32_t payload_len);

/* Simula la tarjeta: redondea a bloques con ceros. Devuelve tamaño
   en tarjeta (múltiplo de 512) o 0 si card no cabe. */
size_t simvms_to_card(uint8_t *card, size_t cardcap,
	const uint8_t *packed, size_t packed_len);

/* Desempaqueta y valida. Devuelve 0 si OK:
   payload/payload_len apuntan al payload EXACTO dentro de file.
   <0 si error (magia/tamaño/CRC). file_len = tamaño EN TARJETA.
   file debe ser escribible: como `vmu_pkg_parse`, pone el campo CRC
   a cero para calcular y lo restaura después. */
int simvms_unpack(uint8_t *file, size_t file_len,
	const uint8_t **payload, uint32_t *payload_len);

/* Regla de nombre KOS: 1-12 chars [A-Z0-9_.], típicamente MAYÚSCULAS. */
int simvms_name_ok(const char *fn);

#ifdef __cplusplus
}
#endif

#endif /* VMULAB_SIM_VMU_H */
