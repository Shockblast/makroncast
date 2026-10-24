#!/usr/bin/env python3
"""mkdc doctor: read-only environment sanity checks.

Each check is an independent, side-effect-free function returning a Check.
`cmd_doctor` runs them in order, prints one line each plus a summary, and
exits 1 when any check FAILs (0 otherwise). Never modifies anything.

Micro-tasks (see plan mkdc-tooling.md):
  M1.4 dirs:      BUILD/RELEASE/GAMEDATA/ASSETS/QUAKE2/baseq2 exist.
  M1.5 manifests: config sources + minimum/core/dc-exclude parse.
Later: M1.1 podman/container, M1.2 tool binaries, M1.3 emulators,
  M1.6 mirror bins, M1.7 launcher, M1.8 mirror sanity, M1.9 CDI freshness.
"""

import json
import sys
from dataclasses import dataclass


@dataclass
class Check:
    id: str
    label: str
    level: str  # "OK" | "WARN" | "FAIL"
    detail: str
    hint: str = ""


def _ok(id_: str, label: str, detail: str) -> Check:
    return Check(id_, label, "OK", detail)


def _warn(id_: str, label: str, detail: str, hint: str = "") -> Check:
    return Check(id_, label, "WARN", detail, hint)


def _fail(id_: str, label: str, detail: str, hint: str = "") -> Check:
    return Check(id_, label, "FAIL", detail, hint)


# ── M1.4: directories ──

def check_dirs() -> list:
    from config import cfg

    wanted = [
        ("dirs.build", "BUILD_DIR", cfg.BUILD_DIR, "./mkdc dc / pc"),
        ("dirs.release", "RELEASE_DIR", cfg.RELEASE_DIR, "./mkdc cdi"),
        ("dirs.gamedata", "GAMEDATA_DIR", cfg.GAMEDATA_DIR, "./mkdc unpack"),
        ("dirs.assets", "ASSETS_DIR", cfg.ASSETS_DIR, "./mkdc unpack (staging)"),
        ("dirs.quake2", "QUAKE2_DIR", cfg.QUAKE2_DIR, "./mkdc sync (mirror)"),
        ("dirs.baseq2", "QUAKE2_DIR/baseq2", cfg.QUAKE2_DIR / "baseq2",
         "./mkdc sync --core"),
    ]
    out = []
    for id_, label, path, maker in wanted:
        if path.exists():
            out.append(_ok(id_, label, str(path)))
        else:
            out.append(_warn(id_, label, f"missing: {path}",
                             f"Create it by running {maker}"))
    return out


# ── M1.5: config sources + manifests ──

def _check_file(id_: str, label: str, path, missing_level: str,
                missing_hint: str) -> Check:
    if path.exists():
        if path.is_file() or path.is_dir():
            return _ok(id_, label, str(path))
        return _fail(id_, label, f"not a file/dir: {path}",
                     "Check config.py.example / config.local.py paths")
    if missing_level == "FAIL":
        return _fail(id_, label, f"missing: {path}", missing_hint)
    return _warn(id_, label, f"missing: {path}", missing_hint)


def _check_manifest(id_: str, label: str, path, required: bool) -> Check:
    """Existence + parse check for manifest files (minimum/core/dc-exclude)."""
    if not path.exists():
        if required:
            return _fail(id_, label, f"missing: {path}",
                         "Restore it from git (stuff/dreamcast/)")
        return _warn(id_, label, f"missing: {path} (built-in fallback active)",
                     "Restore it from git to silence this warning")
    try:
        from lib.manifest import parse_manifest
        patterns = parse_manifest(str(path))
        n_inc = sum(1 for _, ex in patterns if not ex)
        n_exc = sum(1 for _, ex in patterns if ex)
        return _ok(id_, label, f"{path} ({n_inc} includes, {n_exc} excludes)")
    except Exception as exc:
        level = "FAIL" if required else "WARN"
        return Check(id_, label, level, f"unparseable: {path} ({exc})",
                     "Fix the file syntax (# comments, one pattern per line)")


def check_manifests() -> list:
    from config import cfg
    from model.paths import get_resolver

    r = get_resolver()
    return [
        _check_file("cfg.mkdc-dev", "CFG_MKDC_DEV", cfg.CFG_MKDC_DEV,
                    "WARN", "Needed for ./mkdc sync --cfg (dev menu)"),
        _check_file("cfg.mkdc-prod", "CFG_MKDC_PROD", cfg.CFG_MKDC_PROD,
                    "WARN", "Needed for ./mkdc sync --cfg (prod menu)"),
        _check_file("cfg.mkq2", "CFG_MKQ2", cfg.CFG_MKQ2,
                    "WARN", "Needed for ./mkdc sync --cfg"),
        _check_file("cfg.benchmaps", "BENCHMAPS_DIR", cfg.BENCHMAPS_DIR,
                    "WARN", "Needed for ./mkdc sync --bench only"),
        _check_manifest("manifest.minimum", "minimum.txt",
                        r.minimum_manifest(), required=True),
        _check_manifest("manifest.core", "core.txt",
                        r.core_manifest(), required=False),
        _check_manifest("manifest.dc-exclude", "dc-exclude.txt",
                        r.dc_exclude_manifest(), required=False),
    ]


# ── M1.1: host environment (podman + container) ──

def _podman_state(container: str) -> tuple:
    """Return (status, detail) without modifying anything.

    status is one of "missing" (no podman), "no-container", "stopped",
    "running" or "error".
    """
    import shutil
    import subprocess
    if not shutil.which("podman"):
        return "missing", "podman not found on PATH"
    try:
        r = subprocess.run(
            ["podman", "inspect", "-f", "{{.State.Running}}", container],
            capture_output=True, text=True, timeout=15)
    except Exception as exc:
        return "error", f"podman inspect failed ({exc})"
    if r.returncode != 0:
        return "no-container", f"container '{container}' not found"
    return ("running" if r.stdout.strip() == "true" else "stopped",
            f"container '{container}'")


def check_env() -> list:
    import sys as _sys
    from config import cfg

    out = [_ok("env.python", "python3",
               f"{_sys.version.split()[0]} ({_sys.executable})")]

    state, detail = _podman_state(cfg.CONTAINER_NAME)
    if state == "running":
        out.append(_ok("env.podman", "podman", f"podman + {detail} running"))
    elif state == "missing":
        out.append(_fail("env.podman", "podman", detail,
                         "Install podman; container builds need it"))
        out.append(_warn("env.container", "container", "skipped (no podman)", ""))
    elif state == "no-container":
        out.append(_ok("env.podman", "podman", "podman on PATH"))
        out.append(_fail("env.container", "container", detail,
                         "Create/start it (see stuff/dreamcast container setup)"))
    elif state == "stopped":
        out.append(_ok("env.podman", "podman", "podman on PATH"))
        out.append(_warn("env.container", "container", f"{detail} stopped",
                         f"Runs anyway (auto-starts); or: podman start {cfg.CONTAINER_NAME}"))
    else:
        out.append(_warn("env.podman", "podman", detail, ""))
        out.append(_warn("env.container", "container", "skipped (inspect failed)", ""))
    return out


# ── M1.2: tool binaries ──

def _check_tool_path(id_: str, label: str, raw, hint: str) -> Check:
    """Accept a config value that may be a Path or a bare command name."""
    import os
    import shutil
    from pathlib import Path as _Path

    s = str(raw)
    if "/" in s or "\\" in s:
        p = _Path(s)
        if p.exists():
            if os.access(str(p), os.X_OK) or p.is_file():
                return _ok(id_, label, str(p))
            return _warn(id_, label, f"not executable: {p}", hint)
        return _warn(id_, label, f"missing: {p}", hint)
    found = shutil.which(s)
    if found:
        return _ok(id_, label, f"{s} -> {found}")
    return _warn(id_, label, f"missing: {s} (not on PATH)", hint)


def check_tools() -> list:
    from config import cfg

    out = [
        _check_tool_path("tool.ffmpeg", "FFMPEG_PATH", cfg.FFMPEG_PATH,
                         "Needed for ./mkdc cook --roq (video)"),
        _check_tool_path("tool.compressonator", "CMPCLI_PATH", cfg.CMPCLI_PATH,
                         "Needed for ./mkdc cook --dxt (PC textures)"),
        _check_tool_path("tool.pvrtex", "PVRTEX_PATH", cfg.PVRTEX_PATH,
                         "Needed for ./mkdc cook --pvr (DC textures)"),
        _check_tool_path("tool.wav2adpcm", "WAV2ADPCM_PATH", cfg.WAV2ADPCM_PATH,
                         "Needed for ./mkdc cook --adpcm (DC audio)"),
    ]
    # mkdcdisc: PATH first, then project dirs (mirrors _find_mkdcdisc).
    import shutil
    mkdcdisc = shutil.which("mkdcdisc")
    if mkdcdisc:
        out.append(_ok("tool.mkdcdisc", "mkdcdisc", f"-> {mkdcdisc}"))
    else:
        found = next((p for p in (cfg.BIN_DIR / "mkdcdisc",
                                  cfg.DC_TOOLS_DIR / "mkdcdisc")
                      if p.exists()), None)
        if found is not None:
            out.append(_ok("tool.mkdcdisc", "mkdcdisc", str(found)))
        else:
            out.append(_warn("tool.mkdcdisc", "mkdcdisc",
                             "not on PATH nor in stuff/tools/bin",
                             "Needed for ./mkdc cdi"))
    return out


# ── M1.3: emulators / debug probes ──

def check_emus() -> list:
    from config import cfg

    return [
        _check_tool_path("emu.flycast", "FLYCAST_BIN", cfg.FLYCAST_BIN,
                         "Needed for ./mkdc rundc --emulator flycast"),
        _check_tool_path("emu.nitrocast", "NITROCAST_BIN", cfg.NITROCAST_BIN,
                         "Needed for ./mkdc rundc (default emulator)"),
        _check_tool_path("emu.deecy", "DEE_BIN", cfg.DEE_BIN,
                         "Needed for ./mkdc rundc --emulator deecy"),
        _check_tool_path("emu.nulldc3", "NULLDC3_BIN", cfg.NULLDC3_BIN,
                         "Needed for ./mkdc rundc --emulator nulldc3"),
        _check_tool_path("emu.dc-tool", "DC_TOOL_SER", cfg.DC_TOOL_SER,
                         "Needed for ./mkdc rundc --emulator deecy --dcload"),
        _check_tool_path("emu.dcload-cdi", "DCLOAD_CDI", cfg.DCLOAD_CDI,
                         "Needed for ./mkdc rundc --emulator deecy --scif"),
    ]


# ── M1.6: mirror binaries (+ staleness vs build/) ──

def _check_mirror_bin(id_: str, label: str, mirror_path, build_path,
                      build_hint: str) -> Check:
    import os
    if not mirror_path.exists():
        return _warn(id_, label, f"missing: {mirror_path.name}", build_hint)
    try:
        mirror_mtime = mirror_path.stat().st_mtime
    except OSError as exc:
        return _warn(id_, label, f"unreadable: {mirror_path} ({exc})", "")
    detail = f"{mirror_path.name}"
    hint = ""
    if build_path.exists():
        try:
            if build_path.stat().st_mtime > mirror_mtime:
                hint = f"build/ is newer ({build_hint} re-syncs it)"
                return Check(id_, label, "WARN", detail + " (stale vs build/)", hint)
        except OSError:
            pass
    return _ok(id_, label, detail)


def check_bins() -> list:
    from config import cfg

    out = []
    for rend in ("gldc", "pvr"):
        for type_ in ("debug", "release"):
            name = f"makroncast_dc_{rend}_{type_}.bin"
            rel = ["--release"] if type_ == "release" else []
            out.append(_check_mirror_bin(
                f"bin.dc-{rend}-{type_}", f"DC {rend} {type_}",
                cfg.QUAKE2_DIR / name, cfg.BUILD_DIR / name,
                " ".join(["./mkdc", "dc", *rel, "--rend", rend])))
    for arch in (32, 64):
        base = cfg.pc_bin_base(arch)
        for type_ in ("debug", "release"):
            name = f"{base}_gl_{type_}"
            rel = ["--release"] if type_ == "release" else []
            out.append(_check_mirror_bin(
                f"bin.pc{arch}-{type_}", f"PC{arch} {type_}",
                cfg.QUAKE2_DIR / name, cfg.BUILD_DIR / name,
                " ".join(["./mkdc", "pc", *rel, "--arch", str(arch)])))
    return out


# ── M1.7: launcher ELF ──

def check_launcher() -> list:
    from model.paths import get_resolver

    launcher = get_resolver().launcher_elf()
    if launcher.exists():
        return [_ok("launcher.elf", "launcher.elf", str(launcher))]
    return [_fail("launcher.elf", "launcher.elf",
                  f"missing: {launcher}",
                  "./mkdc launcher (cdi hard-requires it)")]


# ── M1.8: mirror sanity (one walk over baseq2) ──

def check_mirror_sanity() -> list:
    import os
    from config import cfg

    baseq2 = cfg.QUAKE2_DIR / "baseq2"
    if not baseq2.is_dir():
        return [_warn("sanity.maps", "bsp/mcbsp shadow",
                      f"no baseq2 dir ({baseq2})", "./mkdc sync --core")]

    shadows = []
    dds_count = 0
    pvr_stems = set()
    dds_stems = set()
    save_dirs = []
    maps_dir = baseq2 / "maps"
    if maps_dir.is_dir():
        try:
            have = {f.name for f in maps_dir.iterdir() if f.is_file()}
        except OSError:
            have = set()
        shadows = sorted(
            f[:-len(".bsp")] for f in have
            if f.lower().endswith(".bsp") and f[:-len(".bsp")] + ".mcbsp" in have)

    for root, dirs, files in os.walk(str(baseq2)):
        rel_root = os.path.relpath(root, str(baseq2)).replace("\\", "/")
        for d in dirs:
            if d in ("save", "scrnshot"):
                save_dirs.append(f"{rel_root}/{d}" if rel_root != "." else d)
        for f in files:
            low = f.lower()
            if low.endswith(".dds"):
                dds_count += 1
                dds_stems.add(os.path.splitext(f)[0])
            elif low.endswith(".pvr"):
                pvr_stems.add(os.path.splitext(f)[0])

    out = []
    if shadows:
        out.append(_warn("sanity.maps", "bsp/mcbsp shadow",
                         f"{len(shadows)} raw .bsp shadowing a .mcbsp: "
                         f"{', '.join(shadows[:5])}"
                         f"{'…' if len(shadows) > 5 else ''}",
                         "Remove the stale .bsp from the mirror "
                         "(renderer/collision would disagree)"))
    else:
        out.append(_ok("sanity.maps", "bsp/mcbsp shadow", "no shadowed maps"))

    if save_dirs:
        out.append(_warn("sanity.savedirs", "save/scrnshot in mirror",
                         f"{len(save_dirs)} runtime dir(s): "
                         f"{', '.join(sorted(set(save_dirs))[:5])}",
                         "Runtime state; cdi filters it, delete to reclaim space"))
    else:
        out.append(_ok("sanity.savedirs", "save/scrnshot in mirror", "none"))

    if dds_count:
        out.append(_warn("sanity.dds", ".dds in mirror",
                         f"{dds_count} PC texture(s) present",
                         "Expected after sync --dxt; never ship on the DC disc"))
    else:
        out.append(_ok("sanity.dds", ".dds in mirror", "none"))

    mixed = sorted(pvr_stems & dds_stems)
    if mixed:
        out.append(_warn("sanity.mixed-tex", "pvr+dxt pairs",
                         f"{len(mixed)} basename(s) in both .pvr and .dds "
                         f"(e.g. {', '.join(mixed[:3])})",
                         "Expected in the shared mirror; dc/pc-exclude.txt "
                         "declare each view (no engine action needed)"))
    else:
        out.append(_ok("sanity.mixed-tex", "pvr+dxt pairs", "no mixed pairs"))
    return out


# ── M1.9: CDI freshness ──

def _newest_mtime(root) -> float | None:
    import os
    newest = None
    for _dir, _sub, files in os.walk(str(root)):
        for f in files:
            try:
                mt = os.path.getmtime(os.path.join(_dir, f))
            except OSError:
                continue
            if newest is None or mt > newest:
                newest = mt
    return newest


def check_cdi() -> list:
    from config import cfg
    from sync.cdi import min_cdi_path

    out = []
    cdi = cfg.CDI_DC
    if not cdi.exists():
        out.append(_warn("cdi.full", "full CDI",
                         f"missing: {cdi.name}", "./mkdc cdi"))
    else:
        newest = _newest_mtime(cfg.QUAKE2_DIR) if cfg.QUAKE2_DIR.is_dir() else None
        if newest is not None:
            try:
                stale = cdi.stat().st_mtime < newest
            except OSError:
                stale = False
            if stale:
                out.append(_warn("cdi.full", "full CDI",
                                 f"{cdi.name} older than mirror",
                                 "./mkdc cdi to repack"))
            else:
                out.append(_ok("cdi.full", "full CDI",
                               f"{cdi.name} up to date"))
        else:
            out.append(_ok("cdi.full", "full CDI", f"{cdi.name} present"))

    stage = cfg.QUAKE2_DIR.parent / "minimal"
    min_cdi = min_cdi_path()
    if not stage.is_dir():
        out.append(_ok("cdi.minimal", "minimal CDI",
                       "no minimal tree (only needed for --minimal flows)"))
    elif not min_cdi.exists():
        out.append(_warn("cdi.minimal", "minimal CDI",
                         f"missing: {min_cdi.name}", "./mkdc cdi --minimal"))
    else:
        newest = _newest_mtime(stage)
        try:
            stale = newest is not None and min_cdi.stat().st_mtime < newest
        except OSError:
            stale = False
        if stale:
            out.append(_warn("cdi.minimal", "minimal CDI",
                             f"{min_cdi.name} older than minimal tree",
                             "./mkdc cdi --minimal --force (or --update-bin "
                             "for binaries only)"))
        else:
            out.append(_ok("cdi.minimal", "minimal CDI",
                           f"{min_cdi.name} up to date"))
    return out


# ── B4: menu drift (mirror vs versioned sources) ──

def _read_lf(path) -> bytes | None:
    from pathlib import Path as _Path
    try:
        return _Path(path).read_bytes().replace(b"\r\n", b"\n").replace(b"\r", b"\n")
    except OSError:
        return None


def check_menus() -> list:
    from pathlib import Path as _Path
    from config import cfg

    pairs = [
        ("menus.mkdc", "baseq2/mkdc.menu", cfg.CFG_MKDC_PROD),
        ("menus.mkdc-dev", "baseq2/mkdc_dev.menu", cfg.CFG_MKDC_DEV),
        ("menus.mkq2", "baseq2/mkq2.cfg", cfg.CFG_MKQ2),
    ]
    out = []
    for id_, rel, src in pairs:
        if not _Path(src).is_file():
            continue  # missing source already reported by M1.5
        want = _read_lf(src)
        got = _read_lf(cfg.QUAKE2_DIR / rel)
        if got is None:
            out.append(_warn(id_, rel, f"not installed in mirror",
                             "./mkdc sync --cfg"))
        elif got != want:
            out.append(_warn(id_, rel, "mirror differs from versioned source",
                             f"Edit {src} + ./mkdc sync --cfg (mirror is not source)"))
        else:
            out.append(_ok(id_, rel, "matches versioned source"))
    return out


# ── B4.1: prod/dev menu divergence (intentional, but must stay visible) ──

def _menu_sections(path) -> dict:
    """name -> normalized body. Comment/blank lines ignored; v2 only."""
    sections, name, body = {}, None, []
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return {}
    for raw in text.splitlines():
        s = raw.strip()
        if not s or s.startswith("//") or s.startswith("#"):
            continue
        if s.startswith("[") and s.endswith("]") and len(s) >= 3:
            if name is not None:
                sections[name] = "\n".join(body)
            name, body = s[1:-1], []
        elif name is not None:
            body.append(s)
    if name is not None:
        sections[name] = "\n".join(body)
    return sections


def check_menu_divergence() -> list:
    from pathlib import Path as _Path
    from config import cfg

    prod = _menu_sections(_Path(cfg.CFG_MKDC_PROD))
    dev = _menu_sections(_Path(cfg.CFG_MKDC_DEV))
    if not prod or not dev:
        return []  # missing sources already reported elsewhere
    shared = sorted(set(prod) & set(dev))
    if not shared:
        return [_ok("menus.prod-dev-diff", "prod/dev sections",
                    "no shared section names")]
    differing = [n for n in shared if prod[n] != dev[n]]
    detail = (f"{len(shared)} shared, {len(differing)} differ "
              f"(intentional per PLAN): " +
              ", ".join(f"{n} (prod {prod[n].count(chr(10)) + 1 if prod[n] else 0}L/"
                        f"dev {dev[n].count(chr(10)) + 1 if dev[n] else 0}L)"
                        for n in differing))
    return [_ok("menus.prod-dev-diff", "prod/dev sections", detail)]


# ── B4: stage reproducibility (mirror products missing from sources) ──

def check_reproducibility() -> list:
    import os
    from config import cfg
    from sync.cdi import _MIRROR_CARRY

    mirror = cfg.QUAKE2_DIR
    staging = cfg.ASSETS_DIR
    if not mirror.is_dir():
        return [_warn("repro.missing-mirror", "mirror", "no mirror dir",
                      "./mkdc sync (full) to populate it")]
    if not staging.is_dir():
        return [_warn("repro.missing-staging", "staging", "no staging dir",
                      "./mkdc unpack to populate it")]

    out = []
    missing = {".adpcm": 0, ".md2": 0}
    missing_bins = []
    for root, _d, files in os.walk(str(mirror)):
        for f in files:
            low = f.lower()
            full = os.path.join(root, f)
            rel = os.path.relpath(full, str(mirror)).replace("\\", "/")
            if rel.startswith("baseq2/"):
                src = staging / rel[len("baseq2/"):]
                if low.endswith((".adpcm", ".md2")) and not src.exists():
                    missing[os.path.splitext(low)[1]] += 1
            elif low.endswith(".bin"):
                if not (cfg.BUILD_DIR / f).exists():
                    missing_bins.append(f)
    if missing[".adpcm"]:
        out.append(_warn("repro.adpcm", "adpcm reproducible",
                         f"{missing['.adpcm']} mirror .adpcm without staging product",
                         "./mkdc cook --adpcm to restore sources-first builds"))
    else:
        out.append(_ok("repro.adpcm", "adpcm reproducible",
                       "all mirror .adpcm have staging products"))
    if missing[".md2"]:
        out.append(_warn("repro.md2", "md2 reproducible",
                         f"{missing['.md2']} mirror-only .md2 (extra packs removed from unpack)",
                         "Mirror is the only copy — do not clean mirror md2s"))
    else:
        out.append(_ok("repro.md2", "md2 reproducible",
                       "all mirror .md2 have staging products"))
    if missing_bins:
        out.append(_warn("repro.bins", "bins reproducible",
                         f"{len(missing_bins)} mirror .bin without build/ copy: "
                         f"{', '.join(sorted(missing_bins)[:4])}",
                         "Rebuild (./mkdc dc) to restore sources-first packaging"))
    else:
        out.append(_ok("repro.bins", "bins reproducible",
                       "all mirror .bin have build/ copies"))

    for rel in _MIRROR_CARRY:
        if (mirror / rel).is_file():
            out.append(_ok(f"repro.carry:{rel}", rel, "present in mirror"))
        else:
            out.append(_warn(f"repro.carry:{rel}", rel,
                             "missing in mirror (old discs shipped it)",
                             "Restore it or accept the content change"))
    return out


ALL_CHECKS = (
    ("M1.4 directories", check_dirs),
    ("M1.5 manifests", check_manifests),
    ("M1.1 environment", check_env),
    ("M1.2 tool binaries", check_tools),
    ("M1.3 emulators", check_emus),
    ("M1.6 mirror binaries", check_bins),
    ("M1.7 launcher", check_launcher),
    ("M1.8 mirror sanity", check_mirror_sanity),
    ("M1.9 CDI freshness", check_cdi),
    ("B4 menu drift", check_menus),
    ("B4 menu prod/dev diff", check_menu_divergence),
    ("B4 reproducibility", check_reproducibility),
)


def run_all() -> list:
    checks = []
    for _, fn in ALL_CHECKS:
        checks.extend(fn())
    return checks


def cmd_doctor(args: list):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc doctor [--json]")
        print("  Read-only sanity checks (env, tools, emulators, dirs, manifests).")
        print("  Exits 0 unless a FAIL is found. Never modifies anything.")
        print()
        print("Examples:")
        print("  ./mkdc doctor")
        print("  ./mkdc doctor --json")
        return

    as_json = "--json" in args
    unknown = [a for a in args if a != "--json"]
    if unknown:
        print(f"Error: unknown flag '{unknown[0]}'")
        sys.exit(1)

    checks = run_all()

    if as_json:
        print(json.dumps([c.__dict__ for c in checks], indent=2))
    else:
        for c in checks:
            mark = {"OK": " OK ", "WARN": "WARN", "FAIL": "FAIL"}[c.level]
            line = f"[{mark}] {c.id} - {c.detail}"
            if c.hint and c.level != "OK":
                line += f"  -> {c.hint}"
            print(line)
        n_ok = sum(1 for c in checks if c.level == "OK")
        n_warn = sum(1 for c in checks if c.level == "WARN")
        n_fail = sum(1 for c in checks if c.level == "FAIL")
        print(f"doctor: {n_ok} ok, {n_warn} warn, {n_fail} fail")

    if any(c.level == "FAIL" for c in checks):
        sys.exit(1)


if __name__ == "__main__":
    cmd_doctor(sys.argv[1:])
