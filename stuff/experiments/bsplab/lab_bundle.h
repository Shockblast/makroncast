#ifndef LAB_BUNDLE_H
#define LAB_BUNDLE_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
	char name[64];
	uint32_t ofs;
	uint32_t size;
} lab_pak_ent_t;

typedef struct {
	FILE *f;
	uint32_t n;
	lab_pak_ent_t *ents;
	char path[128];
} lab_pak_t;

int  lab_sd_ensure(void);
void lab_bundle_set_override_path(const char *path);
const char *lab_bundle_find_path(void);
int  lab_pak_open(lab_pak_t *p, const char *path);
void lab_pak_close(lab_pak_t *p);
int  lab_pak_find(const lab_pak_t *p, const char *name);
uint8_t *lab_pak_load(lab_pak_t *p, const char *name, uint32_t *size_out);
char *lab_pak_load_text(lab_pak_t *p, const char *name);

int  lab_sd_save_report(const char *prefix, const char *text,
			char *path_out, size_t path_n);
int  lab_bundle_save_report(const char *prefix, const char *text,
			    char *path_out, size_t path_n);

#endif /* LAB_BUNDLE_H */
