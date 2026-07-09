#!/bin/bash

function task_sync_benchmaps {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "  [DEBUG] Integrating benchmark maps into $TARGET..."
	mkdir -p "$DIR_GAMEDATA/$TARGET/maps"
	if [ -d "$DIR_BENCHMAPS" ]; then
		cp -v $DIR_BENCHMAPS/*.bsp "$DIR_GAMEDATA/$TARGET/maps/"
	fi
}

function task_sync_configs {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "  [CLEAN] Refining configs in $TARGET..."
	# 1. Delete all loose configs/menus EXCEPT default.cfg
	find "$DIR_GAMEDATA/$TARGET" -maxdepth 1 -type f \( -name "*.cfg" -o -name "*.lst" -o -name "*.menu" \) ! -name "default.cfg" -exec rm -v {} \;
	
	# 2. Add our project specific configs
	echo "  [SYNC] Applying project configurations..."
	if [ "$TYPE" == "debug" ]; then
		cp -v $CFG_MKDC_DEV "$DIR_GAMEDATA/$TARGET/mkdc.menu"
		cp -v $CFG_MKQ2_DEV "$DIR_GAMEDATA/$TARGET/mkq2.cfg"
		[ -f $CFG_MAPS_LIST ] && cp -v $CFG_MAPS_LIST "$DIR_GAMEDATA/$TARGET/maps.lst"
	else
		cp -v $CFG_MKDC_PROD "$DIR_GAMEDATA/$TARGET/mkdc.menu"
		cp -v $CFG_MKQ2_PROD "$DIR_GAMEDATA/$TARGET/mkq2.cfg"
	fi
	
	# Ensure default.cfg exists (if deleted or missing, get from baseq2)
	if [ ! -f "$DIR_GAMEDATA/$TARGET/default.cfg" ] && [ -f "$DIR_GAMEDATA/baseq2/default.cfg" ]; then
		cp -v $DIR_GAMEDATA/baseq2/default.cfg "$DIR_GAMEDATA/$TARGET/"
	fi
}

function task_sync_audio {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "  [AUDIO] Syncing audio assets in $TARGET..."
	# Convert WAV to ADPCM if needed (delegates to process.py)
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/process.py --gamedata $DIR_GAMEDATA --target $TARGET --steps audio"
}

function task_strip_debug {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "  [DEBUG] Stripping asset tree for $TARGET..."
	
	# Clean video (only idlog stay)
	if [ -d "$DIR_GAMEDATA/$TARGET/video" ]; then
		find "$DIR_GAMEDATA/$TARGET/video" -type f ! -name "idlog.cin" -delete
	fi

	# Clean maps (only base1 and benchmarks stay)
	if [ -d "$DIR_GAMEDATA/$TARGET/maps" ]; then
		find "$DIR_GAMEDATA/$TARGET/maps" -type f ! -name "base1.bsp" ! -name "bench_*.bsp" -delete
	fi

	# Purge demos and saves
	rm -rf "$DIR_GAMEDATA/$TARGET/demos"
	rm -rf "$DIR_GAMEDATA/$TARGET/save"
}

function task_unpack {
	TYPE=${1:-debug}
	TARGET="assets_$TYPE"
	echo "===> Unpacking WORK AREA ($DIR_GAMEDATA/$TARGET)..."
	mkdir -p "$DIR_GAMEDATA/$TARGET"
	
	echo "  [SYNC] Syncing base files from baseq2 (excluding PAKs)..."
	# Copy everything except .pak files and PC binaries to preserve loose dir structure
	rsync -av --exclude="*.pak" --exclude="*.so" --exclude="*.dll" $DIR_GAMEDATA/baseq2/ "$DIR_GAMEDATA/$TARGET/"

	echo "  [PAK] Extracting baseq2 PAKs..."
	PAKS=$(ls $DIR_GAMEDATA/baseq2/*.pak 2>/dev/null | tr '\n' ' ')
	if [ -z "$PAKS" ]; then
		echo "  [WARN] No PAK files found in $DIR_GAMEDATA/baseq2/"
	else
		"$DEV_DIR/enter_container.sh" "python3 $PYTHON_LIB_DIR/pakextract.py -lc -o $DIR_GAMEDATA/$TARGET $PAKS"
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
	FFMPEG_PATH="$PROJECT_DIR/$BIN_FFMPEG"
	"$DEV_DIR/enter_container.sh" "python3 $PYTHON_SCRIPTS_DIR/process.py --gamedata $DIR_GAMEDATA --target assets_$TYPE --ffmpeg $FFMPEG_PATH $ARGS"
}

function task_clean_assets {
	SUB=${1:-all}
	[ $# -gt 0 ] && shift
	case "$SUB" in
		all)
			echo "===> Cleaning ALL assets, mirrors ($DIR_GAMEDATA/)..."
			rm -rf $DIR_GAMEDATA/assets* $DIR_Q2DEBUG/baseq2 $DIR_Q2RELEASE/baseq2
			;;
		debug)
			echo "===> Cleaning DEBUG staging & mirror (assets_debug, baseq2 from q2debug)..."
			rm -rf $DIR_GAMEDATA/assets_debug $DIR_Q2DEBUG/baseq2
			;;
		release)
			echo "===> Cleaning RELEASE staging & mirror (assets_release, baseq2 from q2release)..."
			rm -rf $DIR_GAMEDATA/assets_release $DIR_Q2RELEASE/baseq2
			;;
	esac
}
