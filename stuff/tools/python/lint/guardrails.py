#!/usr/bin/env python3
"""Backend-boundary and unsafe-string guardrails.

Checks:
  1. Outside src/backends/ no platform headers or direct OS/API calls
     (filesystem/stdio/stat/env/time/PVR/KOS/threading); engine code must use
     the HAL/bridge interfaces.
  2. No raw strcpy/strcat/sprintf/vsprintf/gets anywhere in src/.

Platform #ifdefs outside backends are reported as information (product/UI
differences may legitimately need them), not a failure.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
SRC = ROOT / "src"
BACKENDS = SRC / "backends"

FORBIDDEN_HEADERS = re.compile(
    r'#\s*include\s*<\s*(?:kos\.h|kos/[^>]+|dc/[^>]+|windows\.h|sys/stat\.h|'
    r'sys/types\.h|unistd\.h|fcntl\.h|dirent\.h|pthread\.h|malloc\.h|'
    r'SDL[^>]*|GL/[^>]+)\s*>'
)

# Allowed uses in specific non-backend files.
BOUNDARY_ALLOW = {
    # ramcast wrapper policy is the single place that intentionally includes
    # the wrapping library header.
    "src/common/wrappers.c": {"<ramcast/wrap.h>"},
}

FORBIDDEN_CALLS = [
    r"\bQ_fopen\s*\(",
    r"\bfopen\s*\(", r"\bfreopen\s*\(", r"\bfdopen\s*\(",
    r"\bfclose\s*\(", r"\bfread\s*\(", r"\bfwrite\s*\(",
    r"\bfseek\s*\(", r"\bftell\s*\(", r"\bfflush\s*\(",
    r"\bfprintf\s*\(", r"\bfputs\s*\(", r"\bfputc\s*\(",
    r"\bfgets\s*\(", r"\bfgetc\s*\(",
    r"\bstat\s*\(", r"\bfstat\s*\(", r"\blstat\s*\(",
    r"\bmkdir\s*\(", r"\brmdir\s*\(", r"\bopendir\s*\(",
    r"\breaddir\s*\(", r"\bclosedir\s*\(",
    r"\bgetcwd\s*\(", r"\bchdir\s*\(", r"\bunlink\s*\(",
    r"\bremove\s*\(", r"\brename\s*\(", r"\baccess\s*\(",
    r"\bgetenv\s*\(", r"\bsetenv\s*\(", r"\bputenv\s*\(",
    r"\btime\s*\(", r"\blocaltime\s*\(", r"\bgmtime\s*\(",
    r"\bpvr_[a-z0-9_]+\s*\(", r"\bkos_[a-z0-9_]+\s*\(",
    r"\bthd_[a-z0-9_]+\s*\(", r"\bmutex_[a-z0-9_]+\s*\(",
    r"\bdbgio_[a-z0-9_]+\s*\(",
]
FORBIDDEN_CALL_RES = [re.compile(p) for p in FORBIDDEN_CALLS]

UNSAFE_CALLS = re.compile(r"\b(strcpy|strcat|sprintf|vsprintf|gets)\s*\(")
PLATFORM_IFDEF = re.compile(
    r"^\s*#\s*(?:if|ifdef|ifndef|elif)\b.*\b"
    r"(PLATFORM_PC|PLATFORM_DC|PLATFORM_DREAMCAST|PLATFORM_LINUX|"
    r"_WIN32|__linux__|KOS)\b"
)


def strip_code(text: str) -> str:
    """Blank comments and string/char literal contents, preserving newlines."""
    out = []
    i = 0
    n = len(text)
    state = "code"
    while i < n:
        c = text[i]
        if state == "code":
            if text.startswith("//", i):
                state = "line"
                out.append("  ")
                i += 2
            elif text.startswith("/*", i):
                state = "block"
                out.append("  ")
                i += 2
            elif c == '"':
                state = "str"
                out.append(c)
                i += 1
            elif c == "'":
                state = "chr"
                out.append(c)
                i += 1
            else:
                out.append(c)
                i += 1
        elif state == "line":
            if c == "\n":
                state = "code"
                out.append("\n")
            else:
                out.append(" ")
            i += 1
        elif state == "block":
            if text.startswith("*/", i):
                state = "code"
                out.append("  ")
                i += 2
            elif c == "\n":
                out.append("\n")
                i += 1
            else:
                out.append(" ")
                i += 1
        elif state in ("str", "chr"):
            quote = '"' if state == "str" else "'"
            if c == "\\" and i + 1 < n:
                if text[i + 1] == "\n":
                    out.append(" \n")
                else:
                    out.append("  ")
                i += 2
                continue
            if c == quote:
                state = "code"
                out.append(c)
            elif c == "\n":
                state = "code"
                out.append("\n")
            else:
                out.append(" ")
            i += 1
    return "".join(out)


def _rel(path: Path) -> str:
    return path.relative_to(ROOT).as_posix()


def scan():
    boundary_findings = []
    unsafe_findings = []
    ifdef_files = {}

    paths = sorted(SRC.rglob("*.c")) + sorted(SRC.rglob("*.h"))
    for path in paths:
        rel = _rel(path)
        in_backend = BACKENDS in path.parents
        code = strip_code(path.read_text(encoding="utf-8", errors="replace"))
        for lineno, line in enumerate(code.splitlines(), 1):
            if not in_backend:
                allowed = BOUNDARY_ALLOW.get(rel, set())
                m = FORBIDDEN_HEADERS.search(line)
                if m and m.group(0) not in allowed:
                    boundary_findings.append(
                        f"{rel}:{lineno}: forbidden platform header: {m.group(0)}")
                for rx in FORBIDDEN_CALL_RES:
                    m = rx.search(line)
                    if m:
                        boundary_findings.append(
                            f"{rel}:{lineno}: direct system/API call outside "
                            f"src/backends/: {m.group(0)}")
                        break
                if PLATFORM_IFDEF.search(line):
                    ifdef_files.setdefault(rel, 0)
                    ifdef_files[rel] += 1

            if re.match(r"^\s*#\s*define\b", line):
                continue
            for m in UNSAFE_CALLS.finditer(line):
                unsafe_findings.append(
                    f"{rel}:{lineno}: unsafe string call: {m.group(0)}")

    return boundary_findings, unsafe_findings, ifdef_files


def cmd_lint_guardrails(args):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc lint-guardrails")
        print("  Audit backend/HAL boundaries and unsafe C string calls.")
        print("  Exits 0 when clean, 1 otherwise.")
        return

    boundary, unsafe, ifdefs = scan()

    if boundary:
        print(f"backend-boundary: {len(boundary)} violation(s):")
        for item in boundary:
            print(f"  {item}")
    else:
        print("backend-boundary: OK (no platform headers or direct OS/API "
              "calls outside src/backends/)")

    if unsafe:
        print(f"unsafe-strings: {len(unsafe)} violation(s):")
        for item in unsafe:
            print(f"  {item}")
    else:
        print("unsafe-strings: OK (no raw strcpy/strcat/sprintf/vsprintf/gets)")

    if ifdefs:
        total = sum(ifdefs.values())
        print(f"platform-ifdefs (report only): {total} in {len(ifdefs)} "
              "non-backend file(s)")
        for rel, count in sorted(ifdefs.items()):
            print(f"  {rel}: {count}")

    if boundary or unsafe:
        sys.exit(1)


if __name__ == "__main__":
    cmd_lint_guardrails(sys.argv[1:])
