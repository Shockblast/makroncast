#!/bin/bash

function task_pc {
	TYPE=${1:-debug}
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
			rm -f $DIR_Q2DEBUG/*.bin
			rm -f $DIR_Q2RELEASE/*.bin
			;;
		debug)
			echo "===> Cleaning DEBUG compiled objects..."
			rm -rf $DIR_BUILD/debug
			rm -f $DIR_BUILD/*_debug.elf $DIR_BUILD/*_debug.bin
			rm -f $CDI_DC_DEBUG
			rm -f $DIR_Q2DEBUG/*.bin
			;;
		release)
			echo "===> Cleaning RELEASE compiled objects..."
			rm -rf $DIR_BUILD/release
			rm -f $DIR_BUILD/*_release.elf $DIR_BUILD/*_release.bin
			rm -f $CDI_DC_RELEASE
			rm -f $DIR_Q2RELEASE/*.bin
			;;
		*)
			echo "===> Cleaning ALL compilation artifacts..."
			"$DEV_DIR/enter_container.sh" "make cleanall"
			rm -rf $DIR_BUILD/
			rm -f $DIR_Q2DEBUG/*.bin
			rm -f $DIR_Q2RELEASE/*.bin
			;;
	esac
}
