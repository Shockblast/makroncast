#!/usr/bin/env python3
"""Parse and summarize bsplab capture logs (BSPLAB*.TXT).

Usage (from repo root or bsplab dir):
    python3 stuff/experiments/bsplab/analyze_logs.py
    python3 stuff/experiments/bsplab/analyze_logs.py --deltas
    python3 stuff/experiments/bsplab/analyze_logs.py --variants
    python3 stuff/experiments/bsplab/analyze_logs.py --csv /tmp/bsplab.csv
    python3 stuff/experiments/bsplab/analyze_logs.py logs/BSPLAB*.TXT

Default log directory: <repo>/logs. No third-party dependencies.
"""
from __future__ import annotations

import argparse
import csv
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

LOG_RE = re.compile(r"(BSPLAB(?:VQ|RW)?)(\d+)\.TXT$")
SUITE_RE = re.compile(r"^suite=(\d+)/(\d+)\s+case=(\S+)")
STAT_RE = re.compile(r"^(\w+)\s+avg=([0-9.]+)\s+min=(\d+)\s+max=(\d+)")
KV_RE = re.compile(r"(\w+)=([^\s]+)")

VARIANT_LABEL = {
    "BSPLAB": "fullVQ",
    "BSPLABVQ": "smallVQ",
    "BSPLABRW": "rawSmall",
}

# (label, A, B): delta = A - B
DELTA_PAIRS = [
    ("cln", "cln_base", "raw_base"),
    ("glow_add(off)", "cln_glow_add", "cln_base"),
    ("glow_vtx(off)", "cln_glow_vtx", "cln_base"),
    ("glow_add(pix)", "cln_pix_glow_add", "cln_pix"),
    ("cac(pix)", "cln_pix_glow_add_cac", "cln_pix_glow_add"),
    ("near(pix)", "cln_pix_glow_add_near", "cln_pix_glow_add"),
    ("glow_vtx(pix)", "cln_pix_glow_vtx", "cln_pix_glow_add"),
    ("lm_vtx(vs pix)", "cln_vtx_glow_add", "cln_pix_glow_add"),
    ("lm_s16(vs pix)", "cln_s16_glow_add", "cln_pix_glow_add"),
    ("cac(s16)", "cln_s16_glow_add_cac", "cln_s16_glow_add"),
    ("lm_s88(vs s16)", "cln_s88_glow_add", "cln_s16_glow_add"),
    ("cln(pix)", "cln_pix_glow_add", "raw_pix_glow_add"),
    ("dma(vs sq)", "cln_pix_glow_add_dma", "cln_pix_glow_add"),
    ("cac+dma", "cln_pix_glow_add_cac_dma", "cln_pix_glow_add_dma"),
]

VARIANT_CASES = [
    "raw_base",
    "cln_base",
    "cln_pix_glow_add",
    "cln_pix_glow_add_cac",
    "cln_vtx_glow_add",
    "cln_s16_glow_add",
    "cln_s88_glow_add",
    "raw_pix_glow_add",
]


@dataclass
class Report:
    path: Path
    prefix: str
    num: int
    map: str = "?"
    bundle: str = "?"
    view: str = "?"
    suite_idx: int = 0
    suite_total: int = 0
    case: str = "?"
    flags: dict[str, int] = field(default_factory=dict)
    scalars: dict[str, str] = field(default_factory=dict)
    stats: dict[str, tuple[float, int, int]] = field(default_factory=dict)
    last: dict[str, int] = field(default_factory=dict)

    @property
    def variant(self) -> str:
        return VARIANT_LABEL.get(self.prefix, self.prefix)

    def avg(self, key: str, default: float = 0.0) -> float:
        row = self.stats.get(key)
        return row[0] if row else default

    def scalar_float(self, key: str, default: float = 0.0) -> float:
        try:
            return float(self.scalars.get(key, default))
        except ValueError:
            return default

    def scalar_int(self, key: str, default: int = 0) -> int:
        try:
            return int(self.scalars.get(key, default))
        except ValueError:
            return default


@dataclass
class Batch:
    prefix: str
    map: str
    bundle: str
    view: str
    start_num: int
    reports: list[Report] = field(default_factory=list)

    @property
    def variant(self) -> str:
        return VARIANT_LABEL.get(self.prefix, self.prefix)

    @property
    def complete(self) -> bool:
        expected = self.reports[0].suite_total if self.reports else 0
        seen = {r.suite_idx for r in self.reports}
        return bool(expected) and len(seen) == expected and expected in seen

    def by_case(self) -> dict[str, Report]:
        return {r.case: r for r in self.reports}


def parse_report(path: Path) -> Report | None:
    m = LOG_RE.search(path.name)
    if not m:
        return None
    r = Report(path=path, prefix=m.group(1), num=int(m.group(2)))
    try:
        text = path.read_text(errors="replace")
    except OSError:
        return None

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("BSPLAB "):
            continue

        sm = SUITE_RE.match(line)
        if sm:
            r.suite_idx = int(sm.group(1))
            r.suite_total = int(sm.group(2))
            r.case = sm.group(3)
            continue

        stm = STAT_RE.match(line)
        if stm:
            r.stats[stm.group(1)] = (
                float(stm.group(2)),
                int(stm.group(3)),
                int(stm.group(4)),
            )
            continue

        if line.startswith("flags="):
            body = line[len("flags="):]
            for tok in body.split():
                if ":" in tok:
                    k, v = tok.split(":", 1)
                    try:
                        r.flags[k] = int(v)
                    except ValueError:
                        pass
            continue

        if line.startswith("last_stats "):
            for k, v in KV_RE.findall(line[len("last_stats "):]):
                try:
                    r.last[k] = int(v)
                except ValueError:
                    pass
            continue

        if line.startswith("map="):
            r.map = line[4:]
            continue
        if line.startswith("bundle="):
            r.bundle = line[7:]
            continue
        if line.startswith("view="):
            r.view = line[5:]
            continue

        for k, v in KV_RE.findall(line):
            r.scalars.setdefault(k, v)
    return r


def collect_reports(paths: list[Path]) -> list[Report]:
    reports: list[Report] = []
    for p in paths:
        if p.is_dir():
            candidates = sorted(p.glob("BSPLAB*.TXT"))
        else:
            candidates = [p]
        for f in candidates:
            r = parse_report(f)
            if r:
                reports.append(r)
    reports.sort(key=lambda r: (r.prefix, r.num))
    return reports


def build_batches(reports: list[Report]) -> list[Batch]:
    batches: list[Batch] = []
    cur: Batch | None = None
    prev_num = None
    prev_prefix = None
    for r in reports:
        new_batch = (
            cur is None
            or r.prefix != prev_prefix
            or r.suite_idx == 1
            or r.map != cur.map
            or r.view != cur.view
            or (prev_num is not None and r.num != prev_num + 1)
        )
        if new_batch:
            cur = Batch(
                prefix=r.prefix,
                map=r.map,
                bundle=r.bundle,
                view=r.view,
                start_num=r.num,
            )
            batches.append(cur)
        assert cur is not None
        cur.reports.append(r)
        prev_num = r.num
        prev_prefix = r.prefix
    return batches


def short_view(view: str) -> str:
    parts = view.replace("yaw=", "").replace("pitch=", "").split()
    if len(parts) >= 5:
        return f"({parts[0]},{parts[1]},{parts[2]} yaw={parts[3]} pitch={parts[4]})"
    return view


def batch_title(i: int, b: Batch) -> str:
    return (
        f"[{i}] {b.variant} ({b.prefix}, {Path(b.bundle).name}) "
        f"map={b.map} view={short_view(b.view)}"
        + ("" if b.complete else "  [INCOMPLETE]")
    )


def print_tables(batches: list[Batch], only_case: str | None = None) -> None:
    cols = [
        ("case", 27, lambda r: r.case),
        ("frame", 8, lambda r: f"{r.avg('frame_us') / 1000:.2f}"),
        ("base", 7, lambda r: f"{r.avg('cpu_base_us') / 1000:.2f}"),
        ("lm", 7, lambda r: f"{r.avg('cpu_lm_us') / 1000:.2f}"),
        ("glow", 7, lambda r: f"{r.avg('cpu_glow_us') / 1000:.2f}"),
        ("buf", 7, lambda r: f"{r.avg('pvr_buf_us') / 1000:.2f}"),
        ("reg", 7, lambda r: f"{r.avg('pvr_reg_us') / 1000:.2f}"),
        ("rnd", 7, lambda r: f"{r.avg('pvr_rnd_us') / 1000:.2f}"),
        ("vtxKB", 7, lambda r: f"{r.avg('vtx_bytes') / 1024:.1f}"),
        ("verts", 6, lambda r: f"{r.avg('verts'):.0f}"),
        ("cached", 6, lambda r: str(r.last.get("cached", 0))),
        ("err", 5, lambda r: compact_err(r)),
    ]
    hdr = " ".join(name.rjust(6) if name not in ("case",) else name.ljust(width)
                   for name, width, _ in cols)
    for i, b in enumerate(batches, 1):
        print()
        print(batch_title(i, b))
        print(hdr)
        print("-" * len(hdr))
        for r in sorted(b.reports, key=lambda x: x.suite_idx):
            if only_case and r.case != only_case:
                continue
            vals = []
            for name, width, fn in cols:
                s = fn(r)
                vals.append(s.ljust(width) if name == "case" else s.rjust(width))
            print(" ".join(vals))


def compact_err(r: Report) -> str:
    keys = ("strip", "input", "ovf", "opb", "isp", "dma_overflow")
    bad = [f"{k}={r.scalars.get(k, '?')}" for k in keys
           if r.scalars.get(k, "0") not in ("0", "?")]
    return ",".join(bad) if bad else "-"


def metric_pairs(r: Report) -> dict[str, tuple[float, str]]:
    return {
        "frame": (r.avg("frame_us") / 1000.0, "ms"),
        "buf": (r.avg("pvr_buf_us") / 1000.0, "ms"),
        "reg": (r.avg("pvr_reg_us") / 1000.0, "ms"),
        "rnd": (r.avg("pvr_rnd_us") / 1000.0, "ms"),
        "base": (r.avg("cpu_base_us") / 1000.0, "ms"),
        "lm": (r.avg("cpu_lm_us") / 1000.0, "ms"),
        "glow": (r.avg("cpu_glow_us") / 1000.0, "ms"),
        "vtxKB": (r.avg("vtx_bytes") / 1024.0, "KB"),
        "verts": (r.avg("verts"), ""),
        "cached": (float(r.last.get("cached", 0)), ""),
    }


def print_deltas(batches: list[Batch]) -> None:
    cols = ["frame", "buf", "reg", "rnd", "base", "lm", "vtxKB", "verts", "cached"]
    for i, b in enumerate(batches, 1):
        cases = b.by_case()
        if not cases:
            continue
        print()
        print(batch_title(i, b))
        print(f"{'pair (A-B)':18} " + " ".join(c.rjust(7) for c in cols))
        print("-" * (18 + 1 + 8 * len(cols)))
        for label, a, bb in DELTA_PAIRS:
            if a not in cases or bb not in cases:
                continue
            ma = metric_pairs(cases[a])
            mb = metric_pairs(cases[bb])
            vals = []
            for c in cols:
                d = ma[c][0] - mb[c][0]
                vals.append(f"{d:+.2f}".rjust(7) if c in ("frame", "buf", "reg", "rnd", "base", "lm", "vtxKB")
                            else f"{d:+.0f}".rjust(7))
            print(f"{label:18} " + " ".join(vals))


def print_variants(batches: list[Batch]) -> None:
    groups: dict[tuple[str, str], list[Batch]] = {}
    for b in batches:
        groups.setdefault((b.map, b.view), []).append(b)
    for (mapname, view), bs in sorted(groups.items()):
        if len(bs) < 2:
            continue
        print()
        print(f"map={mapname} view={short_view(view)}")
        print(f"{'variant':10} {'case':26} {'frame':>7} {'reg':>7} {'rnd':>7} "
              f"{'vtxKB':>7} {'verts':>6} {'cached':>6}")
        print("-" * 86)
        for b in sorted(bs, key=lambda x: x.variant):
            cases = b.by_case()
            for cname in VARIANT_CASES:
                r = cases.get(cname)
                if not r:
                    continue
                print(
                    f"{b.variant:10} {cname:26} "
                    f"{r.avg('frame_us') / 1000:7.2f} "
                    f"{r.avg('pvr_reg_us') / 1000:7.2f} "
                    f"{r.avg('pvr_rnd_us') / 1000:7.2f} "
                    f"{r.avg('vtx_bytes') / 1024:7.1f} "
                    f"{r.avg('verts'):6.0f} {r.last.get('cached', 0):6d}"
                )
            print()


def write_csv(batches: list[Batch], path: Path) -> None:
    fields = [
        "batch", "variant", "prefix", "bundle", "map", "view", "suite_idx",
        "suite_total", "case", "flags", "load_ms", "capture_frames",
        "frame_us", "cpu_base_us", "cpu_lm_us", "cpu_glow_us", "cpu_hud_us",
        "pvr_buf_us", "pvr_reg_us", "pvr_rnd_us", "pvr_frame_us", "vtx_bytes",
        "surfaces", "polys", "verts", "strip_fast", "strip_fan", "clip",
        "glow_surfs", "lm_surfs", "cached", "pvr_strip", "pvr_input",
        "pvr_ovf", "pvr_opb", "pvr_isp", "dma", "dma_overflow",
        "dma_bufs_kb", "lm_vram_rgb", "lm_vram_int",
    ]
    with path.open("w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=fields)
        w.writeheader()
        for i, b in enumerate(batches, 1):
            for r in sorted(b.reports, key=lambda x: x.suite_idx):
                flags = " ".join(f"{k}:{v}" for k, v in sorted(r.flags.items()))
                w.writerow({
                    "batch": i,
                    "variant": b.variant,
                    "prefix": r.prefix,
                    "bundle": Path(r.bundle).name,
                    "map": r.map,
                    "view": r.view,
                    "suite_idx": r.suite_idx,
                    "suite_total": r.suite_total,
                    "case": r.case,
                    "flags": flags,
                    "load_ms": r.scalars.get("load_ms", ""),
                    "capture_frames": r.scalars.get("capture_frames", ""),
                    **{
                        k: f"{r.avg(k):.3f}"
                        for k in (
                            "frame_us", "cpu_base_us", "cpu_lm_us",
                            "cpu_glow_us", "cpu_hud_us", "pvr_buf_us",
                            "pvr_reg_us", "pvr_rnd_us", "pvr_frame_us",
                            "vtx_bytes", "surfaces", "polys", "verts",
                            "strip_fast", "strip_fan", "clip", "glow_surfs",
                            "lm_surfs",
                        )
                    },
                    "cached": r.last.get("cached", 0),
                    "pvr_strip": r.scalars.get("strip", 0),
                    "pvr_input": r.scalars.get("input", 0),
                    "pvr_ovf": r.scalars.get("ovf", 0),
                    "pvr_opb": r.scalars.get("opb", 0),
                    "pvr_isp": r.scalars.get("isp", 0),
                    "dma": r.flags.get("dma", 0),
                    "dma_overflow": r.scalars.get("dma_overflow", 0),
                    "dma_bufs_kb": "/".join(str(r.scalars.get(k, ""))
                                            for k in ("op", "tr", "pt")),
                    "lm_vram_rgb": r.scalars.get("lm_vram_rgb", ""),
                    "lm_vram_int": r.scalars.get("lm_vram_int", ""),
                })
    print(f"wrote {path}")


def main() -> int:
    repo_default = Path(__file__).resolve().parents[3] / "logs"
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logs", nargs="*", type=Path,
                    help=f"log files or directories (default: {repo_default})")
    ap.add_argument("--tables", action="store_true", help="print per-batch case tables")
    ap.add_argument("--deltas", action="store_true", help="print key A-B deltas per batch")
    ap.add_argument("--variants", action="store_true",
                    help="compare fullVQ/smallVQ/rawSmall on matching map+view")
    ap.add_argument("--case", help="filter --tables to one case name")
    ap.add_argument("--csv", type=Path, help="write tidy CSV to PATH")
    ap.add_argument("--list", action="store_true", help="only list detected batches")
    args = ap.parse_args()

    paths = args.logs or [repo_default]
    reports = collect_reports(paths)
    if not reports:
        print("no BSPLAB*.TXT logs found", file=sys.stderr)
        return 1
    batches = build_batches(reports)

    if args.list:
        for i, b in enumerate(batches, 1):
            print(batch_title(i, b), f"cases={len(b.reports)}")
        return 0

    do_tables = args.tables or not (args.deltas or args.variants or args.csv)
    do_deltas = args.deltas or not (args.tables or args.variants or args.csv)
    if do_tables:
        print_tables(batches, args.case)
    if do_deltas:
        print_deltas(batches)
    if args.variants:
        print_variants(batches)
    if args.csv:
        write_csv(batches, args.csv)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
