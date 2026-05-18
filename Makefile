# ------------------------------------------------------ #
# Makefile for the "Makroncast Quake 2 Client"           #
# ------------------------------------------------------ #

include config.mk

# Default fallback if not defined in config.mk
HW_TYPE ?= hardware

# ------------------------------------------------------ #
# Variables (Internal)                                   #
# ------------------------------------------------------ #

YQ2_OSTYPE		:= Dreamcast
YQ2_ARCH		:= sh4
YQ2_VERSION		:= V0.1
TARGET			:= makroncast

# KOS RULES DEFINITIONS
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
BASE_CFLAGS := -fno-strict-aliasing -fwrapv -fdiagnostics-color=always -fcommon -DIOAPI_NO_64 -Dz_off64_t=off_t

# Makroncast specific flags (with global header include)
# We use a safer way to pass strings to avoid shell escaping issues
MAKRONCAST_CFLAGS := -include src/common/header/common.h

# ------------------------------------------------------ #
# Dynamic Configuration Logic                             #
# ------------------------------------------------------ #

# Map config.mk PLATFORM to internal flags
# If KOS_BASE is defined, we are definitely NOT on PC (we are in the Dreamcast container)
ifeq ($(PLATFORM), pc)
    PLATFORM_PC := 1
endif

# Determine Mode (debug/release)
ifeq ($(MODE), debug)
	MODE_CFLAGS := -DDC_DEBUG -DDEBUG_BUILD -g
else
	MODE := release
	MODE_CFLAGS := -O2
endif

# Platform-specific setup
ifeq ($(PLATFORM_PC), 1)
	CC := gcc
	PLATFORM_OBJS_ := $(LINUX_OBJS_) $(RAMCAST_PC_OBJS_)
	CLIENT_PLATFORM_OBJS_ := $(CLIENT_PC_OBJS_)
	
	# PC Simulation flags
	PLAT_CFLAGS := -DPLATFORM_PC -DRAMCAST_EMULATOR_MODE -DPC_RAM_MB=$(PC_RAM_MB)
	PLAT_CFLAGS += -DCFGDIRNAME=\"makroncast\" -DCFGDIRNAME_SHORT=\"makroncast\"
	PLAT_CFLAGS += -DYQ2OSTYPE=\"Linux\" -DYQ2ARCH=\"x86_64\"
	
	PLAT_INC := -I../ramcast/include \
	            $(shell sdl2-config --cflags)
	PLAT_LDFLAGS := -Wl,--allow-multiple-definition
	
	ifeq ($(BUILD_TYPE), gl)
		TARGET_NAME := $(TARGET)_pc_gl_$(MODE)
		RENDER_CFLAGS := -DRENDERER_GL
		RENDER_INC := 
		RENDER_LIBS := -lSDL2 -lSDL2main -lGL -lm -lpthread -ldl -lrt -lX11
		OBJS_LIST := $(CORE_OBJS_LIST) $(GL1_REFRESH_OBJS_)
	else ifeq ($(BUILD_TYPE), soft)
		TARGET_NAME := $(TARGET)_pc_soft_$(MODE)
		RENDER_CFLAGS := -DRENDERER_SOFT
		RENDER_INC :=
		RENDER_LIBS := -lSDL2 -lSDL2main -lGL -lm -lpthread -ldl -lrt -lX11
		OBJS_LIST := $(CORE_OBJS_LIST) $(SOFT_REFRESH_OBJS_)
	endif
	
	# PC Libraries
	PLAT_LIBS := -lz
else
	# --- DREAMCAST PLATFORM ---
	PLATFORM_OBJS_ := $(DREAMCAST_OBJS_)
	CLIENT_PLATFORM_OBJS_ := $(CLIENT_DC_OBJS_)
	
	DC_ONLY_LIBS_INT := -ldreamroq $(WRAP_LDFLAGS)
	RAMCAST_LIB_NAME := $(if $(filter hardware,$(HW_TYPE)),ramcast,ramcast_emu)
	
	PLAT_CFLAGS := -DUSE_SDL2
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
	             $(DC_ONLY_LIBS_INT) -lz

	PLAT_LDFLAGS := -Wl,--allow-multiple-definition

	ifeq ($(BUILD_TYPE), gl)
		TARGET_NAME := $(TARGET)_dc_gl_$(MODE)
		RENDER_CFLAGS := -DDC_GLDC -DRENDERER_GL
		RENDER_LIBS := -lGL
		OBJS_LIST := $(CORE_OBJS_LIST) $(GL1_REFRESH_OBJS_)
	else ifeq ($(BUILD_TYPE), soft)
		TARGET_NAME := $(TARGET)_dc_soft_$(MODE)
		RENDER_CFLAGS := -DRENDERER_SOFT
		RENDER_LIBS := 
		OBJS_LIST := $(CORE_OBJS_LIST) $(SOFT_REFRESH_OBJS_)
	else ifeq ($(BUILD_TYPE), launcher)
		TARGET_NAME := launcher
		OBJS_LIST := launcher/main.o
	endif
endif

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

# Final variables for the current build
FINAL_CFLAGS  = $(BASE_CFLAGS) $(MODE_CFLAGS) $(PLAT_CFLAGS) $(RENDER_CFLAGS)
FINAL_INC     = $(WRAP_INC) $(BASE_INC) $(PLAT_INC) $(RENDER_INC)
FINAL_LIBS    = $(RENDER_LIBS) $(PLAT_LIBS) $(if $(PLATFORM_PC),,$(KOS_LIBS))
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
	@echo "===> Stripping and converting $< to $@"
	$(Q)$(if $(KOS_STRIP),$(KOS_STRIP),sh-elf-strip) $<
	$(Q)$(if $(KOS_OBJCOPY),$(KOS_OBJCOPY),sh-elf-objcopy) -R .stack -O binary $< $@

# Linking
$(BUILD_DIR)/$(TARGET_NAME)$(if $(PLATFORM_PC),,.elf): $(LOCAL_OBJS)
	@echo "Linking $@"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) $(FINAL_LDFLAGS) -o $@ $(LOCAL_OBJS) $(FINAL_LIBS)

# Compilation for Makroncast files (includes common.h)
$(BUILD_DIR)/%/src/client/refresh/gl1/dc/gl1_backend.o: MAKRONCAST_CFLAGS := -DQGL_NO_STUBS
$(BUILD_DIR)/%/src/client/refresh/gl1/dc/gl1_backend.o: FINAL_INC += -I$(KOS_PORTS)/include
$(OBJ_DIR)/src/%.o: src/%.c
	@mkdir -p $(@D)
	@echo "===> $(if $(CC),PC-CC,KOS-CC) $<"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) -c $(if $(PLATFORM_PC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(MAKRONCAST_CFLAGS) $(FINAL_INC) $(if $(PLATFORM_PC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<

# Compilation for Launcher files
$(OBJ_DIR)/launcher/%.o: launcher/%.c
	@mkdir -p $(@D)
	@echo "===> KOS-CC [Launcher] $<"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) -c $(if $(PLATFORM_PC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(FINAL_INC) $(if $(PLATFORM_PC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<

# Compilation for YQuake2 files (includes common.h)
$(OBJ_DIR)/yquake2/%.o: yquake2/%.c
	@mkdir -p $(@D)
	@echo "===> $(if $(CC),PC-CC,KOS-CC) $<"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) -c $(if $(PLATFORM_PC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(MAKRONCAST_CFLAGS) $(FINAL_INC) $(if $(PLATFORM_PC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<

# Compilation for Ramcast files (Clean build, no -include)
$(OBJ_DIR)/../ramcast/%.o: ../ramcast/%.c
	@mkdir -p $(@D)
	@echo "===> $(if $(CC),PC-CC,KOS-CC) [Ramcast] $<"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) -c $(if $(PLATFORM_PC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(FINAL_INC) $(if $(PLATFORM_PC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<
	
# Specific override for Dreamcast GL bridge to avoid macro conflicts
$(BUILD_DIR)/%/src/client/refresh/gl1/dc/gl1_backend.o: MAKRONCAST_CFLAGS := -DQGL_NO_STUBS

-include $(LOCAL_OBJS:.o=.d)

cleanall:
	rm -rf $(BUILD_DIR)
