# ------------------------------------------------------ #
# Makefile for the "Makroncast Quake 2 Client"           #
# ------------------------------------------------------ #

include config.mk

# ------------------------------------------------------ #
# Toolchain & sources                                     #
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

include objs_common.mk
include objs_$(PLATFORM).mk

# Common to all translation units
BASE_CFLAGS := -Wall -fno-strict-aliasing -fwrapv \
               -fdiagnostics-color=always -fcommon -DIOAPI_NO_64

# Address Sanitizer (use: make pc ASAN=1)

ifeq ($(ASAN),1)
  SAN_FLAGS := -fsanitize=address -fno-omit-frame-pointer
  SAN_LDFLAGS := -fsanitize=address
endif

# Forced include on every .c compilation
MAKRONCAST_CFLAGS := -include src/common/header/common.h

# ------------------------------------------------------ #
# Build mode                                              #
# ------------------------------------------------------ #
ifeq ($(MODE), debug)
  MODE_CFLAGS := -DDC_DEBUG -DDEBUG_BUILD -g
else
  MODE := release
  MODE_CFLAGS := -O2
endif

# ------------------------------------------------------ #
# Platform (PC / Dreamcast)                               #
# ------------------------------------------------------ #
ifeq ($(PLATFORM), pc)
  PLATFORM_PC := 1

  CC            := gcc

  PLAT_CFLAGS   := -DPLATFORM_PC -DPLATFORM_LINUX -DPC_RAM_MB=$(PC_RAM_MB)
  PLAT_CFLAGS   += -DCFGDIRNAME=\"makroncast\" -DCFGDIRNAME_SHORT=\"makroncast\"
  PLAT_CFLAGS   += -DYQ2OSTYPE=\"Linux\"
  PLAT_LDFLAGS  := -Wl,--allow-multiple-definition

ifeq ($(PC_SIMULATE_DC), yes)
  PLAT_CFLAGS   += -DPC_SIMULATE_DC -m32
  PLAT_CFLAGS   += -DYQ2ARCH=\"i386\"
  PLAT_LDFLAGS  += -m32
  PLAT_RAMCAST  := -lramcast32
else
  PLAT_CFLAGS   += -DYQ2ARCH=\"x86_64\"
  PLAT_RAMCAST  := -lramcast
endif
  # Lazy eval (=) so 'make clean' doesn't fail when SDL2 isn't installed.
  # sdl2-config is provided by both the apt package and the kosaio custom
  # 32-bit build (installed at /usr/local/bin/sdl2-config).
  PLAT_INC      = $(shell sdl2-config --cflags)
  PLAT_LIBS     := $(shell sdl2-config --libs) -lSDL2main -lm \
                   -lpthread -ldl -lrt -lX11 \
                   $(PLAT_RAMCAST) -lz -lGL

  TARGET_PREFIX := $(TARGET)_pc
  RENDER_LIBS   :=
else
  PLATFORM_DC := 1

  # Compiler for DC is KOS

  PLAT_CFLAGS  := -DPLATFORM_DC -DUSE_SDL2
  PLAT_INC     :=
  PLAT_LDFLAGS := -Wl,--allow-multiple-definition
  PLAT_LIBS    := -lSDL2 -lSDL2main -lm \
                  -lramcast -lsh4zam -ldreamroq -lGL \
                  $(WRAP_LDFLAGS) -lz

  TARGET_PREFIX := $(TARGET)_dc
  RENDER_LIBS   :=
endif

# ------------------------------------------------------ #
# Sound (OpenAL + Vorbis)                                 #
# ------------------------------------------------------ #
ifeq ($(WITH_SOUND), yes)
  BASE_CFLAGS += -DUSE_OPENAL -DUSE_VORBIS
  ifeq ($(PLATFORM_PC), 1)
    BASE_CFLAGS += -DDEFAULT_OPENAL_DRIVER='"libopenal.so.1"' -DNO_ALEXT
	# OpenAL loaded via OS
  else
    BASE_CFLAGS += -DDEFAULT_OPENAL_DRIVER='"libopenal.so"'
    PLAT_LIBS   += -lAL -lpthread
  endif
endif

# ------------------------------------------------------ #
# Renderer / BUILD_TYPE                                   #
# ------------------------------------------------------ #
ifeq ($(BUILD_TYPE), gl)
  RENDER_CFLAGS := -DRENDERER_GL
  OBJS_LIST     := $(CORE_OBJS_LIST) $(GL_OBJS_)
  TARGET_NAME   := $(TARGET_PREFIX)_gl_$(MODE)
  ifeq ($(PLATFORM_DC), 1)
    RENDER_CFLAGS += -DDC_GLDC
  endif
else ifeq ($(BUILD_TYPE), soft)
  RENDER_CFLAGS := -DRENDERER_SOFT
  OBJS_LIST     := $(CORE_OBJS_LIST) $(SOFT_REFRESH_OBJS_)
  TARGET_NAME   := $(TARGET_PREFIX)_soft_$(MODE)
else ifeq ($(BUILD_TYPE), launcher)
  RENDER_CFLAGS :=
  TARGET_NAME   := launcher
  OBJS_LIST     := launcher/main.o
endif

# ------------------------------------------------------ #
# Final flag assembly                                     #
# ------------------------------------------------------ #
# Compile:
#   $(KOS_CFLAGS)     KOS toolchain (arch, cpu, optimisation, -D, -I)
#   $(FINAL_CFLAGS)   = $(BASE_CFLAGS)       (warnings, language)
#                      + $(MODE_CFLAGS)      (-g / -O2)
#                      + $(PLAT_CFLAGS)      (-DPLATFORM_DC / -DPLATFORM_PC)
#                      + $(RENDER_CFLAGS)    (-DRENDERER_GL / SOFT)
#   $(FINAL_INC)      project include paths (WRAP_INC, BASE_INC, PLAT_INC)
#   $(KOS_INC_PATHS)  KOS include paths (after project -Is to prevent shadowing)
#
# Link:
#   $(FINAL_LDFLAGS)  = $(PLAT_LDFLAGS) + $(KOS_LDFLAGS)
#   $(FINAL_LIBS)     = $(RENDER_LIBS) + $(PLAT_LIBS) + $(KOS_LIBS)
#
FINAL_CFLAGS  = $(BASE_CFLAGS) $(MODE_CFLAGS) $(PLAT_CFLAGS) $(RENDER_CFLAGS) $(SAN_FLAGS)
FINAL_INC     = $(if $(filter launcher,$(BUILD_TYPE)),,$(WRAP_INC)) $(BASE_INC) $(PLAT_INC)
FINAL_LIBS    = $(RENDER_LIBS) \
                $(if $(filter launcher,$(BUILD_TYPE)),$(filter-out $(WRAP_LDFLAGS),$(PLAT_LIBS)),$(PLAT_LIBS)) \
                $(if $(PLATFORM_PC),,$(KOS_LIBS))
FINAL_LDFLAGS = $(PLAT_LDFLAGS) $(if $(PLATFORM_PC),,$(KOS_LDFLAGS)) $(SAN_LDFLAGS)

OBJ_PLAT   := $(if $(PLATFORM_PC),pc,dc)
OBJ_DIR    := $(BUILD_DIR)/$(OBJ_PLAT)/$(MODE)/$(BUILD_TYPE)
LOCAL_OBJS := $(patsubst %,$(OBJ_DIR)/%,$(OBJS_LIST))

ifeq ($(PLATFORM_PC), 1)
  FINAL_TARGET := $(BUILD_DIR)/$(TARGET_NAME)
else
  FINAL_TARGET := $(BUILD_DIR)/$(TARGET_NAME).bin
endif

# ------------------------------------------------------ #
# Build targets                                           #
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

# ------------------------------------------------------ #
# Build rules                                             #
# ------------------------------------------------------ #
$(BUILD_DIR)/%.bin: $(BUILD_DIR)/%.elf
	@echo "===> Converting $< to $@"
	$(Q)$(if $(KOS_OBJCOPY),$(KOS_OBJCOPY),sh-elf-objcopy) -R .stack -O binary $< $@

$(BUILD_DIR)/$(TARGET_NAME)$(if $(PLATFORM_PC),,.elf): $(LOCAL_OBJS)
	@echo "Linking $@"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) $(FINAL_LDFLAGS) -o $@ $(LOCAL_OBJS) $(FINAL_LIBS)

$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(@D)
	@echo "===> $(if $(PLATFORM_PC),PC-CC,DC-CC) $<"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) -c \
		$(if $(PLATFORM_PC),,$(KOS_CFLAGS)) \
		$(FINAL_CFLAGS) \
		$(MAKRONCAST_CFLAGS) \
		$(FINAL_INC) \
		$(if $(PLATFORM_PC),,$(KOS_INC_PATHS)) \
		-MMD -MP -o $@ $<

$(OBJ_DIR)/launcher/%.o: MAKRONCAST_CFLAGS :=

$(OBJ_DIR)/src/backends/ram/%.o: MAKRONCAST_CFLAGS :=

-include $(LOCAL_OBJS:.o=.d)

cleanall:
	rm -rf $(BUILD_DIR)
