import os
import sys
from pathlib import Path

from config import cfg, enter_container


class RunFlags:
    def __init__(self, args: list[str]):
        self.type = "debug"
        self.rend = None
        self.arch = 64
        self.gdb = False
        self.headless = False
        self.scif = False
        self.dcload = False
        self.cdi = False
        self.minimal = False
        self.emulator = "nitrocast"
        self.extra = []

        i = 0
        while i < len(args):
            a = args[i]
            if a in ("--debug",):
                self.type = "debug"
            elif a in ("--release",):
                self.type = "release"
            elif a in ("--rend",) and i + 1 < len(args):
                i += 1
                self.rend = args[i]
                if self.rend not in ("gl", "gldc", "pvr"):
                    print("Error: --rend must be gl, gldc or pvr")
                    sys.exit(1)
            elif a in ("--arch",) and i + 1 < len(args):
                i += 1
                self.arch = int(args[i])
                if self.arch not in (32, 64):
                    print("Error: --arch must be 32 or 64")
                    sys.exit(1)
            elif a in ("--gdb",):
                self.gdb = True
            elif a in ("--headless",):
                self.headless = True
            elif a in ("--scif",):
                self.scif = True
            elif a in ("--dcload",):
                self.dcload = True
            elif a in ("--cdi",):
                self.cdi = True
            elif a in ("--minimal",):
                self.minimal = True
            elif a in ("--emulator",) and i + 1 < len(args):
                i += 1
                self.emulator = args[i]
                if self.emulator not in ("nitrocast", "flycast", "deecy"):
                    print("Error: --emulator must be nitrocast, flycast, or deecy")
                    sys.exit(1)
            elif a == "--":
                self.extra = args[i + 1:]
                break
            else:
                print(f"Error: unknown flag '{a}'")
                sys.exit(1)
            i += 1

        if self.rend is None:
            self.rend = "gl"


def _binary_suffix(type_: str) -> str:
    return f"_{type_}"

def _pc_bin_name(arch: int, rend: str, type_: str) -> str:
    base = cfg.pc_bin_base(arch)
    return f"{base}_{rend}{_binary_suffix(type_)}"

def _dc_bin_name(rend: str, type_: str) -> str:
    return f"makroncast_dc_{rend}{_binary_suffix(type_)}.bin"


def _ensure_minimal_tree(flags) -> Path:
    """Ensure the persistent minimal tree exists with fresh whitelisted
    binaries, and validate the requested binary is whitelisted.

    Returns the stage dir to use in place of the full mirror.
    """
    from sync.cdi import _update_minimal_tree
    stage = _update_minimal_tree(False)
    bin_name = _dc_bin_name(flags.rend, flags.type)
    if not (stage / bin_name).exists():
        print(f"Error: {bin_name} is not in the minimal tree.")
        print("  The minimal tree only ships the binaries whitelisted in minimum.txt (debug only).")
        print("  Run without --minimal, or whitelist the binary first.")
        sys.exit(1)
    return stage


def _tree_newer_than(path: Path, stage: Path) -> bool:
    """True if any file in the minimal tree is newer than the given path."""
    try:
        ref = path.stat().st_mtime
    except OSError:
        return True
    for root, _dirs, files in os.walk(str(stage)):
        for f in files:
            try:
                if os.path.getmtime(os.path.join(root, f)) > ref:
                    return True
            except OSError:
                continue
    return False


def _ensure_min_cdi(stage: Path) -> Path:
    """Return the quick-test CDI, (re)packaging it when missing or stale
    relative to the minimal tree."""
    from sync.cdi import cmd_cdi, min_cdi_path
    cdi = min_cdi_path()
    if (not cdi.exists()) or _tree_newer_than(cdi, stage):
        print(f"[MINIMAL] (Re)packaging quick-test disc {cdi.name}...")
        cmd_cdi({"minimal": True, "update_bin": True})
    else:
        print(f"[MINIMAL] Reusing quick-test disc {cdi.name} (up to date).")
    return cdi


def cmd_runpc(args: list[str]):
    if not args or args[0] in ("--help", "-h"):
        print("Usage: ./mkdc runpc [flags]")
        print("  --debug              Run debug binary (default)")
        print("  --release            Run release binary")
        print("  --rend gl           Renderer (default: gl)")
        print("  --arch 32|64         Architecture (default: 64)")
        print("  --gdb                Run under GDB")
        print("  -- <args>            Extra args for the game")
        return

    flags = RunFlags(args)

    if flags.minimal:
        print("Error: --minimal is only supported by rundc (Dreamcast disc layout).")
        sys.exit(1)

    # El renderer PVR/gldc es exclusivo de Dreamcast.
    if flags.rend not in (None, "gl"):
        print(f"Error: --rend {flags.rend} es solo Dreamcast. En PC solo gl.")
        sys.exit(1)

    dir_ = cfg.QUAKE2_DIR
    bin_name = _pc_bin_name(flags.arch, "gl", flags.type)
    bin_path = dir_ / bin_name

    if not bin_path.exists():
        print(f"Error: {bin_path} not found. Build it first with ./mkdc pc")
        sys.exit(1)

    game_args = [
        str(bin_path.name),
        "+set", "basedir", str(dir_),
        "+set", "vid_ref", flags.rend,
    ] + flags.extra

    os.chdir(str(dir_))

    if flags.gdb:
        print(f"===> Debugging PC {flags.arch}-bit {flags.rend} binary ({flags.type})...")
        print(f"      cwd: {dir_}")
        gdb_args = ["gdb", "--args"] + game_args
        os.execvp("gdb", gdb_args)
    else:
        print(f"===> Running PC {flags.arch}-bit {flags.rend} binary ({flags.type})...")
        print(f"      cwd: {dir_}")
        os.execv(str(bin_path), game_args)


def cmd_rundc(args: list[str]):
    if not args or args[0] in ("--help", "-h"):
        print("Usage: ./mkdc rundc [flags]")
        print("  --debug              Launch debug binary (default)")
        print("  --release            Launch release binary")
        print("  --rend gldc|pvr     Game renderer (default: gldc; gl = alias)")
        print("  --emulator flycast   Flycast with CDI")
        print("  --emulator nitrocast Nitrocast with --execute (default)")
        print("  --emulator deecy     Deecy (CDI, or dcload with --scif/--dcload)")
        print("  --minimal            Use the minimal quick-test tree/disc instead of the full mirror")
        print("  --scif              [Deecy T1] Start Deecy with dcload CDI + --scif")
        print("  --cdi               Force CDI mode (nitrocast loads disc image instead of --execute)")
        print("  --dcload            [Nitrocast] Enable dcload chroot (--chroot mirror + --unsafe)")
        print("                      [Deecy T2] dc-tool-ser: loads .bin from mirror + chroot /pc/")
        print("  --gdb               [Nitrocast] GDB server on port 3263")
        print("                      [Deecy] -g for dc-tool-ser (T2), --stop for deecy (T1)")
        print("  --headless           Run without video (nitrocast)")
        return

    flags = RunFlags(args)

    # Alias transitorio: --rend gl == gldc (el GL de DC es GLdc).
    if flags.rend is None:
        flags.rend = "gldc"
    elif flags.rend == "gl":
        flags.rend = "gldc"

    # Base dir for binaries/assets: full mirror, or minimal quick-test tree.
    run_dir = cfg.QUAKE2_DIR
    if flags.minimal:
        run_dir = _ensure_minimal_tree(flags)

    def _cdi_path():
        if not flags.minimal:
            return cfg.CDI_DC
        return _ensure_min_cdi(run_dir)

    if flags.emulator == "flycast":
        cdi = _cdi_path()
        if not cdi.exists():
            print(f"Error: {cdi} not found. Build it first.")
            sys.exit(1)
        flycast = cfg.FLYCAST_BIN
        print(f"===> Launching Flycast with {cdi.name}...")
        os.execv(str(flycast), [str(flycast), str(cdi)])

    elif flags.emulator == "deecy":
        if flags.dcload:
            # Terminal 2: dc-tool-ser (loads .bin from mirror + chroot)
            dc_tool = cfg.DC_TOOL_SER
            if not dc_tool.exists():
                print(f"Error: {dc_tool} not found.")
                sys.exit(1)

            mirror = run_dir
            bin_name = _dc_bin_name(flags.rend, flags.type)
            bin_path = mirror / bin_name
            if not bin_path.exists():
                print(f"Error: {bin_path} not found. Sync binaries first.")
                sys.exit(1)

            elf_path = cfg.BUILD_DIR / f"makroncast_dc_{flags.rend}_debug.elf"

            scif_path = "/tmp/deecy/scif"
            dc_args = [str(dc_tool), "-t", scif_path, "-x", str(bin_path), "-c", str(mirror)]
            if flags.gdb:
                dc_args += ["-g"]
                print(f"===> dc-tool-ser (GDB server)")
                if elf_path.exists():
                    print(f"      gdb-multiarch {elf_path}")
                    print(f"      (gdb) target remote localhost:<port>  # see port above in dc-tool output")
            else:
                print(f"===> dc-tool-ser – loading {bin_path.name} with /pc/ -> {mirror}")
            # Chroot (-c) requires root; use sudo
            os.execvp("sudo", ["sudo"] + dc_args)

        elif flags.scif:
            # Terminal 1: Deecy with dcload CDI + --scif (and optionally --stop)
            dcload_cdi = cfg.DCLOAD_CDI
            if not dcload_cdi.exists():
                print(f"Error: {dcload_cdi} not found.")
                sys.exit(1)
            if flags.gdb:
                print(f"===> Deecy (paused, waiting for dcload)")
                deecy_args = [str(cfg.DEE_BIN), "-g", str(dcload_cdi), "--scif", "--stop"]
            else:
                print(f"===> Deecy (dcload-serial)")
                deecy_args = [str(cfg.DEE_BIN), "-g", str(dcload_cdi), "--scif"]
            os.execv(str(cfg.DEE_BIN), deecy_args)

        else:
            if flags.gdb:
                print("Error: Deecy has no GDB stub. Use --scif + --dcload for debugging.")
                sys.exit(1)
            # CDI mode (normal)
            cdi = _cdi_path()
            if not cdi.exists():
                print(f"Error: {cdi} not found. Build it first.")
                sys.exit(1)
            print(f"===> Deecy with CDI {cdi.name}")
            os.execv(str(cfg.DEE_BIN), [str(cfg.DEE_BIN), "-g", str(cdi)])

    else:
        nitrocast = cfg.NITROCAST_BIN

        if flags.cdi:
            # CDI mode (full disc image, launcher + PAK files)
            cdi = _cdi_path()
            if not cdi.exists():
                print(f"Error: {cdi} not found. Build it first.")
                sys.exit(1)
            print(f"===> Nitrocast with CDI {cdi.name}")
            nitro_args = [str(nitrocast), "-r", "32", str(cdi)]
        else:
            # --execute mode (direct binary, optional dcload)
            mirror = run_dir
            bin_name = _dc_bin_name(flags.rend, flags.type)
            bin_path = mirror / bin_name
            if not bin_path.exists():
                print(f"Error: {bin_path} not found. Sync binaries first with ./mkdc dc --rend {flags.rend}")
                sys.exit(1)

            nitro_args = [str(nitrocast), "-r", "32", "-b", "--execute", str(bin_path)]

            if flags.gdb:
                print(f"===> Nitrocast GDB server on port {cfg.GDB_PORT}...")
                elf_path = cfg.BUILD_DIR / f"makroncast_dc_{flags.rend}_debug.elf"
                if elf_path.exists():
                    print(f"      GDB: gdb-multiarch {elf_path}")
                print(f"      (gdb) target remote localhost:{cfg.GDB_PORT}")
                nitro_args += ["-g", cfg.GDB_PORT, "-n"]

            if flags.dcload:
                print(f"      dcload chroot: /pc/ -> {mirror}")
                nitro_args += ["--chroot", str(mirror), "--unsafe"]

        if flags.headless:
            nitro_args += ["-H"]

        print(f"  CMD: {' '.join(str(a) for a in nitro_args)}")
        os.execv(str(nitrocast), nitro_args)


def cmd_shell(args: list[str]):
    if args:
        enter_container(" ".join(args))
    else:
        enter_container("bash", interactive=True)
