#!/bin/bash

function task_run {
	TYPE=$1
	if [ "$TYPE" == "release" ]; then
		export MKDC_RUN_CDI="release/makroncast_release.cdi"
	else
		export MKDC_RUN_CDI="release/makroncast_debug.cdi"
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
	./"$BIN_NAME"
}

function task_debug {
	if [ ! -f "build/makroncast_soft_debug.elf" ]; then
			echo "Error: build/makroncast_soft_debug.elf not found."
			exit 1
	fi
	gdb-multiarch \
		-ex "set arch sh4" \
		-ex "set endian little" \
		-ex "set can-use-hw-watchpoints 0" \
		-ex "target remote $GDB_HOST:$GDB_PORT" \
		build/makroncast_soft_debug.elf
}

function task_shell {
	"$DEV_DIR/enter_container.sh" "$@"
}
