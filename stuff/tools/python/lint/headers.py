#!/usr/bin/env python3
"""Audit and repair source-file license headers.

Provenance priority is upstream Id Software/Yamagi notice first, then a
Makroncast modifications notice below it.  The tracked manifest
`stuff/dreamcast/headers_provenance.json` records the expected header block
hash for every upstream-derived source file and classifies the rest.
"""

from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
MANIFEST = ROOT / "stuff/dreamcast/headers_provenance.json"


def _top_block(text: str) -> str:
    if text.startswith("\ufeff"):
        text = text[1:]
    if not text.lstrip().startswith("/*"):
        return ""
    start = text.find("/*")
    end = text.find("*/", start)
    if end < 0:
        return ""
    return text[start:end + 2]


def _normalize(header: str) -> str:
    return "\n".join(line.rstrip() for line in header.strip().splitlines())


def _sha(header: str) -> str:
    return hashlib.sha256(_normalize(header).encode()).hexdigest()


def _source_files() -> list[Path]:
    try:
        out = subprocess.check_output(
            ["git", "ls-files", "src/*.c", "src/*.h"],
            cwd=ROOT, text=True)
        return [Path(p) for p in out.splitlines()]
    except Exception:
        return sorted((ROOT / "src").rglob("*.c")) + sorted(
            (ROOT / "src").rglob("*.h"))


def _ref_root() -> Path | None:
    env = os.environ.get("MKDC_YQUAKE2_REF")
    if env:
        return Path(env)
    cand = ROOT.parent / "q2_sourceports" / "yquake2"
    return cand if cand.is_dir() else None


def _strip_top_block(text: str) -> tuple[str, str]:
    hdr = _top_block(text)
    if not hdr:
        return "", text
    idx = text.find(hdr)
    return hdr, text[idx + len(hdr):].lstrip("\r\n")


def audit() -> list[str]:
    manifest = json.loads(MANIFEST.read_text())
    files = _source_files()
    findings = []

    known = set(manifest)
    for path in files:
        rel = str(path)
        if rel not in known:
            findings.append(f"{rel}: not in headers_provenance.json")
            continue
        entry = manifest[rel]
        kind = entry.get("kind")
        if kind == "third_party":
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        header = _top_block(text)
        if kind == "upstream":
            expected = entry.get("header_sha256")
            if not header:
                findings.append(f"{rel}: missing upstream header")
                continue
            if expected and _sha(header) != expected:
                findings.append(
                    f"{rel}: top header differs from recorded upstream header")
            if entry.get("makroncast_notice_required"):
                rest = text[text.find(header) + len(header):]
                if "Makroncast" not in rest:
                    findings.append(
                        f"{rel}: missing Makroncast notice after upstream header")
        elif kind == "makroncast":
            if not header or "Makroncast" not in header:
                findings.append(f"{rel}: missing Makroncast header")

    for rel in sorted(known - {str(p) for p in files}):
        findings.append(f"{rel}: listed in manifest but file is missing")
    return findings


def fix() -> list[str]:
    """Restore upstream headers from the local reference where available."""
    ref = _ref_root()
    if ref is None:
        return ["reference yquake2 checkout not found (set MKDC_YQUAKE2_REF)"]
    manifest = json.loads(MANIFEST.read_text())
    changed = []
    for rel, entry in sorted(manifest.items()):
        if entry.get("kind") != "upstream":
            continue
        path = ROOT / rel
        if not path.exists():
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        header = _top_block(text)
        expected = entry.get("header_sha256")
        if header and expected and _sha(header) == expected:
            continue
        sources = entry.get("sources") or []
        if not sources:
            continue
        src = ref / sources[0]
        if not src.exists():
            continue
        src_header = _top_block(src.read_text(encoding="utf-8", errors="replace"))
        if not src_header:
            continue
        _, rest = _strip_top_block(text)
        new = src_header.rstrip() + "\n\n"
        if entry.get("makroncast_notice_required") and "Makroncast" not in rest:
            new += (
                "/*\n"
                f" * Makroncast - {path.name}\n"
                " *\n"
                " * Copyright (C) 2026 Makroncast\n"
                " *\n"
                " * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi\n"
                " * Quake II. It is distributed under the GNU General Public License,\n"
                " * version 2 or later; see LICENSE for details.\n"
                " */\n\n"
            )
        path.write_text(new + rest, encoding="utf-8")
        changed.append(rel)
    return changed


def cmd_lint_headers(args: list[str]) -> None:
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc lint-headers [--fix] [--json]")
        print("  Audit source-file license headers against headers_provenance.json.")
        print("  --fix  restore missing/changed upstream headers from the local")
        print("         reference checkout (MKDC_YQUAKE2_REF).")
        return
    if "--fix" in args:
        changed = fix()
        if changed and not any("not found" in c for c in changed):
            print(f"headers: restored {len(changed)} upstream header(s)")
        for item in changed:
            if "not found" in item:
                print(f"headers: {item}")
                sys.exit(1)
    findings = audit()
    if "--json" in args:
        print(json.dumps(findings, indent=2))
    elif findings:
        print(f"headers: {len(findings)} violation(s):")
        for item in findings:
            print(f"  {item}")
    else:
        print("headers: OK (all source headers match provenance)")
    if findings:
        sys.exit(1)


if __name__ == "__main__":
    cmd_lint_headers(sys.argv[1:])
