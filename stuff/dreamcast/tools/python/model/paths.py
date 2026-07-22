from pathlib import Path

import config


class PathResolver:
    def __init__(self, cfg: config.Config):
        self._cfg = cfg

    def staging_maps(self) -> Path:
        return self._cfg.ASSETS_DIR / "maps"

    def staging_pics(self) -> Path:
        return self._cfg.ASSETS_DIR / "pics"

    def atlas_script(self) -> Path:
        return self._cfg.OTHERS_DIR / "atlas_pack.py"

    def unused_manifest(self) -> Path:
        return self._cfg.MANIFESTS_DIR / "unused_assets.txt"

    def blob_shadow_src(self) -> Path:
        return self._cfg.BLOB_SHADOW_DIR

    def blob_shadow_dst(self) -> Path:
        return self._cfg.ASSETS_DIR / "models" / "objects" / "blob_shadow"

    def fullmd2_pak(self, name: str) -> Path:
        return self._cfg.FULLMD2_DIR / name

    def bench_maps(self) -> Path:
        return self._cfg.BENCHMAPS_DIR

    def config_file(self, name: str) -> Path:
        return self._cfg.CONFIGS_DIR / name

    def default_cfg(self) -> Path:
        return self._cfg.ASSETS_DIR / "default.cfg"

    def mirror_default_cfg(self, type_: str) -> Path:
        return self._cfg.mirror_for(type_) / "baseq2" / "default.cfg"

    def baseq2_dir(self, type_: str) -> Path:
        return self._cfg.mirror_for(type_) / "baseq2"

    def elf_dc(self, rend: str, type_: str) -> Path:
        suffix = "_release" if type_ == "release" else "_debug"
        return self._cfg.BUILD_DIR / f"makroncast_dc_{rend}{suffix}.elf"

    def bin_dc(self, rend: str, type_: str) -> Path:
        suffix = "_release" if type_ == "release" else "_debug"
        return self._cfg.BUILD_DIR / f"makroncast_dc_{rend}{suffix}.bin"

    def pc_binary(self, arch: int, rend: str, type_: str) -> Path:
        base = self._cfg.pc_bin_base(arch)
        suffix = "_debug" if type_ == "debug" else "_release"
        return self._cfg.BUILD_DIR / f"{base}_{rend}{suffix}"

    def mirror_pc_binary(self, arch: int, rend: str, type_: str) -> Path:
        base = self._cfg.pc_bin_base(arch)
        return self._cfg.mirror_for(type_) / f"{base}_{rend}"

    def mirror_dc_binary(self, rend: str, type_: str) -> Path:
        return self._cfg.mirror_for(type_) / f"makroncast_dc_{rend}.bin"

    def launcher_elf(self) -> Path:
        return self._cfg.BUILD_DIR / "launcher.elf"


_resolver: PathResolver | None = None


def get_resolver() -> PathResolver:
    global _resolver
    if _resolver is None:
        _resolver = PathResolver(config.cfg)
    return _resolver
