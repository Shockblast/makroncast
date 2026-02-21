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
