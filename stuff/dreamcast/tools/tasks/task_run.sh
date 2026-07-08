#!/bin/bash

function task_run {
	TYPE=${1:-debug}
	REND=$2

	# Smart swap: if first arg is a renderer, default type to debug
	if [ "$TYPE" == "gl" ] || [ "$TYPE" == "soft" ]; then
		REND=$TYPE
		TYPE="debug"
	fi

	if [ "$TYPE" == "release" ]; then
		export MKDC_RUN_CDI="$CDI_DC_RELEASE"
	else
		export MKDC_RUN_CDI="$CDI_DC_DEBUG"
	fi

	export MKDC_RUN_REND=$REND
	export MKDC_RUN_TYPE=$TYPE
	"$DEV_DIR/run_emu.sh"
}

function task_run_pc {
	TYPE=${1:-debug}
	RENDER=${2:-gl}
	ARCH=${3:-64}  # 64 (default) or 32

	if [ "$ARCH" == "64" ]; then
		BIN_NAME="${PC64_BIN_BASE}_$RENDER"
	else
		BIN_NAME="${PC32_BIN_BASE}_$RENDER"
	fi

	if [ "$TYPE" == "release" ]; then
		DIR="$DIR_Q2RELEASE"
	else
		DIR="$DIR_Q2DEBUG"
	fi

	BIN="$DIR/$BIN_NAME"

	if [ ! -f "$BIN" ]; then
		echo "Error: $BIN not found. Build it first with ./mkdc pc $TYPE (or ./mkdc pc-arch 32|64 $TYPE)"
		echo "Available in $DIR:"
		ls -1 "$DIR"/makroncast_* 2>/dev/null || echo "  (none)"
		exit 1
	fi

	echo "===> Running PC $ARCH-bit $RENDER binary ($TYPE)..."
	cd "$DIR"

	# Shift the type, render, and arch arguments
	[ $# -ge 1 ] && shift
	[ $# -ge 1 ] && shift
	[ $# -ge 1 ] && shift

	./"$BIN_NAME" "$@"
}

function task_gdb_pc {
	TYPE=${1:-debug}
	RENDER=${2:-soft}
	ARCH=${3:-64}  # 64 (default) or 32

	if [ "$ARCH" == "64" ]; then
		BIN_NAME="${PC64_BIN_BASE}_$RENDER"
	else
		BIN_NAME="${PC32_BIN_BASE}_$RENDER"
	fi

	# Shift the first three arguments (type, render, arch)
	[ $# -ge 3 ] && shift 3

	if [ "$TYPE" == "release" ]; then
		DIR="$DIR_Q2RELEASE"
	else
		DIR="$DIR_Q2DEBUG"
	fi

	BIN="./$DIR/$BIN_NAME"

	if [ ! -f "$BIN" ]; then
		echo "Error: $BIN not found."
		exit 1
	fi

	echo "===> Debugging PC $ARCH-bit $RENDER binary ($TYPE)..."
	echo "GDB Args: +set basedir $DIR +set vid_ref $RENDER $@"
	gdb --args "$BIN" +set basedir "$DIR" +set vid_ref "$RENDER" "$@"
}

function task_debug {
	ELF="$ELF_DC_SOFT_DEBUG"
	if [ "$1" == "gl" ]; then
		ELF="$ELF_DC_GL_DEBUG"
	fi

	if [ ! -f "$ELF" ]; then
			echo "Error: $ELF not found."
			exit 1
	fi

	echo "===> Starting GDB Remote Session for SH-4 ($ELF)..."
	gdb-multiarch \
		-ex "set arch sh4" \
		-ex "set endian little" \
		-ex "set can-use-hw-watchpoints 0" \
		-ex "target remote $GDB_HOST:$GDB_PORT" \
		"$ELF"
}

function task_shell {
	"$DEV_DIR/enter_container.sh" "$@"
}
