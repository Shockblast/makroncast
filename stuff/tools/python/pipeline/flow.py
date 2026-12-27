from config import cfg
from model.paths import get_resolver


class AssetPipeline:
    """Orchestrates the full asset pipeline: unpack → cook → sync → cdi.

    Asset view lives once in sync/views.py (dc/pc), consumed by sync,
    build and cdi's from-sources stage.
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
    def cook_flares(flags: dict):
        from cook import bsp_flares
        if flags.get("import"):
            bsp_flares.cmd_import_flares(flags.get("name"), bool(flags.get("force")))
        else:
            bsp_flares.cmd_compile_flares(flags.get("name"), bool(flags.get("force")))

    @staticmethod
    def cook_mcbsp(flags: dict):
        from cook.mcbsp import cmd_cook_mcbsp
        cmd_cook_mcbsp(flags)

    @staticmethod
    def cook_fanstrip(flags: dict):
        from cook.fanstrip import cmd_cook_fanstrip
        cmd_cook_fanstrip(flags)

    @staticmethod
    def cook_mcmd2(flags: dict):
        from cook.mcmd2 import cmd_cook_mcmd2
        cmd_cook_mcmd2(flags)

    @staticmethod
    def cook_glowmask(flags: dict):
        from cook.glowmask import cmd_cook_glowmask
        cmd_cook_glowmask(flags)

    @staticmethod
    def cook_glowlist(flags: dict):
        from cook.glowlist import cmd_cook_glowlist
        cmd_cook_glowlist(flags)

    @staticmethod
    def cook_spinner2(flags: dict):
        from cook.spinner2 import cmd_cook_spinner2
        cmd_cook_spinner2(flags)

    @staticmethod
    def cook_atlas(flags: dict):
        from cook.atlas import cmd_cook_atlas
        cmd_cook_atlas(flags)

    @staticmethod
    def cook_pak(flags: dict):
        from cook.pak import cmd_cook_pak
        cmd_cook_pak(flags)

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
