#!/bin/bash

function task_pc {
	if [[ "$1" == "32" || "$1" == "64" ]]; then
		task_pc_arch "$1" "${2:-debug}"
		return
	fi
	TYPE=${1:-debug}
	# PC_BIN_BASE is set by config.mk via architecture (64-bit default).
	# Binaries are in build/pc32/ or build/pc64/ depending on MEM_TIER.
	case "$TYPE" in
		release)
			echo "===> Compiling PC binaries (RELEASE: GL & Soft)..."
			"$DEV_DIR/enter_container.sh" "make pc.gl pc.soft -j\$(nproc)"
			echo "===> Syncing PC binaries to mirror (RELEASE)..."
			mkdir -p $DIR_Q2RELEASE
			cp $DIR_BUILD/${PC_BIN_BASE}_gl_release $DIR_Q2RELEASE/${PC_BIN_BASE}_gl || true
			cp $DIR_BUILD/${PC_BIN_BASE}_soft_release $DIR_Q2RELEASE/${PC_BIN_BASE}_soft || true
			;;
		all)
			echo "===> Compiling ALL PC binaries (Debug & Release, GL & Soft)..."
			"$DEV_DIR/enter_container.sh" "make pc -j\$(nproc)"
			echo "===> Syncing ALL PC binaries to mirrors..."
			mkdir -p $DIR_Q2DEBUG $DIR_Q2RELEASE
			cp $DIR_BUILD/${PC_BIN_BASE}_gl_debug $DIR_Q2DEBUG/${PC_BIN_BASE}_gl || true
			cp $DIR_BUILD/${PC_BIN_BASE}_soft_debug $DIR_Q2DEBUG/${PC_BIN_BASE}_soft || true
			cp $DIR_BUILD/${PC_BIN_BASE}_gl_release $DIR_Q2RELEASE/${PC_BIN_BASE}_gl || true
			cp $DIR_BUILD/${PC_BIN_BASE}_soft_release $DIR_Q2RELEASE/${PC_BIN_BASE}_soft || true
			;;
		*)
			echo "===> Compiling PC binaries (DEBUG: GL & Soft)..."
			"$DEV_DIR/enter_container.sh" "make pc.debug.gl pc.debug.soft -j\$(nproc)"
			echo "===> Syncing PC binaries to mirror (DEBUG)..."
			mkdir -p $DIR_Q2DEBUG
			cp $DIR_BUILD/${PC_BIN_BASE}_gl_debug $DIR_Q2DEBUG/${PC_BIN_BASE}_gl || true
			cp $DIR_BUILD/${PC_BIN_BASE}_soft_debug $DIR_Q2DEBUG/${PC_BIN_BASE}_soft || true
			;;
	esac
}

# task_pc_arch <arch> <type>
# Build a specific PC arch by setting MEM_TIER.
# arch: 16 (DC 16MB sim, 32-bit) | 32 (DC 32MB sim, 32-bit) | 64 (native, 64-bit)
function task_pc_arch {
	ARCH=${1:-16}
	TYPE=${2:-debug}
	case "$ARCH" in
		16) MEM_TIER_VAL=16 ;;
		32) MEM_TIER_VAL=32 ;;
		64) MEM_TIER_VAL= ;;
		*) echo "Error: arch must be 16, 32, or 64"; return 1 ;;
	esac
	case "$TYPE" in
		release) MAKE_TARGETS="pc.gl pc.soft"; OUT_DIR=$DIR_Q2RELEASE ;;
		debug)   MAKE_TARGETS="pc.debug.gl pc.debug.soft"; OUT_DIR=$DIR_Q2DEBUG ;;
		all)     MAKE_TARGETS="pc"; OUT_DIR="" ;;
		*) echo "Error: type must be debug|release|all"; return 1 ;;
	esac
	# arch=16|32 both produce 32-bit binaries (DC sim); arch=64 produces 64-bit.
	if [ "$ARCH" = "64" ]; then
		BIT_LABEL="64-bit"
		BIN_BASE_VAR="PC64_BIN_BASE"
	else
		BIT_LABEL="32-bit"
		BIN_BASE_VAR="PC32_BIN_BASE"
	fi
	BIN_BASE="${!BIN_BASE_VAR}"
	echo "===> Compiling PC $BIT_LABEL binaries (DC sim=$ARCH, $TYPE)..."
	if [[ -n "$MEM_TIER_VAL" ]]; then
		"$DEV_DIR/enter_container.sh" "make MEM_TIER=$MEM_TIER_VAL $MAKE_TARGETS -j\$(nproc)"
	else
		"$DEV_DIR/enter_container.sh" "make $MAKE_TARGETS -j\$(nproc)"
	fi
	if [ -n "$OUT_DIR" ]; then
		echo "===> Syncing PC $BIT_LABEL binaries to mirror ($TYPE)..."
		mkdir -p $OUT_DIR
		MODE=$(echo "$TYPE" | sed 's/^all$//')
		if [ "$TYPE" = "all" ]; then
			cp $DIR_BUILD/${BIN_BASE}_gl_debug   $DIR_Q2DEBUG/${BIN_BASE}_gl   || true
			cp $DIR_BUILD/${BIN_BASE}_soft_debug $DIR_Q2DEBUG/${BIN_BASE}_soft || true
			cp $DIR_BUILD/${BIN_BASE}_gl_release   $DIR_Q2RELEASE/${BIN_BASE}_gl   || true
			cp $DIR_BUILD/${BIN_BASE}_soft_release $DIR_Q2RELEASE/${BIN_BASE}_soft || true
		else
			cp $DIR_BUILD/${BIN_BASE}_gl_${TYPE}   $OUT_DIR/${BIN_BASE}_gl   || true
			cp $DIR_BUILD/${BIN_BASE}_soft_${TYPE} $OUT_DIR/${BIN_BASE}_soft || true
		fi
	fi
}

function task_soft {
	TYPE=${1:-debug}
	if [ "$TYPE" == "debug" ]; then
		MAKE_TARGET="debug.soft"
		BUILDER_ARGS="--no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG"
	else
		MAKE_TARGET="soft"
		BUILDER_ARGS="--release --no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE"
	fi
	"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast -j\$(nproc) --output-sync=target $MAKE_TARGET"
	echo "===> Syncing binaries to mirror ($TYPE)..."
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py $BUILDER_ARGS --no-cdi"
}

function task_gl {
	TYPE=${1:-debug}
	if [ "$TYPE" == "debug" ]; then
		MAKE_TARGET="debug.gl"
		BUILDER_ARGS="--no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG"
	else
		MAKE_TARGET="gl"
		BUILDER_ARGS="--release --no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE"
	fi
	"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast -j\$(nproc) --output-sync=target $MAKE_TARGET"
	echo "===> Syncing GL binary to mirror ($TYPE)..."
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py $BUILDER_ARGS --no-cdi"
}

function task_dc {
	TYPE=${1:-debug}
	if [ "$TYPE" == "debug" ]; then
		MAKE_TARGET="debug.binaries"
		BUILDER_ARGS="--no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG"
	else
		MAKE_TARGET="binaries"
		BUILDER_ARGS="--release --no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE"
	fi
	"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast -j\$(nproc) --output-sync=target $MAKE_TARGET"
	echo "===> Syncing DC binaries (GL & Soft) to mirror ($TYPE)..."
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py $BUILDER_ARGS --no-cdi"
}

function task_launcher {
	TYPE=${1:-debug}
	"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast launcher"
	echo "===> Syncing launcher to mirrors..."
	# Sync to both mirrors to be safe if a type isn't specified, or just requested one
	if [ "$TYPE" == "all" ]; then
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG --no-cdi"
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE --no-cdi"
	elif [ "$TYPE" == "debug" ]; then
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG --no-cdi"
	else
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --no-assets --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE --no-cdi"
	fi
}



function task_clean {
	SUB=$1
	[ $# -gt 0 ] && shift
	case "$SUB" in
		all)
			echo "===> Cleaning ALL build artifacts..."
			"$DEV_DIR/enter_container.sh" "make cleanall"
			rm -rf $DIR_BUILD/
			rm -f $DIR_RELEASE/*.cdi
			rm -f $DIR_Q2DEBUG/*.bin $DIR_Q2DEBUG/*.gl $DIR_Q2DEBUG/*.soft
			rm -f $DIR_Q2RELEASE/*.bin $DIR_Q2RELEASE/*.gl $DIR_Q2RELEASE/*.soft
			;;
		debug)
			echo "===> Cleaning DEBUG compiled objects..."
			rm -rf $DIR_BUILD/pc32/debug $DIR_BUILD/pc64/debug $DIR_BUILD/dc/debug
			rm -f $DIR_BUILD/*_debug.elf $DIR_BUILD/*_debug.bin
			rm -f $CDI_DC_DEBUG
			rm -f $DIR_Q2DEBUG/*.bin $DIR_Q2DEBUG/*.gl $DIR_Q2DEBUG/*.soft
			;;
		release)
			echo "===> Cleaning RELEASE compiled objects..."
			rm -rf $DIR_BUILD/pc32/release $DIR_BUILD/pc64/release $DIR_BUILD/dc/release
			rm -f $DIR_BUILD/*_release.elf $DIR_BUILD/*_release.bin
			rm -f $CDI_DC_RELEASE
			rm -f $DIR_Q2RELEASE/*.bin $DIR_Q2RELEASE/*.gl $DIR_Q2RELEASE/*.soft
			;;
		pc32)
			echo "===> Cleaning PC 32-bit artifacts..."
			rm -rf $DIR_BUILD/pc32
			rm -f $DIR_Q2DEBUG/${PC32_BIN_BASE}_* $DIR_Q2RELEASE/${PC32_BIN_BASE}_*
			;;
		pc64)
			echo "===> Cleaning PC 64-bit artifacts..."
			rm -rf $DIR_BUILD/pc64
			rm -f $DIR_Q2DEBUG/${PC64_BIN_BASE}_* $DIR_Q2RELEASE/${PC64_BIN_BASE}_*
			;;
		dc)
			echo "===> Cleaning DC artifacts..."
			rm -rf $DIR_BUILD/dc
			rm -f $DIR_Q2DEBUG/*.bin $DIR_Q2RELEASE/*.bin
			rm -f $CDI_DC_DEBUG $CDI_DC_RELEASE
			;;
		*)
			echo "===> Cleaning ALL compilation artifacts..."
			"$DEV_DIR/enter_container.sh" "make cleanall"
			rm -rf $DIR_BUILD/
			rm -f $DIR_Q2DEBUG/*.bin $DIR_Q2DEBUG/*.gl $DIR_Q2DEBUG/*.soft
			rm -f $DIR_Q2RELEASE/*.bin $DIR_Q2RELEASE/*.gl $DIR_Q2RELEASE/*.soft
			;;
	esac
}
