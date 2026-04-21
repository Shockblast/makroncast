# ------------------------------------------------------ #
# Makefile for the "Makroncast Quake 2 Client"           #
# for the "Sega Dreamcast"                               #
# Just type "make" to compile the                        #
#  - Dreamcast executable (makroncast.elf)               #
#  - Dreamcast Disc CDI (makroncast.cdi)                 #
#                                                        #
# Base dependencies:                                     #
#  - KOS Toolchain                                       #
#  - Maple                                               #
#                                                        #
# Optional dependencies:                                 #
#  - NONE for now                                        #
#                                                        #
# Platforms:                                             #
#  - Sega Dreamcast (KOS)                                #
# ------------------------------------------------------ #


# ------------------------------------------------------ #
# Configuration                                          #
# ------------------------------------------------------ #

# Include the user configuration file
# This file contains all the options for sound, video, debug, etc.
include config.mk

# ------------------------------------------------------ #
# Variables (Internal)                                   #
# ------------------------------------------------------ #

# Yamagi vars
YQ2_OSTYPE		:= Dreamcast
## Arch is SH-4 but is defined dreamcast in kallistios
YQ2_ARCH		:= sh4
YQ2_VERSION		:= V0.1

# quake 2 executable dreamcast file
TARGET			:= makroncast

# Note: GAMEDATA_DIR, BUILD_DIR, and DIST_DIR are now in config.mk

# ----------

# KOS RULES DEFINITIONS
include $(KOS_BASE)/Makefile.rules
# ----------

# When make is invoked by "make VERBOSE=1" print
# the compiler and linker commands.
ifdef VERBOSE
Q :=
else
Q := @
endif

# ----------
# OBJECTS & SOURCES
# ----------
include objs.mk
# Custom settings initialization
CUSTOM_LIBS :=
CUSTOM_INC := $(WRAP_INC)

# Libdreamroq Video Codec
CUSTOM_LIBS += -ldreamroq $(WRAP_LDFLAGS)

# Zlib (from kos-ports) for ZIP/PAK extraction
CUSTOM_LIBS += -lz

CUSTOM_CFLAGS := $(WRAP_CFLAGS) \
	-DIOAPI_NO_64 -Dz_off64_t=off_t \
	-DYQ2OSTYPE='\"$(YQ2_OSTYPE)\"' \
	-DYQ2ARCH='\"$(YQ2_ARCH)\"' \
	-MMD -MP \
	-fno-strict-aliasing \
	-fwrapv \
	-fdiagnostics-color=always \
	-Wno-address-of-packed-member \
	-fcommon \
	-fdebug-prefix-map=/opt/projects/makroncast=. \
	-ffile-prefix-map=/opt/projects/makroncast=. \

# Default flags
ifeq ($(WITH_32MB_RAM), yes)
	CUSTOM_CFLAGS += -DDC_RAM_32MB
endif

ifeq ($(WITH_METRICS), yes)
	CUSTOM_CFLAGS += -DENABLE_METRICS
endif

# SH4ZAM
# CUSTOM_INC += -I$(KOS_PORTS)/sh4zam/inst/include
# CUSTOM_LIBS += -lsh4zam

# LibFastMem (System/KOS Port)
# CUSTOM_INC += -I$(KOS_PORTS)/libfastmem/include
# CUSTOM_LIBS += -lfastmem

# Ramcast (Kos Addon)
ifeq ($(WITH_HARDWARE), yes)
	CUSTOM_LIBS += -lramcast
else
	CUSTOM_LIBS += -lramcast_emu
endif

# ----------
# BUILD RULES
# ----------

CORE_OBJS_LIST = $(DREAMCAST_OBJS_) $(COMMON_OBJS_) $(CLIENT_OBJS_) $(GAME_OBJS_) $(SERVER_OBJS_) $(SOUND_OBJS_) $(REFRESH_FILES_OBJS_) $(WRAP_OBJS)

# Default target
all: soft gl

# Config print (shared)
config:
	@echo "============================"
	@echo "Makroncast Build Configuration"
	@echo "============================"
	@echo "Renderer:     $(BUILD_TYPE)"
	@echo "Sound:        $(WITH_SOUND)"
	@echo "Debug Flags:  $(if $(findstring -DDC_DEBUG,$(CUSTOM_CFLAGS)),ENABLED,disabled)"
	@echo "Metrics:      $(WITH_METRICS)"
	@echo "32MB RAM:     $(WITH_32MB_RAM)"
	@echo "============================"

# Targets
.PHONY: soft gl debug.soft debug.gl build_target launcher binaries compile config cleanbuilds cleanreleases cleanall

binaries: soft gl

# Target-specific variables helper
# Target-specific variables helper
define set_soft_vars
	$(eval $(1): BUILD_TYPE := soft)
	$(eval $(1): TARGET := $(TARGET)_soft)
	$(eval $(1): CUSTOM_CFLAGS += -DRENDERER_SOFT)
	$(eval $(1): OBJS_LIST := $(CORE_OBJS_LIST) $(SOFT_REFRESH_OBJS_))
endef

define set_gl_vars
	$(eval $(1): BUILD_TYPE := gl)
	$(eval $(1): TARGET := $(TARGET)_gl)
	$(eval $(1): CUSTOM_CFLAGS += -DDC_GLDC -DRENDERER_GL)
	$(eval $(1): CUSTOM_LIBS += -lGL)
	$(eval $(1): OBJS_LIST := $(CORE_OBJS_LIST) $(GL_REFRESH_OBJS_))
endef

# ELF files are critical and should not be deleted as intermediate files
.PRECIOUS: $(BUILD_DIR)/%.elf
.SECONDARY: $(LOCAL_OBJS)

# Simplified ELF/BIN mapping function
GET_EXE_NAME = $(1)$(if $(filter launcher,$(1)),,_$(MODE))

# Core Build Engine Macro
define DO_BUILD_TARGET
	$(if $(BUILD_TYPE),,$(error BUILD_TYPE not set))
	${Q}mkdir -p $(BUILD_DIR)/$(MODE)/$(BUILD_TYPE)
	@echo "===> Building $(call GET_EXE_NAME,$(TARGET)).elf [$(MODE)/$(BUILD_TYPE)]"
	@echo "============================"
	@echo ""
	@$(MAKE) -j$$(nproc) --output-sync=target --no-print-directory -f Makefile $(BUILD_DIR)/$(call GET_EXE_NAME,$(TARGET)).elf \
		MODE=$(MODE) \
		BUILD_TYPE=$(BUILD_TYPE) \
		TARGET_NAME=$(call GET_EXE_NAME,$(TARGET)) \
		"LOCAL_OBJS=$(patsubst %,$(BUILD_DIR)/$(MODE)/$(BUILD_TYPE)/%,$(OBJS_LIST))" \
		CUSTOM_CFLAGS="$(CUSTOM_CFLAGS)" \
		CUSTOM_LIBS="$(CUSTOM_LIBS)"
	@echo ""
	@echo "============================"
	@echo ""
endef

# Main Link Rule (Recursive part)
$(BUILD_DIR)/%.elf: $(LOCAL_OBJS)
	${Q}echo "Linking $@"
	${Q}$(KOS_CC) $(KOS_LDFLAGS) -o $@ $(LOCAL_OBJS) $(CUSTOM_LIBS) $(KOS_LIBS)
	${Q}echo "Built $@"
	${Q}$(KOS_OBJCOPY) -O binary $@ $(basename $@).bin
	${Q}echo "Created binary $(notdir $(basename $@)).bin"

# Compile Rule (Auto-dependency)
$(BUILD_DIR)/$(MODE)/$(BUILD_TYPE)/%.o: %.c
	${Q}echo "===> KOS-CC $<"
	${Q}mkdir -p $(@D)
	${Q}$(KOS_CC) -c $(KOS_CFLAGS) $(CUSTOM_CFLAGS) $(CUSTOM_INC) $(KOS_INC_PATHS) -MMD -MP -o $@ $<

# Include dependency files
-include $(LOCAL_OBJS:.o=.d)

# Apply variables
$(call set_soft_vars,soft)
$(call set_soft_vars,debug.soft)
$(call set_gl_vars,gl)
$(call set_gl_vars,debug.gl)

soft: MODE := release
soft: config
	$(DO_BUILD_TARGET)

gl: MODE := release
gl: config
	$(DO_BUILD_TARGET)

debug.soft: MODE := debug
debug.soft: CUSTOM_CFLAGS += -DDC_DEBUG -DDEBUG_BUILD -g
debug.soft: config
	$(DO_BUILD_TARGET)

debug.gl: MODE := debug
debug.gl: CUSTOM_CFLAGS += -DDC_DEBUG -DDEBUG_BUILD -g
debug.gl: config
	$(DO_BUILD_TARGET)

launcher: MODE := release
launcher: BUILD_TYPE := launcher
launcher: TARGET := launcher
launcher: OBJS_LIST := src/launcher/main.o
launcher: config
	$(DO_BUILD_TARGET)

# Binary targets (Compile only)

# Clean Rules
cleanbuilds:
	${Q}echo "===> CLEAN BUILDS"
	${Q}rm -Rf $(BUILD_DIR)

cleanreleases:
	${Q}echo "===> CLEAN RELEASES"
	${Q}rm -f $(DIST_DIR)/*.elf $(DIST_DIR)/*.bin $(DIST_DIR)/*.cdi

cleanall: cleanbuilds cleanreleases

