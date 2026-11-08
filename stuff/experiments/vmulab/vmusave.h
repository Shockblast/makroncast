/*
 * vmulab — codec del contenedor MKVL v0 (lab, solo libc).
 *
 * El que un día entra a src/. Todo LE explícito con cursores: nunca
 * dereferenciar structs sobre el buffer (offsets no alineados = UB
 * en SH-4). Incluible desde game, server y herramientas.
 */

#ifndef VMULAB_VMUSAVE_H
#define VMULAB_VMUSAVE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MKVL_MAGIC_0 'M'
#define MKVL_MAGIC_1 'K'
#define MKVL_MAGIC_2 'V'
#define MKVL_MAGIC_3 'L'
#define MKVL_VERSION 0

#define MKVL_SPAWNPOINT_LEN 64
#define MKVL_MAX_INVENTORY 256
#define MKVL_MAX_PAYLOAD 4096
#define MKVL_SPAWN_NONE 0xFFFFu
#define MKVL_MAX_UNIT_MAPS 8

/* Cabecera fija: 4 + 1 + 2 + 1 + 1 + 1 + 2 + 1 + 2 + 64 */
#define MKVL_BASE_SIZE 79

#define MKVL_MONREC_SIZE 22	/* idx u16 + cls u8 + hp u16 + org 12 + yaw 4 + fl 1 */
#define MKVL_K2REC_SIZE 5	/* kind u8 + idx u16 + hp u16 */
#define MKVL_K5REC_SIZE 14	/* kind u8 + item u8 + org 12 */
#define MKVL_PLAYER_SIZE 21	/* org 12 + pitch,yaw 8 + flags 1 */

/* Bits de pflags (cola de jugador): no cambian el tamaño. */
#define MKVL_PFLAG_ONGROUND 1
#define MKVL_PFLAG_EXACT 2
#define MKVL_PFLAG_DUCKED 4

/* Topes de munición (cola tras el jugador; 6x u16 LE). Ausentes en
   saves viejos -> defaults de InitClientPersistant. */
#define MKVL_CAP_COUNT 6

extern const uint16_t mkvl_cap_defaults[MKVL_CAP_COUNT];

/* Contenedor VMS (KOS): cabecera 128 B + icono 512 B + payload a 512 */
#define MKVL_VMS_HDR 128
#define MKVL_VMS_ICON 512
#define MKVL_VMS_BLOCK 512

/* Unit-save: 4 + 1 + 2 + 1 + 1 + 1 + 1 */
#define MKVL_UNIT_BASE 11

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- */
/* La mitad grabable del mundo (entrada del codec, memoria viva)      */
/* ---------------------------------------------------------------- */

typedef struct {
	uint16_t spawn_idx;	/* 0xFFFF = escape spawner */
	uint8_t cls;		/* 0 = lump; si no, type_id + 1 */
	uint16_t health;
	float origin[3];
	float yaw;
	uint8_t mflags;		/* bit0 = aggro */
} mkvl_mon_t;

typedef struct {
	uint16_t spawn_idx;
	uint16_t health;	/* 0 < health < max */
} mkvl_k2_t;

typedef struct {
	uint8_t item;
	float origin[3];
} mkvl_k5_t;

typedef struct {
	uint8_t skill;
	uint8_t map_id;
	uint8_t serverflags;
	uint8_t health;
	uint8_t max_health;
	uint8_t weapon;
	uint16_t itemcount;
	char spawnpoint[MKVL_SPAWNPOINT_LEN];
	uint16_t inventory[MKVL_MAX_INVENTORY];
	uint16_t moncount;
	const mkvl_mon_t *mons;
	uint16_t entcount;
	const uint8_t *mask;	/* ceil(entcount/8) bytes */
	uint16_t k2count;
	const mkvl_k2_t *k2;
	uint16_t k5count;
	const mkvl_k5_t *k5;
	float porigin[3];
	float pitch, yaw;
	uint8_t pflags;		/* bit0 onground, bit1 exact-respawn */
	uint16_t caps[MKVL_CAP_COUNT];	/* topes munición (cola opcional) */
	int has_caps;		/* 0 = ausentes (defaults al aplicar) */
} mkvl_save_t;

/* ---------------------------------------------------------------- */
/* API                                                               */
/* ---------------------------------------------------------------- */

/* Tamaño del payload serializado (0 = inválido). */
size_t mkvl_payload_len(const mkvl_save_t *s);

/* Serializa en buf[cap]; devuelve len o 0 si no cabe / inválido. */
size_t mkvl_build(uint8_t *buf, size_t cap, const mkvl_save_t *s);

/* Parsea buf[len] a s (punteros internos al buffer: no liberar).
   Devuelve 0 si OK, <0 si error (magia/versión/CRC/truncado). */
int mkvl_parse(const uint8_t *buf, size_t len, mkvl_save_t *s);

/* Bloques VMU que ocupa el payload con contenedor VMS de icon_cnt
   frames (512 B/frame; el stack anterior usó 3 animados).
   En tarjeta: align_up(128 + 512*icon_cnt + payload) — `vmufs_write`
   redondea a bloques (`vmufs.c`), el payload exacto lo da data_len
   de la cabecera, NUNCA el tamaño del fichero (viene con padding). */
size_t mkvl_blocks(size_t payload_len, int icon_cnt);

/* Fletcher-16 (cero tablas, sin heap). */
uint16_t mkvl_fletcher16(const uint8_t *data, size_t len);

/* CRC-16/CCITT estilo KOS (`net_crc16ccitt(x, n, 0)`: seed 0, no
   0xFFFF). Copia literal del loop de kernel/net/net_crc.c para ser
   bit-exact con `vmu_pkg_build`/`vmu_pkg_parse`. Vector: "123456789"
   -> 0x31C3. Se calcula con el campo CRC a cero (como KOS). */
uint16_t mkvl_crc16(const uint8_t *data, size_t len);

/* Tablas canónicas (orden estable = IDs estables). */
extern const char *const mkvl_map_names[];
extern const int mkvl_map_count;
extern const char *const mkvl_monster_names[];
extern const int mkvl_monster_count;
int mkvl_map_id(const char *mapname);
int mkvl_monster_id(const char *classname);

/* ---------------------------------------------------------------- */
/* Unit-save MKLU (SPEC §5): cabecera + N payloads MKVL                */
/* ---------------------------------------------------------------- */

#define MKLU_MAGIC_0 'M'
#define MKLU_MAGIC_1 'K'
#define MKLU_MAGIC_2 'L'
#define MKLU_MAGIC_3 'U'
#define MKLU_VERSION 0
#define MKLU_MAX_MAPS 8

/* Cabecera fija: 4 + 1 + 2 + 1 + 1 + 1 + 1 */
#define MKLU_BASE_SIZE 11

typedef struct {
	uint8_t skill;
	uint8_t serverflags;
	uint8_t nmaps;
	uint8_t curmap;		/* índice del mapa en curso */
	uint8_t map_ids[MKLU_MAX_MAPS];
	uint16_t lens[MKLU_MAX_MAPS];
	const uint8_t *payloads[MKLU_MAX_MAPS];
} mkvl_unit_t;

size_t mkvl_unit_len(const mkvl_unit_t *u);
size_t mkvl_unit_build(uint8_t *buf, size_t cap, const mkvl_unit_t *u);
int mkvl_unit_parse(const uint8_t *buf, size_t len, mkvl_unit_t *u);

/* Decodifica un record crudo de 22 B (del parse con alias) a struct.
   Es lo que usará el game al aplicar. */
void mkvl_decode_mon(const uint8_t *rec, mkvl_mon_t *m);

/* Cursores LE (alignment-safe). */
void mkvl_put_u8(uint8_t *b, size_t *p, size_t cap, uint8_t v, int *ok);
void mkvl_put_u16(uint8_t *b, size_t *p, size_t cap, uint16_t v, int *ok);
void mkvl_put_f32(uint8_t *b, size_t *p, size_t cap, float v, int *ok);
void mkvl_put_bytes(uint8_t *b, size_t *p, size_t cap, const void *s,
	size_t n, int *ok);
uint8_t mkvl_get_u8(const uint8_t *b, size_t *p, size_t len, int *ok);
uint16_t mkvl_get_u16(const uint8_t *b, size_t *p, size_t len, int *ok);
float mkvl_get_f32(const uint8_t *b, size_t *p, size_t len, int *ok);

#ifdef __cplusplus
}
#endif

#endif /* VMULAB_VMUSAVE_H */
