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
	
	if [ "$TYPE" == "release" ]; then
		DIR="$DIR_Q2RELEASE"
	else
		DIR="$DIR_Q2DEBUG"
	fi
	
	BIN_NAME="${PC_BIN_BASE}_$RENDER"
	BIN="$DIR/$BIN_NAME"

	if [ ! -f "$BIN" ]; then
		echo "Error: $BIN not found. Build it first with ./mkdc pc $TYPE"
		echo "Available in $DIR:"
		ls -1 "$DIR"/${PC_BIN_BASE}_* 2>/dev/null || echo "  (none)"
		exit 1
	fi

	echo "===> Running PC $RENDER binary ($TYPE)..."
	cd "$DIR"
	
	# Shift the type and render arguments if they exist
	[ $# -ge 1 ] && shift
	[ $# -ge 1 ] && shift

	./"$BIN_NAME" "$@"
}

function task_gdb_pc {
	TYPE=${1:-debug}
	RENDER=${2:-soft}
	
	# Shift the first two arguments (type and render)
	[ $# -ge 2 ] && shift 2

	if [ "$TYPE" == "release" ]; then
		DIR="$DIR_Q2RELEASE"
	else
		DIR="$DIR_Q2DEBUG"
	fi
	
	BIN_NAME="${PC_BIN_BASE}_$RENDER"
	BIN="./$DIR/$BIN_NAME"

	if [ ! -f "$BIN" ]; then
		echo "Error: $BIN not found."
		exit 1
	fi

	echo "===> Debugging PC $RENDER binary ($TYPE)..."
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
		-ex "source stuff/gdb/common" \
		-ex "target remote $GDB_HOST:$GDB_PORT" \
		"$ELF"
}

function task_shell {
	"$DEV_DIR/enter_container.sh" "$@"
}
