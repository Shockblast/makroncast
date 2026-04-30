#!/bin/bash

function task_sync_benchmaps {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "  [DEBUG] Integrating benchmark maps into $TARGET..."
	# rm -rf "gamedata/$TARGET/maps"
	mkdir -p "gamedata/$TARGET/maps"
	if [ -d "stuff/benchmaps/maps" ]; then
		cp -v stuff/benchmaps/maps/*.bsp "gamedata/$TARGET/maps/"
	fi
}

function task_sync_configs {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "  [CLEAN] Refining configs in $TARGET..."
	# 1. Delete all loose configs/menus EXCEPT default.cfg
	find "gamedata/$TARGET" -maxdepth 1 -type f \( -name "*.cfg" -o -name "*.lst" -o -name "*.menu" \) ! -name "default.cfg" -exec rm -v {} \;
	
	# 2. Add our project specific configs
	echo "  [SYNC] Applying project configurations..."
	if [ "$TYPE" == "debug" ]; then
		cp -v stuff/configs/mkdc_dev.menu "gamedata/$TARGET/mkdc.menu"
		cp -v stuff/configs/mkq2_dev.cfg "gamedata/$TARGET/mkq2.cfg"
		[ -f stuff/maps.lst ] && cp -v stuff/maps.lst "gamedata/$TARGET/maps.lst"
	else
		cp -v stuff/configs/mkdc.menu "gamedata/$TARGET/mkdc.menu"
		cp -v stuff/configs/mkq2.cfg "gamedata/$TARGET/mkq2.cfg"
	fi
	
	# Ensure default.cfg exists (if deleted or missing, get from baseq2)
	if [ ! -f "gamedata/$TARGET/default.cfg" ] && [ -f "gamedata/baseq2/default.cfg" ]; then
		cp -v gamedata/baseq2/default.cfg "gamedata/$TARGET/"
	fi
}

function task_strip_debug {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "  [DEBUG] Stripping asset tree for $TARGET..."
	
	# Clean video (only idlog stay)
	if [ -d "gamedata/$TARGET/video" ]; then
		find "gamedata/$TARGET/video" -type f ! -name "idlog.cin" -delete
	fi

	# Clean maps (only base1 and benchmarks stay)
	if [ -d "gamedata/$TARGET/maps" ]; then
		find "gamedata/$TARGET/maps" -type f ! -name "base1.bsp" ! -name "bench_*.bsp" -delete
	fi

	# Purge demos and saves
	rm -rf "gamedata/$TARGET/demos"
	rm -rf "gamedata/$TARGET/save"
}

function task_unpack {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "===> Unpacking WORK AREA (gamedata/$TARGET)..."
	mkdir -p "gamedata/$TARGET"
	
	echo "  [SYNC] Syncing base files from baseq2 (excluding PAKs)..."
	# Copy everything except .pak files and PC binaries to preserve loose dir structure
	rsync -av --exclude="*.pak" --exclude="*.so" --exclude="*.dll" gamedata/baseq2/ "gamedata/$TARGET/"

	echo "  [PAK] Extracting baseq2 PAKs..."
	PAKS=$(ls gamedata/baseq2/*.pak 2>/dev/null | tr '\n' ' ')
	if [ -z "$PAKS" ]; then
		echo "  [WARN] No PAK files found in gamedata/baseq2/"
	else
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_LIB_DIR/pakextract.py -lc -o gamedata/$TARGET $PAKS"
	fi
	
	if [ "$TYPE" == "debug" ]; then
		task_sync_benchmaps "$TYPE"
		task_strip_debug "$TYPE"
	fi

	task_sync_configs "$TYPE"
}

function task_cook {
	TYPE=${1:-debug}
	if [ "$TYPE" != "debug" ] && [ "$TYPE" != "release" ]; then
		# If user passed a step like --steps, we need to shift differently
		# but let's just handle the type first
		TYPE="debug"
	else
		[ $# -gt 0 ] && shift
	fi
	STEPS=$1
	ARGS=""
	[ ! -z "$STEPS" ] && ARGS="--steps $STEPS"
	echo "===> Cooking assets in WORK AREA (assets_$TYPE)..."
	FFMPEG_PATH="$PROJECT_DIR/stuff/dreamcast/bin/ffmpeg"
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/process.py --gamedata gamedata --target assets_$TYPE --ffmpeg $FFMPEG_PATH $ARGS"
}

function task_clean_assets {
	SUB=${1:-all}
	[ $# -gt 0 ] && shift
	case "$SUB" in
		all)
			echo "===> Cleaning ALL assets, mirrors (gamedata/)..."
			rm -rf gamedata/assets* gamedata/q2debug/baseq2 gamedata/q2release/baseq2
			;;
		debug)
			echo "===> Cleaning DEBUG staging & mirror (assets_debug, baseq2 from q2debug)..."
			rm -rf gamedata/assets_debug gamedata/q2debug/baseq2
			;;
		release)
			echo "===> Cleaning RELEASE staging & mirror (assets_release, baseq2 from q2release)..."
			rm -rf gamedata/assets_release gamedata/q2release/baseq2
			;;
	esac
}
