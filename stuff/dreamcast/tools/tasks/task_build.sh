#!/bin/bash

function task_pc {
	TYPE=${1:-debug}
	case "$TYPE" in
		release)
			echo "===> Compiling PC binaries (RELEASE: GL & Soft)..."
			"$DEV_DIR/enter_container.sh" "make pc.gl pc.soft -j\$(nproc)"
			echo "===> Syncing PC binaries to mirror (RELEASE)..."
			mkdir -p gamedata/q2release
			cp build/makroncast_pc_gl_release gamedata/q2release/makroncast_pc_gl || true
			cp build/makroncast_pc_soft_release gamedata/q2release/makroncast_pc_soft || true
			;;
		all)
			echo "===> Compiling ALL PC binaries (Debug & Release, GL & Soft)..."
			"$DEV_DIR/enter_container.sh" "make pc -j\$(nproc)"
			echo "===> Syncing ALL PC binaries to mirrors..."
			mkdir -p gamedata/q2debug gamedata/q2release
			cp build/makroncast_pc_gl_debug gamedata/q2debug/makroncast_pc_gl || true
			cp build/makroncast_pc_soft_debug gamedata/q2debug/makroncast_pc_soft || true
			cp build/makroncast_pc_gl_release gamedata/q2release/makroncast_pc_gl || true
			cp build/makroncast_pc_soft_release gamedata/q2release/makroncast_pc_soft || true
			;;
		*)
			echo "===> Compiling PC binaries (DEBUG: GL & Soft)..."
			"$DEV_DIR/enter_container.sh" "make pc.debug.gl pc.debug.soft -j\$(nproc)"
			echo "===> Syncing PC binaries to mirror (DEBUG)..."
			mkdir -p gamedata/q2debug
			cp build/makroncast_pc_gl_debug gamedata/q2debug/makroncast_pc_gl || true
			cp build/makroncast_pc_soft_debug gamedata/q2debug/makroncast_pc_soft || true
			;;
	esac
}

function task_soft {
	TYPE=${1:-debug}
	if [ "$TYPE" == "debug" ]; then
		MAKE_TARGET="debug.soft"
		BUILDER_ARGS="--no-assets --gamedata gamedata --out gamedata/q2debug"
	else
		MAKE_TARGET="soft"
		BUILDER_ARGS="--release --no-assets --gamedata gamedata --out gamedata/q2release"
	fi
	"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast -j\$(nproc) --output-sync=target $MAKE_TARGET"
	echo "===> Syncing binaries to mirror ($TYPE)..."
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py $BUILDER_ARGS --no-cdi"
}

function task_gl {
	TYPE=${1:-debug}
	if [ "$TYPE" == "debug" ]; then
		MAKE_TARGET="debug.gl"
		BUILDER_ARGS="--no-assets --gamedata gamedata --out gamedata/q2debug"
	else
		MAKE_TARGET="gl"
		BUILDER_ARGS="--release --no-assets --gamedata gamedata --out gamedata/q2release"
	fi
	"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast -j\$(nproc) --output-sync=target $MAKE_TARGET"
	echo "===> Syncing binaries to mirror ($TYPE)..."
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py $BUILDER_ARGS --no-cdi"
}

function task_launcher {
	TYPE=${1:-debug}
	"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast launcher"
	echo "===> Syncing launcher to mirrors..."
	# Sync to both mirrors to be safe if a type isn't specified, or just requested one
	if [ "$TYPE" == "all" ]; then
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --no-assets --gamedata gamedata --out gamedata/q2debug --no-cdi"
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --no-assets --gamedata gamedata --out gamedata/q2release --no-cdi"
	elif [ "$TYPE" == "debug" ]; then
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --no-assets --gamedata gamedata --out gamedata/q2debug --no-cdi"
	else
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --no-assets --gamedata gamedata --out gamedata/q2release --no-cdi"
	fi
}

function task_compile {
	SUB=$1
	case "$SUB" in
		release)
			echo "===> Compiling ALL binaries (RELEASE)..."
			"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast binaries launcher"
			echo "===> Syncing binaries to mirrors (RELEASE focus)..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --no-assets --gamedata gamedata --out gamedata/q2release --no-cdi"
			;;
		launcher)
			[ $# -gt 0 ] && shift
			task_launcher "$@"
			;;
		soft)
			[ $# -gt 0 ] && shift
			task_soft "$@"
			;;
		gl)
			[ $# -gt 0 ] && shift
			task_gl "$@"
			;;
		*)
			echo "===> Compiling ALL binaries (DEBUG)..."
			"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast debug.binaries launcher"
			echo "===> Syncing binaries to mirrors (DEBUG focus)..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --no-assets --gamedata gamedata --out gamedata/q2debug --no-cdi"
			;;
	esac
}

function task_clean {
	SUB=$1
	[ $# -gt 0 ] && shift
	case "$SUB" in
		all)
			echo "===> Cleaning ALL build artifacts..."
			"$DEV_DIR/enter_container.sh" "make cleanall"
			rm -rf build/
			rm -f release/*.cdi
			rm -f gamedata/q2debug/*.bin
			rm -f gamedata/q2release/*.bin
			;;
		debug)
			echo "===> Cleaning DEBUG compiled objects..."
			rm -rf build/debug
			rm -f build/*_debug.elf build/*_debug.bin
			rm -f release/makroncast_debug.cdi
			rm -f gamedata/q2debug/*.bin
			;;
		release)
			echo "===> Cleaning RELEASE compiled objects..."
			rm -rf build/release
			rm -f build/*_release.elf build/*_release.bin
			rm -f release/makroncast_release.cdi
			rm -f gamedata/q2release/*.bin
			;;
		*)
			echo "===> Cleaning ALL compilation artifacts..."
			"$DEV_DIR/enter_container.sh" "make cleanall"
			rm -rf build/
			rm -f gamedata/q2debug/*.bin
			rm -f gamedata/q2release/*.bin
			;;
	esac
}
