CC = gcc
CFLAGS = -O2 -Wall -std=c99
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS := $(shell sdl2-config --libs) -lGL -lm

all: mcbsplab

mcbsplab: view.c load.c load.h
	$(CC) $(CFLAGS) $(SDL_CFLAGS) -o $@ view.c load.c $(SDL_LIBS)

clean:
	rm -f mcbsplab

# Humo: carga base1.mcbsp, rinde 60 frames sin display, captura.
# Se corre desde la raiz del repo (./mkdc y gamedata/ relativos).
Q2 = /home/daniel/Documents/projects/makroncast/gamedata/quake2/baseq2
AS = /home/daniel/Documents/projects/makroncast/gamedata/assets

smoke: mcbsplab
	mkdir -p /tmp/mcbsplab/base1
	xvfb-run -a ./mcbsplab $(Q2)/maps/base1.mcbsp \
	  --texdir $(Q2) --bsp $(AS)/maps/base1.bsp \
	  --outdir /tmp/mcbsplab/base1 --mkdc ./mkdc-nope --frames 60
	xvfb-run -a ./mcbsplab $(Q2)/maps/base1.mcbsp \
	  --texdir $(Q2) --bsp $(AS)/maps/base1.bsp \
	  --outdir /tmp/mcbsplab/base1 --mkdc ./mkdc-nope \
	  --pos -789 324 60 --yaw -160 --shot /tmp/mcbsplab/shot.ppm

.PHONY: all clean smoke
