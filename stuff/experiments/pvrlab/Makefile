# pvrlab - standalone KOS/PVR model + MCMD2 + glow lab.
#
# Build inside the KOSAIO container (same toolchain as Makroncast):
#   podman exec KOSAIO bash -c 'source /opt/kosaio/scripts/common/env.sh && \
#     source /opt/toolchains/dc/kos/environ.sh && \
#     cd /opt/projects/makroncast/stuff/experiments/pvrlab && make'
#
# Output:
#   pvrlab.elf  (debug symbols)
#   pvrlab.bin  (plain binary, all assets embedded; DreamShell/dcload)
#
# Asset packer (host side, needs python3 + Pillow + pvrtex):
#   python3 pack_assets.py --assets ../../../gamedata/assets --build build
# `make assets` forces a repack; normal `make` only packs if build/ is missing.

KOS_ROOT ?= /opt/toolchains/dc/kos

CC      = sh-elf-gcc
OBJCOPY = sh-elf-objcopy

ASSETS  ?= ../../../gamedata/assets
PVRTEX  ?= pvrtex
BUILD   := build

CFLAGS  = -O2 -fno-PIC -fno-PIE -fomit-frame-pointer -m4-single -ml \
	  -mfsrra -mfsca -ffunction-sections -fdata-sections \
	  -Wall -Wextra -g \
	  -I$(KOS_ROOT)/include \
	  -I$(KOS_ROOT)/kernel/arch/dreamcast/include \
	  -I$(KOS_ROOT)/addons/include \
	  -I$(KOS_ROOT)/sysroot/dreamcast/include \
	  -D_arch_dreamcast=1 -D__DREAMCAST__ \
	  -DPLATFORM_DC -DPLATFORM_DREAMCAST

LDFLAGS = -Wl,--gc-sections -T$(KOS_ROOT)/utils/ldscripts/shlelf.xc \
	  -nostdlib \
	  -L$(KOS_ROOT)/lib/dreamcast \
	  -L$(KOS_ROOT)/addons/lib/dreamcast \
	  -L$(KOS_ROOT)/sysroot/dreamcast/lib

LIBS    = -lsh4zam \
	  -Wl,--start-group -lkallisti -lkosfat -lm -lc -lgcc -Wl,--end-group

SRCS    = main.c lab_model.c lab_pvr.c
GEN_SRC = $(BUILD)/lab_manifest.c $(BUILD)/lab_assets.S
OBJS    = $(BUILD)/main.o $(BUILD)/lab_model.o $(BUILD)/lab_pvr.o \
	  $(BUILD)/lab_manifest.o $(BUILD)/lab_assets.o

.PHONY: all clean assets

all: pvrlab.elf pvrlab.bin

assets:
	@mkdir -p $(BUILD)
	python3 pack_assets.py --assets $(ASSETS) --build $(BUILD) --pvrtex $(PVRTEX)
	@touch $(BUILD)/lab_assets.stamp

$(BUILD)/lab_assets.stamp: pack_assets.py
	@mkdir -p $(BUILD)
	python3 pack_assets.py --assets $(ASSETS) --build $(BUILD) --pvrtex $(PVRTEX)
	@touch $@

$(BUILD)/lab_assets.bin $(BUILD)/lab_assets.S $(BUILD)/lab_manifest.c: $(BUILD)/lab_assets.stamp

$(BUILD)/%.o: %.c lab.h lab_pvr.h | $(BUILD)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I. -I$(BUILD) -c $< -o $@

$(BUILD)/lab_model.o: lab_model.c lab.h | $(BUILD)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I. -I$(BUILD) -c $< -o $@

$(BUILD)/lab_pvr.o: lab_pvr.c lab.h lab_pvr.h | $(BUILD)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I. -I$(BUILD) -c $< -o $@

$(BUILD)/main.o: main.c lab.h lab_pvr.h | $(BUILD)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I. -I$(BUILD) -c $< -o $@

$(BUILD)/lab_manifest.o: $(BUILD)/lab_manifest.c lab.h | $(BUILD)
	$(CC) $(CFLAGS) -I. -I$(BUILD) -c $< -o $@

$(BUILD)/lab_assets.o: $(BUILD)/lab_assets.S | $(BUILD)
	$(CC) $(CFLAGS) -I. -I$(BUILD) -c $< -o $@

$(BUILD):
	@mkdir -p $(BUILD)

pvrlab.elf: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS) $(LIBS)

pvrlab.bin: pvrlab.elf
	$(OBJCOPY) -R .stack -O binary $< $@

clean:
	rm -rf $(BUILD) pvrlab.elf pvrlab.bin
