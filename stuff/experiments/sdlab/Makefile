# sdlab - minimal KOS + ramcast SD probe for Dreamcast.
#
# Build inside the KOSAIO container (same toolchain/env as Makroncast):
#   podman exec KOSAIO bash -c 'source /opt/kosaio/scripts/common/env.sh && \
#     source /opt/toolchains/dc/kos/environ.sh && \
#     cd /opt/projects/makroncast/stuff/experiments/sdlab && make'
# Output: sdlab.bin (plain binary, DreamShell SD loader) + sdlab.elf.

KOS_ROOT = /opt/toolchains/dc/kos

CC	= sh-elf-gcc
OBJCOPY	= sh-elf-objcopy

CFLAGS	= -O2 -fno-PIC -fno-PIE -fomit-frame-pointer -m4-single -ml \
	  -mfsrra -mfsca -ffunction-sections -fdata-sections \
	  -Wall -g \
	  -I$(KOS_ROOT)/include \
	  -I$(KOS_ROOT)/kernel/arch/dreamcast/include \
	  -I$(KOS_ROOT)/addons/include \
	  -I$(KOS_ROOT)/sysroot/dreamcast/include \
	  -D_arch_dreamcast=1 -D__DREAMCAST__ \
	  -DPLATFORM_DC -DPLATFORM_DREAMCAST

LDFLAGS	= -Wl,--gc-sections -T$(KOS_ROOT)/utils/ldscripts/shlelf.xc \
	  -nostdlib \
	  -L$(KOS_ROOT)/lib/dreamcast \
	  -L$(KOS_ROOT)/addons/lib/dreamcast \
	  -L$(KOS_ROOT)/sysroot/dreamcast/lib

all: sdlab.bin

sdlab.elf: main.c
	$(CC) $(CFLAGS) -o $@ main.c $(LDFLAGS) -lramcast_dc -lkosfat \
		-Wl,--start-group -lkallisti -lm -lc -lgcc -Wl,--end-group

sdlab.bin: sdlab.elf
	$(OBJCOPY) -R .stack -O binary $< $@

# Big-KOS-headroom variant: ramcast pool shrunk to 4 MiB so KOS keeps
# >10 MiB of sbrk headroom (vs Makroncast's ~80 KiB) for the A/B test.
big: sdlab_big.bin

sdlab_big.elf: main.c
	$(CC) $(CFLAGS) -DSDLAD_POOL_MB=4 -o $@ main.c $(LDFLAGS) -lramcast_dc -lkosfat \
		-Wl,--start-group -lkallisti -lm -lc -lgcc -Wl,--end-group

sdlab_big.bin: sdlab_big.elf
	$(OBJCOPY) -R .stack -O binary $< $@

# Serial-front-end variant: replicates the game's WITH_SERIAL=yes boot
# prefix (dbgio_dev_select("scif") + early write(1,...) lines) before
# any SD init -- A/B against the plain binary for the "game hangs
# before touching the SD, lab works" symptom.
serial: sdlab_serial.bin

sdlab_serial.elf: main.c
	$(CC) $(CFLAGS) -DSDLAD_SERIAL_SCIF=1 -o $@ main.c $(LDFLAGS) -lramcast_dc -lkosfat \
		-Wl,--start-group -lkallisti -lm -lc -lgcc -Wl,--end-group

sdlab_serial.bin: sdlab_serial.elf
	$(OBJCOPY) -R .stack -O binary $< $@

# Post-carve-fit variant: replica pool trimmed by 512 KiB so the KOS
# heap keeps ~592 KiB after the carve -- enough for libkosfat's
# 128 KiB mount cache. The faithful replica (80 KiB, no malloc wrap)
# hangs in the post mount; in the game the wrap supplies this space
# from the ramcast zone instead. Verifies post-carve mount/read/write
# logic end to end.
postfit: sdlab_postfit.bin

sdlab_postfit.elf: main.c
	$(CC) $(CFLAGS) -DSDLAD_CARVE_TRIM_KB=512 -o $@ main.c $(LDFLAGS) -lramcast_dc -lkosfat \
		-Wl,--start-group -lkallisti -lm -lc -lgcc -Wl,--end-group

sdlab_postfit.bin: sdlab_postfit.elf
	$(OBJCOPY) -R .stack -O binary $< $@

clean:
	rm -f sdlab.elf sdlab.bin sdlab_big.elf sdlab_big.bin \
	      sdlab_serial.elf sdlab_serial.bin \
	      sdlab_postfit.elf sdlab_postfit.bin

.PHONY: all clean big serial postfit
