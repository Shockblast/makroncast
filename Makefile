# ------------------------------------------------------ #
# Makefile for the "Makroncast Quake 2 Client"           #
# ------------------------------------------------------ #

include config.mk

# Default fallback if not defined in config.mk
HW_TYPE ?= hardware

# ------------------------------------------------------ #
# Toolchain                                              #
# ------------------------------------------------------ #
TARGET := makroncast

ifdef KOS_BASE
include $(KOS_BASE)/Makefile.rules
endif

ifdef VERBOSE
Q :=
else
Q := @
endif

# ----------
# OBJECTS & SOURCES
# ----------
include objs.mk

# Base flags (Common to everything)
BASE_CFLAGS := -Wall -fno-strict-aliasing -fwrapv -fdiagnostics-color=always -fcommon -DIOAPI_NO_64

# Makroncast specific flags (with global header include)
MAKRONCAST_CFLAGS := -include src/common/header/common.h

# ------------------------------------------------------ #
# Platform Detection                                     #
# ------------------------------------------------------ #
ifeq ($(PLATFORM), pc)
    PLATFORM_PC := 1
endif

# ------------------------------------------------------ #
# Build Mode                                             #
# ------------------------------------------------------ #
ifeq ($(MODE), debug)
	MODE_CFLAGS := -DDC_DEBUG -DDEBUG_BUILD -g
else
	MODE := release
	MODE_CFLAGS := -O2
endif

# ------------------------------------------------------ #
# Platform-specific setup                                #
# ------------------------------------------------------ #
ifeq ($(PLATFORM_PC), 1)
	# ---- PC ----
	CC := gcc
	PLATFORM_OBJS_ := $(LINUX_OBJS_)
	CLIENT_PLATFORM_OBJS_ := $(CLIENT_PC_OBJS_)
	SOUND_PLATFORM_OBJS_ := $(SOUND_PC_OBJS_)

	PLAT_CFLAGS := -DPLATFORM_PC -DRAMCAST_EMULATOR_MODE -DPC_RAM_MB=$(PC_RAM_MB)
	PLAT_CFLAGS += -DCFGDIRNAME=\"makroncast\" -DCFGDIRNAME_SHORT=\"makroncast\"
	PLAT_CFLAGS += -DYQ2OSTYPE=\"Linux\" -DYQ2ARCH=\"x86_64\"

	PLAT_INC := -I../ramcast/include \
	            $(shell sdl2-config --cflags)
	PLAT_LDFLAGS := -Wl,--allow-multiple-definition
	PLAT_LIBS := -L../ramcast/lib -lramcast_pc -lz

	TARGET_PREFIX := $(TARGET)_pc
	RENDER_LIBS := -lSDL2 -lSDL2main -lGL -lm -lpthread -ldl -lrt -lX11
else
	# ---- Dreamcast ----
	PLATFORM_OBJS_ := $(DREAMCAST_OBJS_)
	CLIENT_PLATFORM_OBJS_ := $(CLIENT_DC_OBJS_)
	SOUND_PLATFORM_OBJS_ := $(SOUND_DC_OBJS_)

	RAMCAST_LIB_NAME := $(if $(filter hardware,$(HW_TYPE)),ramcast,ramcast_emu)

	PLAT_CFLAGS := -DPLATFORM_DC -DUSE_SDL2
	PLAT_INC := -I../ramcast/include \
	            -I$(KOS_BASE)/include \
	            -I$(KOS_BASE)/addons/include \
	            -I$(KOS_PORTS)/include
	PLAT_LIBS := -L../ramcast/lib \
	             -L$(KOS_BASE)/lib/dreamcast \
	             -L$(KOS_PORTS)/lib \
	             -L$(KOS_BASE)/addons/lib/dreamcast \
	             -lSDL2 -lSDL2main -lGL -lm -lkosutils \
	             -l$(RAMCAST_LIB_NAME) -lsh4zam \
	             -ldreamroq $(WRAP_LDFLAGS) -lz

	PLAT_LDFLAGS := -Wl,--allow-multiple-definition

	TARGET_PREFIX := $(TARGET)_dc
	RENDER_LIBS :=
endif

# ------------------------------------------------------ #
# Sound setup                                            #
# ------------------------------------------------------ #
ifeq ($(WITH_SOUND), yes)
	BASE_CFLAGS += -DUSE_OPENAL -DUSE_VORBIS
	ifeq ($(PLATFORM_PC), 1)
		BASE_CFLAGS += -DDEFAULT_OPENAL_DRIVER='"libopenal.so.1"' -DNO_ALEXT
	else
		BASE_CFLAGS += -DDEFAULT_OPENAL_DRIVER='"libopenal.so"'
		PLAT_LIBS += -lAL -lpthread
	endif
	BASE_INC += -Ideps/aldc/include
endif

# ------------------------------------------------------ #
# BUILD_TYPE resolution                                  #
# ------------------------------------------------------ #
ifeq ($(BUILD_TYPE), gl)
	RENDER_CFLAGS := -DRENDERER_GL
	RENDER_LIBS += -lGL
	OBJS_LIST := $(CORE_OBJS_LIST) $(GL1_REFRESH_OBJS_)
	TARGET_NAME := $(TARGET_PREFIX)_gl_$(MODE)
	ifneq ($(PLATFORM_PC), 1)
		RENDER_CFLAGS += -DDC_GLDC
	endif
else ifeq ($(BUILD_TYPE), soft)
	RENDER_CFLAGS := -DRENDERER_SOFT
	OBJS_LIST := $(CORE_OBJS_LIST) $(SOFT_REFRESH_OBJS_)
	TARGET_NAME := $(TARGET_PREFIX)_soft_$(MODE)
else ifeq ($(BUILD_TYPE), launcher)
	RENDER_CFLAGS :=
	TARGET_NAME := launcher
	OBJS_LIST := launcher/main.o
endif

# ------------------------------------------------------ #
# Final variables for the current build                  #
# ------------------------------------------------------ #
FINAL_CFLAGS  = $(BASE_CFLAGS) $(MODE_CFLAGS) $(PLAT_CFLAGS) $(RENDER_CFLAGS)
FINAL_INC     = $(if $(filter launcher,$(BUILD_TYPE)),,$(WRAP_INC)) $(BASE_INC) $(PLAT_INC)
FINAL_LIBS    = $(RENDER_LIBS) $(if $(filter launcher,$(BUILD_TYPE)),$(filter-out $(WRAP_LDFLAGS),$(PLAT_LIBS)),$(PLAT_LIBS)) $(if $(PLATFORM_PC),,$(KOS_LIBS))
FINAL_LDFLAGS = $(PLAT_LDFLAGS) $(if $(PLATFORM_PC),,$(KOS_LDFLAGS))

# Final Objects Path
OBJ_PLAT := $(if $(PLATFORM_PC),pc,dc)
OBJ_DIR  := $(BUILD_DIR)/$(OBJ_PLAT)/$(MODE)/$(BUILD_TYPE)
LOCAL_OBJS := $(patsubst %,$(OBJ_DIR)/%,$(OBJS_LIST))

# Final Target Path logic
ifeq ($(PLATFORM_PC), 1)
    FINAL_TARGET := $(BUILD_DIR)/$(TARGET_NAME)
else
    FINAL_TARGET := $(BUILD_DIR)/$(TARGET_NAME).bin
endif

# ------------------------------------------------------ #
# Build Rules                                            #
# ------------------------------------------------------ #

.PHONY: pc soft gl debug.soft debug.gl launcher cleanall config do_build
.PHONY: pc.gl pc.soft pc.debug.gl pc.debug.soft
.PHONY: binaries debug.binaries

binaries: soft gl
debug.binaries: debug.soft debug.gl

pc:
	@$(MAKE) --no-print-directory BUILD_TYPE=gl   MODE=debug   PLATFORM_PC=1 do_build
	@$(MAKE) --no-print-directory BUILD_TYPE=gl   MODE=release PLATFORM_PC=1 do_build
	@$(MAKE) --no-print-directory BUILD_TYPE=soft MODE=debug   PLATFORM_PC=1 do_build
	@$(MAKE) --no-print-directory BUILD_TYPE=soft MODE=release PLATFORM_PC=1 do_build

pc.gl:
	@$(MAKE) --no-print-directory BUILD_TYPE=gl   MODE=release PLATFORM_PC=1 do_build

pc.soft:
	@$(MAKE) --no-print-directory BUILD_TYPE=soft MODE=release PLATFORM_PC=1 do_build

pc.debug.gl:
	@$(MAKE) --no-print-directory BUILD_TYPE=gl   MODE=debug   PLATFORM_PC=1 do_build

pc.debug.soft:
	@$(MAKE) --no-print-directory BUILD_TYPE=soft MODE=debug   PLATFORM_PC=1 do_build

soft:
	@$(MAKE) --no-print-directory BUILD_TYPE=soft MODE=release do_build

debug.soft:
	@$(MAKE) --no-print-directory BUILD_TYPE=soft MODE=debug do_build

gl:
	@$(MAKE) --no-print-directory BUILD_TYPE=gl MODE=release do_build

debug.gl:
	@$(MAKE) --no-print-directory BUILD_TYPE=gl MODE=debug do_build

launcher:
	@$(MAKE) --no-print-directory BUILD_TYPE=launcher MODE=release do_build

do_build: config $(FINAL_TARGET)

config:
	@echo "===> Building $(TARGET_NAME) [$(MODE)/$(BUILD_TYPE)]"
	@echo "------------------------------------------------"

# Conversion from ELF to BIN (Dreamcast only)
$(BUILD_DIR)/%.bin: $(BUILD_DIR)/%.elf
	@echo "===> Converting $< to $@"
	$(Q)$(if $(KOS_OBJCOPY),$(KOS_OBJCOPY),sh-elf-objcopy) -R .stack -O binary $< $@

# Linking
$(BUILD_DIR)/$(TARGET_NAME)$(if $(PLATFORM_PC),,.elf): $(LOCAL_OBJS)
	@echo "Linking $@"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) $(FINAL_LDFLAGS) -o $@ $(LOCAL_OBJS) $(FINAL_LIBS)

# Compilation (unified rule)
$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(@D)
	@echo "===> $(if $(PLATFORM_PC),PC-CC,DC-CC) $<"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) -c $(if $(PLATFORM_PC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(MAKRONCAST_CFLAGS) $(FINAL_INC) $(if $(PLATFORM_PC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<

# Launcher doesn't need MAKRONCAST_CFLAGS
$(OBJ_DIR)/launcher/%.o: MAKRONCAST_CFLAGS :=

# RAM-backend files use ramcast.h directly, no -include common.h
$(OBJ_DIR)/src/backends/ram/%.o: MAKRONCAST_CFLAGS :=

-include $(LOCAL_OBJS:.o=.d)

cleanall:
	rm -rf $(BUILD_DIR)
