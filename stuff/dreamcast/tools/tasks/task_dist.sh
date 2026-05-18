#!/bin/bash

function task_build_flow {
	TYPE=$1
	[ $# -gt 0 ] && shift
	case "$TYPE" in
		release)
			echo "===> Starting FULL RELEASE BUILD..."
			"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast binaries launcher -j\$(nproc)"
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE $@"
			;;
		*)
			echo "===> Starting FULL DEBUG BUILD..."
			"$DEV_DIR/enter_container.sh" "make PLATFORM=dreamcast debug.binaries launcher -j\$(nproc)"
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --manifest $MANIFEST_DEV_ASSETS --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG $@"
			;;
	esac
}

function task_cdi {
	TYPE=$1
	[ $# -gt 0 ] && shift
	case "$TYPE" in
		release)
			echo "===> Packaging Release CDI..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE $@"
			;;
		*)
			echo "===> Packaging Debug CDI..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --manifest $MANIFEST_DEV_ASSETS --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG $@"
			;;
	esac
}

function task_sync_assets {
	TYPE=$1
	[ $# -gt 0 ] && shift
	case "$TYPE" in
		release)
			echo "===> Syncing RELEASE assets to mirror..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --release --gamedata $DIR_GAMEDATA --out $DIR_Q2RELEASE --no-cdi --lowercase $@"
			;;
		*)
			echo "===> Syncing DEBUG assets to mirror..."
			"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/builder.py --manifest $MANIFEST_DEV_ASSETS --gamedata $DIR_GAMEDATA --out $DIR_Q2DEBUG --no-cdi --lowercase $@"
			;;
	esac
}
