from config import cfg, enter_container
from model.paths import get_resolver


class AssetPipeline:
    """Orchestrates the full asset pipeline: unpack → cook → sync → cdi."""

    @staticmethod
    def full_build(type_: str = "debug", skip_assets: bool = False):
        build_type = "release" if type_ == "release" else "debug"
        release = build_type == "release"

        # 1. Compile
        make_target = "debug.binaries" if not release else "binaries"
        enter_container(f"make PLATFORM=dreamcast {make_target} -j$(nproc)")
        enter_container("make PLATFORM=dreamcast launcher")

        # 2. Sync binaries to mirror
        from build.engine import _sync_dc_binaries
        out = cfg.mirror_for(build_type)
        _sync_dc_binaries(out, release=release)

        if skip_assets:
            return

        # 3. Cook assets
        from cook.tex import cmd_cook_tex
        from cook.md2 import cmd_cook_md2lite, cmd_cook_md2stripped
        from sync.engine import cmd_sync
        from sync.cdi import cmd_cdi

        cmd_cook_tex({"png": True, "pvr": True, "dxt": False, "jobs": None})
        cmd_cook_md2lite([])

        # 4. Sync all assets to mirror
        cmd_sync({"type": build_type,
                  "lowercase": True, "q2": True,
                  "wal": False, "pcx": False, "tga": False,
                  "bsp": True, "md2": True, "md2lite": True,
                  "wav": True, "ogg": True, "cin": True,
                  "png": False, "dxt": False, "pvr": True, "dt": False,
                  "adpcm": True, "roq": True,
                  "core": True, "cfg": True, "bench": False})

        # 5. Package CDI
        cmd_cdi({"type": build_type})

    @staticmethod
    def unpack(flags: dict):
        from unpack.pak import cmd_unpack
        cmd_unpack(flags)

    @staticmethod
    def cook_tex(flags: dict):
        from cook.tex import cmd_cook_tex
        cmd_cook_tex(flags)

    @staticmethod
    def cook_snd(flags: dict):
        from cook.snd import cmd_cook_snd
        cmd_cook_snd(flags)

    @staticmethod
    def cook_vid(flags: dict):
        from cook.vid import cmd_cook_vid
        cmd_cook_vid(flags)

    @staticmethod
    def cook_bsp(args: list[str]):
        from cook.bsp import cmd_cook_bsp
        cmd_cook_bsp(args)

    @staticmethod
    def cook_bsplite(args: list[str], remove: bool = False):
        from cook.bsp import cmd_bsplite
        cmd_bsplite(args, remove=remove)

    @staticmethod
    def cook_md2lite(args: list):
        from cook.md2 import cmd_cook_md2lite
        cmd_cook_md2lite(args)

    @staticmethod
    def cook_md2stripped(args: list):
        from cook.md2 import cmd_cook_md2stripped
        cmd_cook_md2stripped(args)

    @staticmethod
    def cook_atlas(flags: dict):
        from cook.atlas import cmd_cook_atlas
        cmd_cook_atlas(flags)

    @staticmethod
    def cook_blob():
        from cook.blob import cmd_cook_blob
        cmd_cook_blob()

    @staticmethod
    def sync(flags: dict):
        from sync.engine import cmd_sync
        cmd_sync(flags)

    @staticmethod
    def cdi(flags: dict):
        from sync.cdi import cmd_cdi
        cmd_cdi(flags)

    @staticmethod
    def strip(flags: dict):
        from sync.strip import cmd_strip
        cmd_strip(flags)

    @staticmethod
    def lowercase_staging():
        from config import lowercase_tree
        lowercase_tree(str(cfg.ASSETS_DIR))
        print("[COOK] Lowercase applied to staging.")

    @staticmethod
    def delete_unused(staging_dir: str):
        from unpack.pak import _delete_unused
        _delete_unused(staging_dir)
