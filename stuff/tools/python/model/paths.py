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

    def minimum_manifest(self) -> Path:
        return self._cfg.MANIFESTS_DIR / "minimum.txt"

    def core_manifest(self) -> Path:
        return self._cfg.MANIFESTS_DIR / "core.txt"

    def dc_exclude_manifest(self) -> Path:
        return self._cfg.MANIFESTS_DIR / "dc-exclude.txt"

    def pc_exclude_manifest(self) -> Path:
        return self._cfg.MANIFESTS_DIR / "pc-exclude.txt"

    def blob_shadow_src(self) -> Path:
        return self._cfg.BLOB_SHADOW_DIR

    def blob_shadow_dst(self) -> Path:
        return self._cfg.QUAKE2_DIR / "baseq2" / "models" / "objects" / "blob_shadow"

    def bench_maps(self) -> Path:
        return self._cfg.BENCHMAPS_DIR

    def config_file(self, name: str) -> Path:
        return self._cfg.CONFIGS_DIR / name

    def default_cfg(self) -> Path:
        return self._cfg.ASSETS_DIR / "default.cfg"

    def baseq2_dir(self) -> Path:
        return self._cfg.QUAKE2_DIR / "baseq2"

    def elf_dc(self, rend: str, type_: str) -> Path:
        suffix = f"_{type_}"
        return self._cfg.BUILD_DIR / f"makroncast_dc_{rend}{suffix}.elf"

    def bin_dc(self, rend: str, type_: str) -> Path:
        suffix = f"_{type_}"
        return self._cfg.BUILD_DIR / f"makroncast_dc_{rend}{suffix}.bin"

    def pc_binary(self, arch: int, rend: str, type_: str) -> Path:
        base = self._cfg.pc_bin_base(arch)
        suffix = f"_{type_}"
        return self._cfg.BUILD_DIR / f"{base}_{rend}{suffix}"

    def mirror_pc_binary(self, arch: int, rend: str, type_: str) -> Path:
        base = self._cfg.pc_bin_base(arch)
        return self._cfg.QUAKE2_DIR / f"{base}_{rend}_{type_}"

    def mirror_dc_binary(self, rend: str, type_: str) -> Path:
        return self._cfg.QUAKE2_DIR / f"makroncast_dc_{rend}_{type_}.bin"

    def launcher_elf(self) -> Path:
        return self._cfg.BUILD_DIR / "launcher.elf"


_resolver: PathResolver | None = None


def get_resolver() -> PathResolver:
    global _resolver
    if _resolver is None:
        _resolver = PathResolver(config.cfg)
    return _resolver
