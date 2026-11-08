CC = gcc
CFLAGS = -O2 -Wall -Wextra -Wconversion -Wpedantic -std=c99

all: verify simworld

verify: verify.c vmusave.c sim_vmu.c vmusave.h sim_vmu.h
	$(CC) $(CFLAGS) -o $@ verify.c vmusave.c sim_vmu.c

simworld: simworld.c sim_world.c vmusave.c sim_world.h vmusave.h
	$(CC) $(CFLAGS) -o $@ simworld.c sim_world.c vmusave.c

clean:
	rm -f verify simworld

# Humo: verify + censo de los 39 mapas SP reales.
# Se corre desde la raiz del repo.
AS = /home/daniel/Documents/projects/makroncast/gamedata/assets

smoke: verify simworld
	./verify
	./simworld
	python3 analyze_classic.py $(AS)/maps
	python3 wiring.py $(AS)/maps | tail -n 3

.PHONY: all clean smoke
