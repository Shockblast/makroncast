import os
import subprocess
import sys
from pathlib import Path

from config import cfg, enter_container


class RunFlags:
    def __init__(self, args: list[str]):
        self.type = "debug"
        self.rend = None
        self.arch = 64
        self.gdb = False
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
                if self.rend not in ("gl", "soft"):
                    print("Error: --rend must be gl or soft")
                    sys.exit(1)
            elif a in ("--arch",) and i + 1 < len(args):
                i += 1
                self.arch = int(args[i])
                if self.arch not in (32, 64):
                    print("Error: --arch must be 32 or 64")
                    sys.exit(1)
            elif a in ("--gdb",):
                self.gdb = True
            elif a in ("--emulator",) and i + 1 < len(args):
                i += 1
                self.emulator = args[i]
                if self.emulator not in ("nitrocast", "flycast"):
                    print("Error: --emulator must be nitrocast or flycast")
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


def cmd_runpc(args: list[str]):
    if not args or args[0] in ("--help", "-h"):
        print("Usage: ./mkdc runpc [flags]")
        print("  --debug              Run debug binary (default)")
        print("  --release            Run release binary")
        print("  --rend gl|soft       Renderer (default: gl)")
        print("  --arch 32|64         Architecture (default: 64)")
        print("  --gdb                Run under GDB")
        print("  -- <args>            Extra args for the game")
        return

    flags = RunFlags(args)

    dir_ = cfg.mirror_for(flags.type)
    base = cfg.pc_bin_base(flags.arch)
    bin_path = dir_ / f"{base}_{flags.rend}"

    if not bin_path.exists():
        print(f"Error: {bin_path} not found. Build it first with ./mkdc pc {flags.type}")
        sys.exit(1)

    game_args = [
        str(bin_path),
        "+set", "basedir", str(dir_),
        "+set", "vid_ref", flags.rend,
    ] + flags.extra

    if flags.gdb:
        print(f"===> Debugging PC {flags.arch}-bit {flags.rend} binary ({flags.type})...")
        gdb_args = ["gdb", "--args"] + game_args
        os.execvp("gdb", gdb_args)
    else:
        print(f"===> Running PC {flags.arch}-bit {flags.rend} binary ({flags.type})...")
        os.execv(str(bin_path), game_args)


def cmd_rundc(args: list[str]):
    if not args or args[0] in ("--help", "-h"):
        print("Usage: ./mkdc rundc [flags]")
        print("  --debug              Launch debug CDI (default)")
        print("  --release            Launch release CDI")
        print("  --rend gl|soft       Renderer (nitrocast only, default: soft)")
        print("  --emulator flycast   Use Flycast (ignores --rend)")
        print("  --gdb                Launch with GDB (nitrocast only)")
        return

    flags = RunFlags(args)

    cdi = cfg.CDI_DC_RELEASE if flags.type == "release" else cfg.CDI_DC_DEBUG
    if not cdi.exists():
        print(f"Error: {cdi} not found. Build it first.")
        sys.exit(1)

    if flags.emulator == "flycast":
        flycast = cfg.FLYCAST_BIN
        print(f"===> Launching Flycast with {cdi.name}...")
        os.execv(str(flycast), [str(flycast), str(cdi)])
    else:
        nitrocast = cfg.NITROCAST_BIN
        if flags.gdb:
            print(f"===> Launching Nitrocast with GDB ({flags.rend})...")
        else:
            print(f"===> Launching Nitrocast ({flags.rend})...")
        rend_flag = f"--rend={flags.rend}"
        os.execv(str(nitrocast), [str(nitrocast), rend_flag, str(cdi)])


def cmd_shell(args: list[str]):
    if args:
        enter_container(" ".join(args))
    else:
        enter_container("bash", interactive=True)
