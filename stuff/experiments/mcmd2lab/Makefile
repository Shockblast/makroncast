CC = gcc
CFLAGS = -O2 -Wall -Wextra -std=c99
SDL_CFLAGS = $(shell sdl2-config --cflags)
SDL_LIBS = $(shell sdl2-config --libs) -lGL -lm

all: verify view

verify: verify.c mcmd2.c mcmd2.h
	$(CC) $(CFLAGS) -o $@ verify.c mcmd2.c

view: view.c mcmd2.c mcmd2.h
	$(CC) $(CFLAGS) $(SDL_CFLAGS) -o $@ view.c mcmd2.c $(SDL_LIBS)

clean:
	rm -f verify view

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
