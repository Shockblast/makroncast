# ------------------------------------------------------ #
# Makefile for the "Makroncast Quake 2 Client"           #
# ------------------------------------------------------ #

include config.mk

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
BASE_CFLAGS := -MMD -MP -fno-strict-aliasing -fwrapv -fdiagnostics-color=always -fcommon -DIOAPI_NO_64 -Dz_off64_t=off_t

# Makroncast specific flags (with global header include)
# We use a safer way to pass strings to avoid shell escaping issues
MAKRONCAST_CFLAGS := -include src/common/header/common.h

# ------------------------------------------------------ #
# Dynamic Configuration Logic                             #
# ------------------------------------------------------ #

# Map config.mk PLATFORM to internal flags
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
	
	PLAT_INC := -I../ramcast/include -I../raylib/src
	PLAT_LDFLAGS := -Wl,--allow-multiple-definition
	
	ifeq ($(BUILD_TYPE), gl)
		TARGET_NAME := $(TARGET)_pc_gl_$(MODE)
		RENDER_CFLAGS := -DRENDERER_GL
		RENDER_INC := 
		RENDER_LIBS := -L../raylib/src -lraylib -lGL -lm -lpthread -ldl -lrt -lX11
		OBJS_LIST := $(CORE_OBJS_LIST) $(PC_GL_REFRESH_OBJS_)
	else ifeq ($(BUILD_TYPE), soft)
		TARGET_NAME := $(TARGET)_pc_soft_$(MODE)
		RENDER_CFLAGS := -DRENDERER_SOFT
		RENDER_INC :=
		RENDER_LIBS := -L../raylib/src -lraylib -lGL -lm -lpthread -ldl -lrt -lX11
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
	
	PLAT_CFLAGS := 
	PLAT_INC := 
	PLAT_LIBS := -l$(RAMCAST_LIB_NAME) $(DC_ONLY_LIBS_INT) -lz
	PLAT_LDFLAGS := 

	ifeq ($(BUILD_TYPE), gl)
		TARGET_NAME := $(TARGET)_gl_$(MODE)
		RENDER_CFLAGS := -DDC_GLDC -DRENDERER_GL
		RENDER_LIBS := -lGL
		OBJS_LIST := $(CORE_OBJS_LIST) $(DC_GL_REFRESH_OBJS_)
	else ifeq ($(BUILD_TYPE), soft)
		TARGET_NAME := $(TARGET)_soft_$(MODE)
		RENDER_CFLAGS := -DRENDERER_SOFT
		RENDER_LIBS := 
		OBJS_LIST := $(CORE_OBJS_LIST) $(SOFT_REFRESH_OBJS_)
	else ifeq ($(BUILD_TYPE), launcher)
		TARGET_NAME := launcher
		OBJS_LIST := src/launcher/main.o
	endif
endif

# Final variables for the current build
FINAL_CFLAGS  = $(BASE_CFLAGS) $(MODE_CFLAGS) $(PLAT_CFLAGS) $(RENDER_CFLAGS)
FINAL_INC     = $(WRAP_INC) $(PLAT_INC) $(RENDER_INC)
FINAL_LIBS    = $(RENDER_LIBS) $(PLAT_LIBS) $(if $(CC),,$(KOS_LIBS))
FINAL_LDFLAGS = $(PLAT_LDFLAGS) $(if $(CC),,$(KOS_LDFLAGS))

# Final Objects Path
LOCAL_OBJS := $(patsubst %,$(BUILD_DIR)/$(MODE)/$(BUILD_TYPE)/%,$(OBJS_LIST))

# ------------------------------------------------------ #
# Build Rules                                            #
# ------------------------------------------------------ #

.PHONY: pc soft gl debug.soft debug.gl launcher cleanall config do_build
.PHONY: pc.gl pc.soft pc.debug.gl pc.debug.soft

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

do_build: config $(BUILD_DIR)/$(TARGET_NAME)$(if $(PLATFORM_PC),,.elf)

config:
	@echo "===> Building $(TARGET_NAME) [$(MODE)/$(BUILD_TYPE)]"
	@echo "------------------------------------------------"

# Linking
$(BUILD_DIR)/$(TARGET_NAME)$(if $(PLATFORM_PC),,.elf): $(LOCAL_OBJS)
	@echo "Linking $@"
	$(Q)$(if $(CC),$(CC),$(KOS_CC)) $(FINAL_LDFLAGS) -o $@ $(LOCAL_OBJS) $(FINAL_LIBS)

# Compilation for Makroncast files (includes common.h)
$(BUILD_DIR)/$(MODE)/$(BUILD_TYPE)/src/%.o: src/%.c
	@mkdir -p $(@D)
	@echo "===> $(if $(CC),PC-CC,KOS-CC) $<"
	$(Q)$(if $(CC),$(CC),$(KOS_CC)) -c $(if $(CC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(MAKRONCAST_CFLAGS) $(FINAL_INC) $(if $(CC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<

# Compilation for YQuake2 files (includes common.h)
$(BUILD_DIR)/$(MODE)/$(BUILD_TYPE)/yquake2/%.o: yquake2/%.c
	@mkdir -p $(@D)
	@echo "===> $(if $(CC),PC-CC,KOS-CC) $<"
	$(Q)$(if $(CC),$(CC),$(KOS_CC)) -c $(if $(CC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(MAKRONCAST_CFLAGS) $(FINAL_INC) $(if $(CC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<

# Compilation for Ramcast files (Clean build, no -include)
$(BUILD_DIR)/$(MODE)/$(BUILD_TYPE)/../ramcast/%.o: ../ramcast/%.c
	@mkdir -p $(@D)
	@echo "===> $(if $(CC),PC-CC,KOS-CC) [Ramcast] $<"
	$(Q)$(if $(CC),$(CC),$(KOS_CC)) -c $(if $(CC),,$(KOS_CFLAGS)) $(FINAL_CFLAGS) $(FINAL_INC) $(if $(CC),,$(KOS_INC_PATHS)) -MMD -MP -o $@ $<

-include $(LOCAL_OBJS:.o=.d)

cleanall:
	rm -rf $(BUILD_DIR)
