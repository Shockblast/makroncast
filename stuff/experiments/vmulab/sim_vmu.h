/*
 * vmulab — sim_vmu: simulador del contenedor VMS de KOS (solo libc).
 *
 * Byte-exact mirror of the semantics of
 *   reference/KallistiOS/kernel/arch/dreamcast/util/vmu_pkg.c
 * (vmu_pkg_build / vmu_pkg_parse) + fs/vmufs.c (block padding):
 *
 *  - flat 128 B header (vmu_hdr_t): space-padded desc_short[16] and
 *    desc_long[32], zero-padded app_id[16], icon_cnt/anim/eyecatch
 *    u16 LE, crc u16 (computed with the field zeroed), data_len
 *    u32 = EXACT payload, 20 B reserved, 16x u16 palette.
 *  - icons: 512 B/frame, 4bpp 32x32 (content comes from the engine;
 *    deterministic pattern here). No eyecatch (EC_NONE).
 *  - on "card": align_up(128 + 512*icon_cnt + payload) — the simulator
 *    fills with zeros (KOS writes malloc slack; the padding content
 *    is irrelevant because data_len rules).
 *  - read: validates total = data_len + hdr_size <= file size and
 *    the CRC; returns the exact payload (NOT the padded file —
 *    the trap that broke `fopen`/`ftell` in the old stack).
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

/* Pack: returns total flat bytes (0 on error).
   out must hold at least simvms_packed_size(payload, icon_cnt). */
size_t simvms_packed_size(size_t payload_len, int icon_cnt);
size_t simvms_pack(uint8_t *out, size_t cap,
	const char *desc_short, const char *desc_long, const char *app_id,
	int icon_cnt, const uint16_t icon_pal[16],
	const uint8_t *payload, uint32_t payload_len);

/* Simulate the card: round up to blocks with zeros. Returns
   on-card size (multiple of 512), or 0 if card is too small. */
size_t simvms_to_card(uint8_t *card, size_t cardcap,
	const uint8_t *packed, size_t packed_len);

/* Unpack and validate. Returns 0 on OK:
   payload/payload_len point at the EXACT payload inside file.
   <0 on error (magic/size/CRC). file_len = ON-CARD size.
   file must be writable: like `vmu_pkg_parse`, it zeroes the CRC
   field to compute and restores it afterwards. */
int simvms_unpack(uint8_t *file, size_t file_len,
	const uint8_t **payload, uint32_t *payload_len);

/* KOS name rule: 1-12 chars [A-Z0-9_.], typically UPPERCASE. */
int simvms_name_ok(const char *fn);

#ifdef __cplusplus
}
#endif

#endif /* VMULAB_SIM_VMU_H */
