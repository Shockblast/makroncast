# bsplab - standalone KOS/PVR MCBSP (maps + textures + glow) lab.
#
# Build inside the KOSAIO container:
#   podman exec KOSAIO bash -c 'source /opt/kosaio/scripts/common/env.sh && \
#     source /opt/toolchains/dc/kos/environ.sh && \
#     cd /opt/projects/makroncast/stuff/experiments/bsplab && make'
#
# Three binaries, each bound to its own external .pak (no need to swap paks
# on the SD):
#   bsplab            -> bsplab.pak           (default full VQ bundle)
#   bsplab_vqsmall    -> bsplab_vqsmall.pak   (small VQ codebook <=64px)
#   bsplab_rawsmall   -> bsplab_rawsmall.pak  (raw twiddled <=32px)
# Assets are NOT embedded: pack_bundle.py writes the external paks.

KOS_ROOT ?= /opt/toolchains/dc/kos

CC      = sh-elf-gcc
OBJCOPY = sh-elf-objcopy

BUILD   := build
ASSETS  ?= ../../../gamedata/quake2/baseq2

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

HDRS = bsplab.h lab_bundle.h lab_bsp.h lab_pvr.h
SRCS = main.c lab_bundle.c lab_bsp.c lab_pvr.c lab_light.c

BIN_default  := bsplab
BIN_vqsmall  := bsplab_vqsmall
BIN_rawsmall := bsplab_rawsmall

PAK_DEF_default  := -DBS_PAK_NAME='"bsplab.pak"' \
		    -DBS_REPORT_PREFIX='"BSPLAB"'
PAK_DEF_vqsmall  := -DBS_PAK_NAME='"bsplab_vqsmall.pak"' \
		    -DBS_REPORT_PREFIX='"BSPLABVQ"'
PAK_DEF_rawsmall := -DBS_PAK_NAME='"bsplab_rawsmall.pak"' \
		    -DBS_REPORT_PREFIX='"BSPLABRW"'

OBJS_default  := $(patsubst %.c,$(BUILD)/default/%.o,$(SRCS))
OBJS_vqsmall  := $(patsubst %.c,$(BUILD)/vqsmall/%.o,$(SRCS))
OBJS_rawsmall := $(patsubst %.c,$(BUILD)/rawsmall/%.o,$(SRCS))

.PHONY: all clean pak pak-vqsmall pak-rawsmall

all: \
	$(BIN_default).elf $(BIN_default).bin \
	$(BIN_vqsmall).elf $(BIN_vqsmall).bin \
	$(BIN_rawsmall).elf $(BIN_rawsmall).bin

define VARIANT_RULES
$(BUILD)/$(1)/%.o: %.c $(HDRS)
	@mkdir -p $$(dir $$@)
	$$(CC) $$(CFLAGS) $$(PAK_DEF_$(1)) -I. -c $$< -o $$@
$(BIN_$(1)).elf: $$(OBJS_$(1))
	$$(CC) $$(CFLAGS) -o $$@ $$^ $$(LDFLAGS) $$(LIBS)
$(BIN_$(1)).bin: $(BIN_$(1)).elf
	$$(OBJCOPY) -R .stack -O binary $$< $$@
endef

$(foreach v,default vqsmall rawsmall,$(eval $(call VARIANT_RULES,$(v))))

# Host-side asset packer (stdlib + host pvrtex for variants).
PVRTEX ?= pvrtex
pak:
	python3 pack_bundle.py --mirror $(ASSETS) \
		--maps base1 power2 security --output $(BUILD)/bsplab.pak

pak-vqsmall:
	python3 pack_bundle.py --mirror $(ASSETS) --pvrtex $(PVRTEX) \
		--maps base1 power2 security --vq-small-max 64 \
		--output $(BUILD)/bsplab_vqsmall.pak

pak-rawsmall:
	python3 pack_bundle.py --mirror $(ASSETS) --pvrtex $(PVRTEX) \
		--maps base1 power2 security --raw-small-max 32 \
		--output $(BUILD)/bsplab_rawsmall.pak

clean:
	rm -rf $(BUILD) bsplab.elf bsplab.bin \
		bsplab_vqsmall.elf bsplab_vqsmall.bin \
		bsplab_rawsmall.elf bsplab_rawsmall.bin
