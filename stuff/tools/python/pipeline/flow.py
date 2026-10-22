from config import cfg
from model.paths import get_resolver


class AssetPipeline:
    """Orchestrates the full asset pipeline: unpack → cook → sync → cdi.

    NOTE (M5.3): the old full_build() (inline flag dicts) is gone:
    build/engine.py::cmd_build is the single full-build entry point, and
    the flag sets live once in sync/cdi.py (DC_DISC_SYNC_FLAGS /
    DC_DISC_COOK_TEX_FLAGS).
    """

    @staticmethod
    def unpack(flags: dict):
        from unpack.pak import cmd_unpack
        cmd_unpack(flags)

    @staticmethod
    def cook_tex(flags: dict):
        from cook.tex import cmd_cook_tex
        cmd_cook_tex(flags)

    @staticmethod
    def dedup(flags: dict = {}):
        from cook.dedup import cmd_dedup
        cmd_dedup(flags)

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
    def cook_flares(args: list[str]):
        from cook.bsp_flares import process_bsp_flares
        from model.paths import get_resolver
        import os
        maps_dir = get_resolver().staging_maps()
        if maps_dir.is_dir():
            for entry in sorted(os.listdir(str(maps_dir))):
                if entry.lower().endswith('.bsp'):
                    process_bsp_flares(str(maps_dir / entry), str(maps_dir))

    @staticmethod
    def cook_mcbsp(flags: dict):
        from cook.mcbsp import cmd_cook_mcbsp
        cmd_cook_mcbsp(flags)

    @staticmethod
    def cook_mcmd2(flags: dict):
        from cook.mcmd2 import cmd_cook_mcmd2
        cmd_cook_mcmd2(flags)

    @staticmethod
    def cook_atlas(flags: dict):
        from cook.atlas import cmd_cook_atlas
        cmd_cook_atlas(flags)

    @staticmethod
    def sync(flags: dict):
        from sync.engine import cmd_sync
        cmd_sync(flags)

    @staticmethod
    def cdi(flags: dict = {}):
        from sync.cdi import cmd_cdi
        cmd_cdi(flags)

    @staticmethod
    def strip(flags: dict = {}):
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
