#!/bin/bash

function task_build_flow {
	TYPE=$1
	[ $# -gt 0 ] && shift
	case "$TYPE" in
		release)
			echo "===> Starting FULL RELEASE BUILD..."
			"$DEV_DIR/enter_container.sh" "make launcher"
			"$DEV_DIR/enter_container.sh" "make binaries"
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --gamedata gamedata --out gamedata/q2release $@"
			;;
		*)
			echo "===> Starting FULL DEBUG BUILD..."
			"$DEV_DIR/enter_container.sh" "make launcher"
			"$DEV_DIR/enter_container.sh" "make debug.soft debug.gl"
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --manifest stuff/dreamcast/dev_assets.txt --gamedata gamedata --out gamedata/q2debug $@"
			;;
	esac
}

function task_cdi {
	TYPE=$1
	[ $# -gt 0 ] && shift
	case "$TYPE" in
		release)
			echo "===> Packaging Release CDI..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --gamedata gamedata --out gamedata/q2release $@"
			;;
		*)
			echo "===> Packaging Debug CDI..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --manifest stuff/dreamcast/dev_assets.txt --gamedata gamedata --out gamedata/q2debug $@"
			;;
	esac
}
