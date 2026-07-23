"""Unified conversion reporting helpers."""

import os


def human_size(size: int | float) -> str:
    if size < 1024:
        return f"{size}B"
    elif size < 1024 * 1024:
        return f"{size / 1024:.1f}K"
    else:
        return f"{size / (1024 * 1024):.1f}M"


def _sign(diff: int) -> str:
    return "+" if diff > 0 else ("-" if diff < 0 else "")


def conv_line(rel_path: str, src_ext: str, src_size: int, dst_ext: str, dst_size: int) -> str:
    diff = dst_size - src_size
    pct = (diff / src_size * 100.0) if src_size else 0.0
    s = _sign(diff)
    return (f"  {rel_path} | {src_ext} {human_size(src_size)} → "
            f"{dst_ext} {human_size(dst_size)} | {s}{human_size(abs(diff))} ({s}{abs(pct):.0f}%)")


def conv_error(rel_path: str, src_ext: str, msg: str) -> str:
    return f"  {rel_path} | {src_ext} | FAIL: {msg}"


def conv_summary(src_ext: str, dst_ext: str, total_src: int, total_dst: int, count: int) -> str:
    diff = total_dst - total_src
    pct = (diff / total_src * 100.0) if total_src else 0.0
    s = _sign(diff)
    return (f"Total: {count} {src_ext} → {dst_ext} | "
            f"{human_size(total_src)} → {human_size(total_dst)} | "
            f"{s}{human_size(abs(diff))} ({s}{abs(pct):.0f}%)")


def conv_skip(rel_path: str, src_ext: str, reason: str = "already done") -> str:
    return f"  {rel_path} | {src_ext} | SKIP: {reason}"


def ext_label(ext: str) -> str:
    return ext.lstrip(".").upper()
