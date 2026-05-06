#!/bin/bash

function task_run {
	TYPE=$1
	if [ "$TYPE" == "release" ]; then
		export MKDC_RUN_CDI="release/makroncast_dc_release.cdi"
	else
		export MKDC_RUN_CDI="release/makroncast_dc_debug.cdi"
	fi
	"$DEV_DIR/run_emu.sh"
}

function task_run_pc {
	TYPE=${1:-debug}
	RENDER=${2:-gl}
	
	if [ "$TYPE" == "release" ]; then
		DIR="gamedata/q2release"
	else
		DIR="gamedata/q2debug"
	fi
	
	BIN_NAME="makroncast_pc_$RENDER"
	BIN="$DIR/$BIN_NAME"

	if [ ! -f "$BIN" ]; then
		echo "Error: $BIN not found. Build it first with ./mkdc pc $TYPE"
		echo "Available in $DIR:"
		ls -1 "$DIR"/makroncast_pc_* 2>/dev/null || echo "  (none)"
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
		DIR="gamedata/q2release"
	else
		DIR="gamedata/q2debug"
	fi
	
	BIN_NAME="makroncast_pc_$RENDER"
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
	ELF="build/makroncast_dc_soft_debug.elf"
	if [ "$1" == "gl" ]; then
		ELF="build/makroncast_dc_gl_debug.elf"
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
