"""KOSAIO container tool helpers.

Dreamcast utilities (pvrtex, wav2adpcm, mkdcdisc) prefer the running KOSAIO
container and fall back to local/stuff binaries when the container is not
available.
"""

from __future__ import annotations

import functools
import os
import shlex
import shutil
import subprocess

import config


@functools.lru_cache(maxsize=1)
def _container_state() -> str:
    """Return 'running', 'stopped', 'missing' or 'error' (read-only)."""
    if not shutil.which("podman"):
        return "missing"
    try:
        result = subprocess.run(
            ["podman", "inspect", "-f", "{{.State.Running}}",
             config.cfg.CONTAINER_NAME],
            capture_output=True, text=True, timeout=15)
    except Exception:
        return "error"
    if result.returncode != 0:
        return "missing"
    return "running" if result.stdout.strip() == "true" else "stopped"


def container_ready(start: bool = True) -> bool:
    state = _container_state()
    if state == "running":
        return True
    if state != "stopped" or not start:
        return False
    try:
        subprocess.run(["podman", "start", config.cfg.CONTAINER_NAME],
                       check=True, capture_output=True, text=True, timeout=60)
    except Exception:
        return False
    _container_state.cache_clear()
    return _container_state() == "running"


def container_shell(script: str, *, check: bool = False,
                    capture_output: bool = False, text: bool = True,
                    timeout: float | None = None):
    cmd = [
        "podman", "exec", config.cfg.CONTAINER_NAME, "bash", "-c",
        f"cd {shlex.quote(config.cfg.PROJECT_DIR)} && "
        f"{config.cfg.SOURCE_ENV} && {script}",
    ]
    return subprocess.run(cmd, check=check, capture_output=capture_output,
                          text=text, timeout=timeout)


def container_run(argv, **kwargs):
    return container_shell(shlex.join(str(a) for a in argv), **kwargs)


@functools.lru_cache(maxsize=None)
def _container_which_cached(name: str, candidates: tuple[str, ...],
                            start: bool) -> str | None:
    if not container_ready(start=start):
        return None
    parts = []
    for item in (name, *candidates):
        quoted = shlex.quote(item)
        if "/" in item or "\\" in item:
            parts.append(
                f'[ -x {quoted} ] && {{ printf "%s\\n" {quoted}; exit 0; }}')
        else:
            parts.append(
                f'p=$(command -v {quoted}) && {{ printf "%s\\n" "$p"; exit 0; }}')
    script = " ; ".join(parts) + " ; exit 1"
    try:
        result = container_shell(script, capture_output=True, text=True,
                                 timeout=30)
    except Exception:
        return None
    if result.returncode != 0:
        return None
    lines = [line.strip() for line in result.stdout.splitlines() if line.strip()]
    return lines[-1] if lines else None


def container_which(name: str, candidates=(), *, start: bool = True) -> str | None:
    return _container_which_cached(
        name, tuple(str(c) for c in candidates), start)


def to_container_path(host_path) -> str:
    root = os.path.abspath(str(config.cfg.PROJECT_ROOT))
    path = os.path.abspath(str(host_path))
    if path == root:
        return config.cfg.PROJECT_DIR
    if path.startswith(root + os.sep):
        rel = os.path.relpath(path, root)
        return os.path.join(config.cfg.PROJECT_DIR, rel)
    return str(host_path)


def find_host_tool(candidates) -> str | None:
    for candidate in candidates:
        if not candidate:
            continue
        value = str(candidate)
        if "/" in value or "\\" in value:
            if os.path.exists(value) and os.access(value, os.X_OK):
                return value
        else:
            found = shutil.which(value)
            if found:
                return found
    return None


def resolve_tool(name: str, *, container_candidates=(),
                 host_candidates=(), start: bool = True):
    """Resolve a tool as (source, path), preferring the KOSAIO container."""
    container_path = container_which(name, container_candidates, start=start)
    if container_path:
        return "container", container_path
    host_path = find_host_tool(host_candidates)
    if host_path:
        return "host", host_path
    return None, None
