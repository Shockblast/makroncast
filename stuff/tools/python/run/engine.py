import os
import shutil
import subprocess
import sys
from pathlib import Path

from config import cfg, enter_container
from lib.batch_flags import CommandDef
from lib import naming
from lib.mkconfig import default_snd

# Shared tmux session for joint debug: one gdb/process, both parties
# see it (owner drives, guest reads + send-keys on demand).
TMUX_SESSION = "mkdc-q2"


def _exec_shared(dir_, cmd):
    """Run cmd in the shared tmux session, then attach to it.

    Portable attach-or-create (old tmux lacks `new-session -A`):
    create detached on first use, attach on later ones. Replaces
    the current process; never returns.

    NOTE: under tmux the game's argv[0] is the absolute path instead
    of the bare name; the engine ignores argv[0] (only +set args matter).
    """
    if shutil.which("tmux") is None:
        print("Error: tmux not found. Install it with:")
        print("  sudo apt install tmux")
        sys.exit(1)

    has = subprocess.run(["tmux", "has-session", "-t", TMUX_SESSION],
                         stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL).returncode == 0

    if not has:
        print(f"      shared tmux: {TMUX_SESSION} (re-attach: tmux attach -t {TMUX_SESSION})")
        subprocess.run(["tmux", "new-session", "-d", "-s", TMUX_SESSION,
                        "-c", str(dir_)] + cmd, check=True)
    else:
        print(f"      attaching to shared tmux: {TMUX_SESSION}")
        print(f"      (reset it with: tmux kill-session -t {TMUX_SESSION})")

    os.execvp("tmux", ["tmux", "attach-session", "-t", TMUX_SESSION])


def _run_cmd(name: str, desc: str) -> CommandDef:
    """Shared parse spec for runpc/rundc (one parser, not a hand loop)."""
    cmd = CommandDef(name, desc)
    cmd.flag("--debug", type="bool", desc="Debug binary (default)")
    cmd.flag("--release", type="bool", desc="Release binary")
    cmd.flag("--rend", type="value", desc="Renderer: pvr (default) or gldc")
    cmd.flag("--arch", type="value", desc="PC arch 32|64 (runpc only)")
    cmd.flag("--gdb", type="bool", desc="Debug (GDB / stub)")
    cmd.flag("--tmux", type="bool", desc="Run inside shared tmux session mkdc-q2")
    cmd.flag("--headless", type="bool", desc="Run without video (nitrocast)")
    cmd.flag("--scif", type="bool", desc="[Deecy T1] dcload CDI + --scif")
    cmd.flag("--dcload", type="bool", desc="dcload chroot / dc-tool-ser")
    cmd.flag("--cdi", type="bool", desc="Force CDI mode (nitrocast)")
    cmd.flag("--minimal", type="bool", desc="Minimal quick-test tree/disc")
    cmd.flag("--emulator", type="value", desc="flycast|nitrocast|nulldc3|deecy")
    cmd.flag("--snd", type="value", desc="Sound backend: config.mk SND_BACKEND (default aica), aldc or off (DC only)")
    return cmd


_RUNPC_CMD = _run_cmd("runpc", "Run the PC build")
_RUNDC_CMD = _run_cmd("rundc", "Run the Dreamcast build")


class RunFlags:
    def __init__(self, args: list[str]):
        # Everything after a bare `--` is passed to the game untouched.
        if "--" in args:
            cut = args.index("--")
            main, self.extra = args[:cut], args[cut + 1:]
        else:
            main, self.extra = args, []

        spec = _RUNDC_CMD  # same spec object shape for both; name only used in help
        parsed = spec.parse(main)
        if not parsed.ok:
            for e in parsed.errors:
                print(f"Error: {e}")
            sys.exit(1)
        if parsed.rest:
            print(f"Error: unknown argument '{parsed.rest[0]}'")
            sys.exit(1)
        f = parsed.flags

        self.type = "release" if f["--release"] else "debug"
        self.rend = f["--rend"]
        if self.rend is not None and self.rend not in ("gl", "gldc", "pvr"):
            print("Error: --rend must be gl (PC only), gldc or pvr (default)")
            sys.exit(1)
        self.snd = f.get("--snd") or default_snd(cfg.PROJECT_ROOT)
        if self.snd not in ("off", "aldc", "aica"):
            print("Error: --snd must be off, aldc or aica")
            sys.exit(1)
        self.arch = 64
        if f["--arch"] is not None:
            try:
                self.arch = int(f["--arch"])
            except ValueError:
                print(f"Error: --arch must be 32 or 64, got '{f['--arch']}'")
                sys.exit(1)
            if self.arch not in (32, 64):
                print("Error: --arch must be 32 or 64")
                sys.exit(1)
        self.gdb = f["--gdb"]
        self.tmux = f["--tmux"]
        self.headless = f["--headless"]
        self.scif = f["--scif"]
        self.dcload = f["--dcload"]
        self.cdi = f["--cdi"]
        self.minimal = f["--minimal"]
        self.emulator = f["--emulator"] or "flycast"
        if self.emulator not in ("flycast", "nitrocast", "nulldc3", "deecy"):
            print("Error: --emulator must be flycast, nitrocast, nulldc3, or deecy")
            sys.exit(1)


def _binary_suffix(type_: str) -> str:
    return f"_{type_}"

def _pc_bin_name(arch: int, rend: str, type_: str) -> str:
    base = cfg.pc_bin_base(arch)
    return f"{base}_{rend}{_binary_suffix(type_)}"

def _dc_bin_name(rend: str, type_: str, snd: str = "aica") -> str:
    return naming.dc_bin(rend, snd, type_)


def _dc_elf_name(rend: str, type_: str, snd: str = "aica") -> str:
    return naming.dc_elf(rend, snd, type_)


def _ensure_minimal_tree(flags, game_rend: str):
    """Ensure the persistent minimal tree exists with fresh whitelisted
    binaries, and validate the requested binary is whitelisted.

    Returns the stage dir to use in place of the full mirror. The minimal
    tree ships the default pvr+aica debug binary (see minimum.txt); any
    other rend/snd/mode must run from the full mirror instead.
    """
    from sync.cdi import _update_minimal_tree
    stage = _update_minimal_tree(False)
    bin_name = _dc_bin_name(game_rend, flags.type, flags.snd)
    if not (stage / bin_name).exists():
        print(f"Error: {bin_name} is not in the minimal tree.")
        print("  The minimal tree only ships the whitelisted debug binaries (minimum.txt).")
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


def _ensure_min_cdi(stage: Path, flags, game_rend: str) -> Path:
    """Return the quick-test CDI, (re)packaging it when missing or stale
    relative to the minimal tree. Always a direct-boot disc for game_rend.
    """
    from sync.cdi import cmd_cdi, direct_cdi_path
    cdi = direct_cdi_path(True, game_rend, flags.type, flags.snd)
    if (not cdi.exists()) or _tree_newer_than(cdi, stage):
        print(f"[MINIMAL] (Re)packaging quick-test disc {cdi.name}...")
        cmd_cdi({"minimal": True, "update_bin": True,
                 "rend": game_rend,
                 "snd": flags.snd,
                 "release": flags.type == "release"})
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
        print("  --tmux               Shared tmux session mkdc-q2 (joint debug)")
        print("  -- <args>            Extra args for the game")
        print()
        print("Examples:")
        print("  ./mkdc runpc")
        print("  ./mkdc runpc --release -- +map base1")
        print("  ./mkdc runpc --arch 32 --gdb --tmux   (joint debug session)")
        return

    flags = RunFlags(args)

    if flags.minimal:
        print("Error: --minimal is only supported by rundc (Dreamcast disc layout).")
        sys.exit(1)

    if flags.snd == "off":
        print("Error: --snd off is Dreamcast only. En PC el sonido siempre es OpenAL desktop.")
        sys.exit(1)

    # El renderer PVR/gldc es exclusivo de Dreamcast.
    if flags.rend not in (None, "gl"):
        print(f"Error: --rend {flags.rend} es solo Dreamcast. En PC solo gl.")
        sys.exit(1)

    rend = flags.rend or "gl"

    dir_ = cfg.QUAKE2_DIR
    bin_name = _pc_bin_name(flags.arch, "gl", flags.type)
    bin_path = dir_ / bin_name

    if not bin_path.exists():
        print(f"Error: {bin_path} not found. Build it first with ./mkdc pc")
        sys.exit(1)

    game_args = [
        str(bin_path.name),
        "+set", "basedir", str(dir_),
        "+set", "vid_ref", rend,
    ] + flags.extra

    os.chdir(str(dir_))

    if flags.gdb:
        print(f"===> Debugging PC {flags.arch}-bit {rend} binary ({flags.type})...")
        print(f"      cwd: {dir_}")
        cmd = ["gdb", "--args"] + game_args

        if flags.tmux:
            _exec_shared(dir_, cmd)

        os.execvp(cmd[0], cmd)
    else:
        print(f"===> Running PC {flags.arch}-bit {rend} binary ({flags.type})...")
        print(f"      cwd: {dir_}")

        if flags.tmux:
            _exec_shared(dir_, [str(bin_path)] + game_args[1:])

        # NOTE: direct path keeps execv(path, game_args) semantics
        # (argv[0] = bare name).
        os.execv(str(bin_path), game_args)


def cmd_rundc(args: list[str]):
    if not args or args[0] in ("--help", "-h"):
        print("Usage: ./mkdc rundc [flags]")
        print("  --debug              Launch debug binary (default)")
        print("  --release            Launch release binary")
        print("  --rend pvr|gldc      Game renderer (default: pvr, direct-boot disc in CDI mode)")
        print("  --snd aica|aldc|off  Sound backend: native AICA (default), ALDC wrapper, or silent")
        print("  --emulator flycast   Flycast with CDI (default)")
        print("  --emulator nitrocast Nitrocast with --execute or CDI")
        print("  --emulator nulldc3   Nulldc3 CDI (datos) o directo .bin/.elf nodisk (solo arranque)")
        print("  --emulator deecy     Deecy (CDI, or dcload with --scif/--dcload)")
        print("  --minimal            Use the minimal quick-test tree/disc instead of the full mirror")
        print("  --scif              [Deecy T1] Start Deecy with dcload CDI + --scif")
        print("  --cdi               Force CDI mode (nitrocast/nulldc3 load disc image instead of direct)")
        print("  --dcload            [Nitrocast] Enable dcload chroot (--chroot mirror + --unsafe)")
        print("                      [Deecy T2] dc-tool-ser: loads .bin from mirror + chroot /pc/")
        print("  --gdb               [Nitrocast] GDB server on port 3263")
        print("                      [Deecy] -g for dc-tool-ser (T2), --stop for deecy (T1)")
        print("                      [Nulldc3] DevTools web (simbolos solo en directo .elf nodisk)")
        print("  --headless           Run without video (nitrocast/nulldc3)")
        print()
        print("  NOTE: debug builds/debugging in emulators are not fully supported;")
        print("        prefer hardware, dcload/Deecy or the PC build for debugging.")
        print()
        print("Examples:")
        print("  ./mkdc rundc --minimal")
        print("  ./mkdc rundc --minimal --rend gldc --snd aldc")
        print("  ./mkdc rundc --release --emulator flycast")
        print("  ./mkdc rundc --minimal --headless -- +map base1")
        return

    flags = RunFlags(args)

    # gl is PC-only; the DC GL renderer is gldc, no alias.
    raw_rend = flags.rend
    if raw_rend == "gl":
        print("Error: --rend gl is PC-only. On Dreamcast use gldc.")
        sys.exit(2)

    # Boot selection: raw .bin loads (--execute, nulldc3 direct, dcload)
    # take the game renderer; a booted CDI is always a direct-boot disc
    # for that renderer (game ELF as 1ST_READ.BIN).
    game_rend = raw_rend or "pvr"

    # Base dir for binaries/assets: full mirror, or minimal quick-test tree.
    run_dir = cfg.QUAKE2_DIR
    if flags.minimal:
        run_dir = _ensure_minimal_tree(flags, game_rend)

    def _cdi_path():
        if not flags.minimal:
            from sync.cdi import direct_cdi_path
            cdi = direct_cdi_path(False, game_rend, flags.type, flags.snd)
            if not cdi.exists():
                rel = "--release " if flags.type == "release" else ""
                snd = f" --snd {flags.snd}" if flags.snd != "aica" else ""
                print(f"Error: {cdi} not found. Build it first:")
                print(f"  ./mkdc cdi --rend {game_rend}{snd} {rel}".rstrip())
                sys.exit(1)
            return cdi
        return _ensure_min_cdi(run_dir, flags, game_rend)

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
            bin_name = _dc_bin_name(game_rend, flags.type, flags.snd)
            bin_path = mirror / bin_name
            if not bin_path.exists():
                print(f"Error: {bin_path} not found. Sync binaries first.")
                sys.exit(1)

            elf_path = cfg.BUILD_DIR / _dc_elf_name(game_rend, "debug", flags.snd)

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

    elif flags.emulator == "nulldc3":
        nulldc3 = cfg.NULLDC3_BIN
        if not nulldc3.exists():
            print(f"Error: {nulldc3} not found.")
            sys.exit(1)
        if flags.dcload or flags.scif:
            print("Error: Nulldc3 dcload/PTY mode not wired yet (direct .bin uses reios, no dcload needed).")
            sys.exit(1)

        # --config admite varias claves separadas por "," como palabra propia:
        # --config a=yes , b=yes  (ver nulldc3 --help y docs/nulldc3/automated-runs.md).
        # Ojo: el arranque directo (.bin/.elf) es nodisk (cl.cpp: Item::Program
        # fuerza image=nodisk) y ContentPath NO es un montaje (son dirs de
        # escaneo de la GUI, libswirl.cpp). Datos => solo via CDI con la BIOS
        # real. El combo CDI+reios:ElfFile NO sirve: reios no localiza el
        # bootfile en el CDI ("Failed to locate bootfile", verificado hasta
        # con Utopia) y su HLE GDROM no satisface el cdrom_reinit de KOS
        # (ret 3 tambien con .iso plana). Limitacion del emulador, no nuestra.
        cfg_keys = []
        if flags.headless:
            cfg_keys.append("config:Headless=yes")
        if flags.gdb:
            # Sin stub GDB: debugger web DevTools. Los simbolos los aporta
            # el .elf (el .bin scramblado no lleva tabla); StartPaused ~= -n.
            cfg_keys += ["Debugger:Enabled=yes", "Debugger:StartPaused=yes"]
            if flags.headless:
                print("Warning: el servidor DevTools no arranca en modo headless;"
                      " quita --headless para usar el debugger.")

        def _need_elf() -> Path:
            # El ELF de build/ (con debug_info) es codigo + simbolos para reios.
            elf_path = cfg.BUILD_DIR / _dc_elf_name(game_rend, flags.type, flags.snd)
            if not elf_path.exists():
                rel = " --release" if flags.type == "release" else ""
                print(f"Error: {elf_path} not found. Build it first:")
                print(f"  ./mkdc dc --rend {game_rend} --snd {flags.snd}{rel}")
                sys.exit(1)
            return elf_path

        if flags.cdi:
            cdi = _cdi_path()
            if not cdi.exists():
                print(f"Error: {cdi} not found. Build it first.")
                sys.exit(1)
            boot = cdi
            if flags.gdb:
                # DevTools sin simbolos: la BIOS real bootea el 1ST_READ.BIN
                # scramblado. No forzar reios ni ElfFile: ese combo deja /cd
                # sin datos (ver comentario de arriba). Debug a nivel asm.
                print(f"===> Nulldc3 with CDI {cdi.name} (DevTools web, SIN simbolos: assembly)")
            else:
                print(f"===> Nulldc3 with CDI {cdi.name}")
        elif flags.gdb:
            elf_path = _need_elf()
            print(f"===> Nulldc3 direct {elf_path.name} (reios, simbolos ELF + DevTools web, SIN disco: /cd vacio)")
            print("      La URL del debugger la imprime el emulador al arrancar.")
            boot = elf_path
        else:
            mirror = run_dir
            bin_name = _dc_bin_name(game_rend, flags.type, flags.snd)
            bin_path = mirror / bin_name
            if not bin_path.exists():
                print(f"Error: {bin_path} not found. Sync binaries first with ./mkdc dc --rend {game_rend} --snd {flags.snd}")
                sys.exit(1)
            print(f"===> Nulldc3 direct {bin_path.name} (reios nodisk, SIN datos: solo arranque/init)")
            print("      Para el juego completo usa --cdi (el arranque directo no monta /cd).")
            boot = bin_path

        cfg_args: list[str] = []
        if cfg_keys:
            cfg_args = ["--config"]
            for i, k in enumerate(cfg_keys):
                if i:
                    cfg_args.append(",")
                cfg_args.append(k)

        null_args = [str(nulldc3)] + cfg_args + [str(boot)]

        print(f"  CMD: {' '.join(str(a) for a in null_args)}")
        os.execv(str(nulldc3), null_args)

    else:
        nitrocast = cfg.NITROCAST_BIN

        if flags.cdi:
            # CDI mode (direct-boot disc image)
            cdi = _cdi_path()
            if not cdi.exists():
                print(f"Error: {cdi} not found. Build it first.")
                sys.exit(1)
            print(f"===> Nitrocast with CDI {cdi.name}")
            nitro_args = [str(nitrocast), "-r", "32", str(cdi)]
        else:
            # --execute mode (direct binary, optional dcload)
            mirror = run_dir
            bin_name = _dc_bin_name(game_rend, flags.type, flags.snd)
            bin_path = mirror / bin_name
            if not bin_path.exists():
                print(f"Error: {bin_path} not found. Sync binaries first with ./mkdc dc --rend {game_rend} --snd {flags.snd}")
                sys.exit(1)

            nitro_args = [str(nitrocast), "-r", "32", "-b", "--execute", str(bin_path)]

            if flags.gdb:
                print(f"===> Nitrocast GDB server on port {cfg.GDB_PORT}...")
                elf_path = cfg.BUILD_DIR / _dc_elf_name(game_rend, "debug", flags.snd)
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
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc shell [<cmd>]")
        print("  Open an interactive shell (or run one command) in the build container.")
        print()
        print("Examples:")
        print("  ./mkdc shell")
        print("  ./mkdc shell make PLATFORM=dreamcast pvr")
        return
    if args:
        enter_container(" ".join(args))
    else:
        enter_container("bash", interactive=True)
