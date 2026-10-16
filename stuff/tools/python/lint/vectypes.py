#!/usr/bin/env python3
"""Audit: SH-4 vector macros must only see float[3] operands.

On Dreamcast, arch_sh4.h redefines DotProduct, VectorSubtract, VectorAdd,
VectorCopy, VectorClear and VectorNegate as 12-byte shz_vec3_t struct ops.
The generic (PC) macros are element-wise and type-agnostic, so passing
short[3]/int[3] operands works on PC and silently over-reads/overwrites
6 bytes on DC (proven by `prediction miss: -16714367`, impossible as a
sum of shorts).

This checker exits non-zero listing every offending call site, so a new
violation can never slip in unnoticed. See AGENTS.md, "Vector macros
assume float[3]".
"""

import re
import sys
from pathlib import Path

MACROS = ("DotProduct", "VectorSubtract", "VectorAdd", "VectorCopy",
          "VectorClear", "VectorNegate")

# Operand spellings that are short[]/int[] in this codebase, never float[3].
# (Checked against the *code* part of each call, never the file path, and
#  never inside comments, so NOTE comments documenting fixed sites stay silent.)
SHORT_OPS = (
    r"pm\.s\.",          # pmove_state_t origin/velocity (short[3])
    r"\.pmove\.",        # playerstate/es pmove (short[3])
    r"predicted_origins",  # short[CMD_BACKUP][3]
    r"cmd->angles",      # ANGLE2SHORT short[3]
    r"cmds\s*\[",        # usercmd_t array (angles are short[3])
    r"\bstats\s*\[",     # short stats
)

CALL_RE = re.compile(
    r"\b(DotProduct|VectorSubtract|VectorAdd|VectorCopy|VectorClear|VectorNegate)\s*\(")
SHORT_RE = re.compile("|".join("(%s)" % p for p in SHORT_OPS))
LINE_COMMENT_RE = re.compile(r"//.*$")
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/")


def repo_root():
    here = Path(__file__).resolve()
    for parent in (here,) + tuple(here.parents):
        if (parent / "src").is_dir() and (parent / "stuff").is_dir():
            return parent
    return here.parents[5]


def strip_comments(text):
    text = BLOCK_COMMENT_RE.sub("", text)
    return LINE_COMMENT_RE.sub("", text)


def extract_call(lines, idx, paren_col):
    """Collect source from the '(' at lines[idx][paren_col] through its
    matching ')', possibly spanning lines. Returns (text, end_idx)."""
    depth = 0
    buf = []
    i, k = idx, paren_col
    while i < len(lines):
        line = lines[i]
        while k < len(line):
            ch = line[k]
            buf.append(ch)
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth == 0:
                    return "".join(buf), i
            k += 1
        buf.append("\n")
        i += 1
        k = 0
    return "".join(buf), i


def audit_file(path):
    findings = []
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        return [f"{path}: cannot read ({exc})"]
    lines = text.split("\n")
    for idx, line in enumerate(lines):
        for match in CALL_RE.finditer(line):
            paren_col = line.find("(", match.start())
            call_text, _ = extract_call(lines, idx, paren_col)
            code = strip_comments(call_text)
            hit = SHORT_RE.search(code)
            if hit:
                snippet = " ".join(code.strip().split())[:120]
                findings.append(f"{path}:{idx + 1}: {hit.group(0)} in {snippet}")
    return findings


def cmd_lint(args):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc lint")
        print("  Audit SH-4 vector-macro operand types (short/int misuse).")
        print("  Exits 0 when clean, 1 listing offending call sites.")
        return

    root = repo_root()
    src = root / "src"
    findings = []
    for path in sorted(src.rglob("*.c")) + sorted(src.rglob("*.h")):
        findings.extend(audit_file(path))

    if findings:
        print(f"vector-types: {len(findings)} violation(s) — "
              "SH-4 macros must only see float[3] operands:")
        for finding in findings:
            print(f"  {finding}")
        print("See AGENTS.md, 'Vector macros assume float[3]'.")
        sys.exit(1)

    print("vector-types: OK (no short/int operands to SH-4 vector macros)")


if __name__ == "__main__":
    cmd_lint(sys.argv[1:])
