# Makroncast Runtime Configuration
# =================================
# Loads config.py.example for defaults, then applies local overrides
# from config.local.py (if exists). All values overridable via MKDC_* env vars.

from pathlib import Path
import os
import subprocess
import shutil

# Project root is 5 levels up:
#   config.py → tools → dreamcast → stuff → project root
_PROJECT_ROOT = Path(__file__).parent.parent.parent.parent.parent

# --- Load defaults from config.py.example at project root ---
_cfg_defaults = _PROJECT_ROOT / "config.py.example"
exec(compile(open(_cfg_defaults).read(), str(_cfg_defaults), "exec"))

# --- Apply local overrides from config.local.py (if exists) ---
_cfg_local = _PROJECT_ROOT / "config.local.py"
if _cfg_local.exists():
    exec(compile(open(_cfg_local).read(), str(_cfg_local), "exec"))

# --- Apply MKDC_* environment overrides ---
for _key, _val in os.environ.items():
    if _key.startswith("MKDC_"):
        _py_key = _key[5:]
        if _py_key in dir():
            globals()[_py_key] = _val


# --- Container execution ---

def enter_container(cmd: str, interactive: bool = False) -> subprocess.CompletedProcess:
    """Run a command inside the KOS Podman container."""
    if not shutil.which("podman"):
        raise RuntimeError("podman not found on host")

    result = subprocess.run(
        ["podman", "inspect", "-f", "{{.State.Running}}", CONTAINER_NAME],
        capture_output=True, text=True
    )
    if result.returncode != 0:
        raise RuntimeError(f"Container '{CONTAINER_NAME}' not found")
    if result.stdout.strip() != "true":
        subprocess.run(["podman", "start", CONTAINER_NAME], check=True)

    podman_args = ["podman", "exec"]
    if interactive:
        podman_args.append("-it")
    podman_args += [CONTAINER_NAME, "bash", "-c",
                    f"cd {PROJECT_DIR} && {SOURCE_ENV} && {cmd}"]

    return subprocess.run(podman_args, check=True)


# --- Helpers ---

def pc_bin_base(arch: int = 64) -> str:
    """Return the PC binary basename for the given arch."""
    return PC64_BIN_BASE if arch == 64 else PC32_BIN_BASE


def lowercase_tree(root: str):
    """Recursively lowercase all files and directories in the tree."""
    for parent, dirs, files in os.walk(root, topdown=False):
        for name in files:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst:
                if os.path.exists(dst):
                    os.remove(src)
                else:
                    os.rename(src, dst)
        for name in dirs:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst and not os.path.exists(dst):
                os.rename(src, dst)
