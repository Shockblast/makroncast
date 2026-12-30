CC = gcc
CFLAGS = -O2 -Wall -Wextra -std=c99
SDL_CFLAGS = $(shell sdl2-config --cflags)
SDL_LIBS = $(shell sdl2-config --libs) -lGL -lm

all: verify view boundcheck validate_check

verify: verify.c mcmd2.c mcmd2.h
	$(CC) $(CFLAGS) -o $@ verify.c mcmd2.c

boundcheck: boundcheck.c mcmd2.c mcmd2.h
	$(CC) $(CFLAGS) -o $@ boundcheck.c mcmd2.c -lm

view: view.c mcmd2.c mcmd2.h
	$(CC) $(CFLAGS) $(SDL_CFLAGS) -o $@ view.c mcmd2.c $(SDL_LIBS)

fanstrip_verify: fanstrip_verify.c ../../../src/backends/video/models/fanstrip.c
	$(CC) $(CFLAGS) -DPLATFORM_PC -DFANSTRIP_DEBUG -I../../.. -I../../../src -I../../../yquake2/src -o $@ fanstrip_verify.c ../../../src/backends/video/models/fanstrip.c

validate_check: validate_check.c ../../../src/backends/video/models/model_validate.c ../../../src/backends/video/models/model_validate.h
	$(CC) $(CFLAGS) -DPLATFORM_PC -DWITH_MCMD2 -I../../.. -I../../../src -I../../../yquake2/src -o $@ validate_check.c ../../../src/backends/video/models/model_validate.c

# P2 load-validation gate: synthetic corrupt MD2/MCMD cases (--self) plus
# every model in the live mirror + staging tree must be accepted.
validate-check: validate_check
	./validate_check --self
	./validate_check $$(find $(Q2) $(ASSETS) -name '*.md2' -o -name '*.mcmd2' | sort)

# Fan->strip corpus check: every baseq2 MD2 + MCMD2 through the engine's
# own converter + lockstep validator, with TA-vertex totals. Nonzero
# exit = a model failed validation (kept legacy in-game, but investigate).
fanstrip-check: fanstrip_verify
	./fanstrip_verify $$(find $(Q2) -name 'tris.md2' -o -name '*.mcmd2' | sort)

# Differential: C engine converter vs Python cook port must agree
# byte-for-byte (converted streams and kept-legacy passthrough).
fanstrip-diff: fanstrip_verify fanstrip_diff.py
	python3 fanstrip_diff.py $$(find $(Q2) -name 'tris.md2' -o -name '*.mcmd2' | sort)

# Bounds-from-grids gate (engine Mod_LoadMCMD2 reads the record grids
# instead of decoding every frame for mins/maxs): every shipped frame
# must lie inside its grid (v1: tight-exact; v2: group union box).
# Nonzero exit = corrupt file or decoder bug, investigate. Loose-but-
# contained frames (degenerate tool-quirk grids like a_grenades ammo
# counters) pass: they only cull marginally less, never wrongly.
boundcheck-check: boundcheck
	./boundcheck $$(find $(Q2) $(ASSETS) -name '*.mcmd2' | sort)

clean:
	rm -f verify view boundcheck fanstrip_verify validate_check

# Humo: codifica el player, verifica bit-exact y rinde 60 frames sin display.
Q2 ?= /home/daniel/Documents/projects/makroncast/gamedata/quake2/baseq2
ASSETS ?= /home/daniel/Documents/projects/makroncast/gamedata/assets

smoke: verify view
	python3 enc_mcmd2.py $(Q2)/players/male/tris.md2 /tmp/opencode/male.mcmd2
	./verify /tmp/opencode/male.mcmd2 $(Q2)/players/male/tris.md2
	xvfb-run -a ./view $(Q2)/players/male/tris.md2 \
	  --skin $(ASSETS)/players/male/grunt.pcx \
	  --mcmd2 /tmp/opencode/male.mcmd2 --frames 60

.PHONY: all clean smoke
