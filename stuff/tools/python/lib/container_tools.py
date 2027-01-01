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
    if config.in_container():
        return True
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
        "bash", "-c",
        f"cd {shlex.quote(config.cfg.PROJECT_DIR)} && "
        f"{config.cfg.SOURCE_ENV} && {script}",
    ]
    if not config.in_container():
        cmd = ["podman", "exec", config.cfg.CONTAINER_NAME, *cmd]
    return subprocess.run(cmd, check=check, capture_output=capture_output,
                          text=text, timeout=timeout)


def container_run(argv, **kwargs):
    return container_shell(shlex.join(str(a) for a in argv), **kwargs)


@functools.lru_cache(maxsize=None)
def _container_which_cached(name: str, candidates: tuple[str, ...],
                            start: bool) -> str | None:
    if config.in_container():
        return find_host_tool((name, *candidates))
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


_FFMPEG_CONTAINER_CANDIDATES = (
    "/usr/bin/ffmpeg",
    "/usr/local/bin/ffmpeg",
    "/opt/kosaio/data/bin/ffmpeg",
)


def _ffmpeg_host_candidates():
    return (config.cfg.FFMPEG_PATH, "ffmpeg",
            config.cfg.BIN_DIR / "ffmpeg")


def resolve_ffmpeg(*, start: bool = True):
    """Resolve ffmpeg as (source, path): KOSAIO container first, host fallback.

    An explicit FFMPEG_PATH (config.local.py / MKDC_FFMPEG_PATH) forces that
    host binary and skips the container probe.
    """
    if getattr(config.cfg, "FFMPEG_EXPLICIT", False):
        host_path = find_host_tool((config.cfg.FFMPEG_PATH,))
        return ("host", host_path) if host_path else (None, None)
    return resolve_tool(
        "ffmpeg",
        container_candidates=_FFMPEG_CONTAINER_CANDIDATES,
        host_candidates=_ffmpeg_host_candidates(),
        start=start)


def _under_project_root(path) -> bool:
    root = os.path.abspath(str(config.cfg.PROJECT_ROOT))
    candidate = os.path.abspath(str(path))
    return candidate == root or candidate.startswith(root + os.sep)


def run_ffmpeg(args, *, host_paths=(), **kwargs):
    """Run ffmpeg with `args` (binary excluded), preferring the container.

    `host_paths` lists the filesystem paths contained in `args`; they are
    translated to container paths when ffmpeg runs inside KOSAIO. If any path
    lies outside the project mount the call falls back to the host binary.
    """
    args = [str(a) for a in args]
    source, path = resolve_ffmpeg(start=True)
    if source == "container":
        if config.in_container():
            return subprocess.run([path, *args], **kwargs)
        if all(_under_project_root(p) for p in host_paths):
            translated = {str(p): to_container_path(p) for p in host_paths}
            mapped = [translated.get(a, a) for a in args]
            return container_run([path, *mapped], **kwargs)
        host_path = find_host_tool(_ffmpeg_host_candidates())
        if host_path:
            return subprocess.run([host_path, *args], **kwargs)
        raise RuntimeError(
            "ffmpeg is only available in the KOSAIO container, but the "
            "input/output paths are outside the project mount "
            f"({config.cfg.PROJECT_ROOT})")
    if source == "host":
        return subprocess.run([path, *args], **kwargs)
    raise RuntimeError("ffmpeg not found in KOSAIO container or host")
