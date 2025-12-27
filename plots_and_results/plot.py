#!/usr/bin/env python3
# e.py — Transparent zsim.out summarizer with provenance + plots
# Usage:
#   python e.py "C:\\Users\\jacob\\Downloads\\hw4_results" --out results.csv --plots plots
#
# CSV columns (front block are the originals your charts use):
#   policy,benchmark,cycles,instructions,IPC,L3_misses,L3_slices,L3_MPKI,zsim_out,
#   ncores,core_source,CPI,cycles_core_sum,cCycles_core_sum,procCycles_sum,procCCycles_sum,
#   procInstrs_sum,per_core_cycles,per_core_instrs,per_core_ipc,
#   llc_source,llc_slice_blocks_found,llc_agg_blocks_found,l3_mGETS,l3_mGETXIM,l3_mGETXSM,
#   l3_slice_total,l3_agg_total,l3_slice_by_cat,l3_agg_by_cat,l3_per_slice_breakdown
#
from __future__ import annotations
import argparse, csv, json, re
from pathlib import Path
from typing import Dict, Tuple, Optional, List, Any

# ----------------------------- helpers -----------------------------

def _compile_number_pat(key: str) -> re.Pattern:
    return re.compile(rf'^\s*{re.escape(key)}:\s*([0-9][0-9,]*)\b', re.M)

def _sum_key_in_block(block: str, key: str) -> int:
    pat = _compile_number_pat(key)
    total = 0
    for m in pat.finditer(block):
        total += int(m.group(1).replace(',', ''))
    return total

def _read_key_once(block: str, key: str) -> Optional[int]:
    m = _compile_number_pat(key).search(block)
    if not m: return None
    return int(m.group(1).replace(',', ''))

def _sum_table_numbers(table_text: str) -> int:
    row_pat = re.compile(r'^\s*\d+:\s*([0-9][0-9,]*)\b.*$', re.M)
    return sum(int(x.replace(',', '')) for x in row_pat.findall(table_text))

def _blocks_from_headers(content: str, headers: List[re.Match]) -> List[Tuple[int,int]]:
    spans: List[Tuple[int,int]] = []
    for i, m in enumerate(headers):
        s = m.start()
        e = headers[i + 1].start() if i + 1 < len(headers) else len(content)
        spans.append((s, e))
    return spans

# ----------------------------- parsers -----------------------------

CORE_HEADER_RX = re.compile(r'^\s*[^:\s]+-\d+:\s*#\s*Core stats\s*$', re.M)

# STRICT LLC misses per instructor (no GETS.miss etc.)
MISS_CATS = ("mGETS", "mGETXIM", "mGETXSM")

def parse_cores(content: str) -> Tuple[Dict[str, Any], List[Dict[str, int]]]:
    """
    Returns:
      core_meta: {
        ncores, core_source ('per-core'|'procTables'),
        cycles_core_sum, ccycles_core_sum, instrs_core_sum,
        procCycles_sum, procCCycles_sum, procInstrs_sum,
        total_cycles, instructions
      }
      per_core_list: [{"cycles":..,"cCycles":..,"instrs":..}, ...]
    """
    core_matches = [m for m in CORE_HEADER_RX.finditer(content)]
    core_blocks  = _blocks_from_headers(content, core_matches)
    ncores = len(core_blocks)

    cycles = 0
    ccycles = 0
    instrs = 0
    per_core: List[Dict[str, int]] = []

    if core_blocks:
        for (s, e) in core_blocks:
            block = content[s:e]
            c  = _read_key_once(block, "cycles")  or 0
            cc = _read_key_once(block, "cCycles") or 0
            ins= _read_key_once(block, "instrs")  or 0
            cycles  += c
            ccycles += cc
            instrs  += ins
            per_core.append({"cycles": c, "cCycles": cc, "instrs": ins})

    procCycles_sum = procCCycles_sum = procInstrs_sum = 0

    core_source = "per-core"
    if (cycles + ccycles) == 0 or instrs == 0:
        core_source = "procTables"
        def grab_table(block_name: str) -> Optional[str]:
            m = re.search(
                rf'^\s*{re.escape(block_name)}:\s*#.*?\n'
                r'((?:^\s*\d+:\s*[0-9][0-9,]*.*\n)+)', content, re.M)
            return m.group(1) if m else None

        pc  = grab_table("procCycles")
        pcc = grab_table("procCCycles")
        pi  = grab_table("procInstrs")

        if pc:
            procCycles_sum = _sum_table_numbers(pc)
        if pcc:
            procCCycles_sum = _sum_table_numbers(pcc)
        if pi:
            procInstrs_sum = _sum_table_numbers(pi)

        cycles  = procCycles_sum
        ccycles = procCCycles_sum
        instrs  = procInstrs_sum
        per_core = []

    meta = dict(
        ncores=ncores,
        core_source=core_source,
        cycles_core_sum=cycles,
        ccycles_core_sum=ccycles,
        instrs_core_sum=instrs,
        procCycles_sum=procCycles_sum,
        procCCycles_sum=procCCycles_sum,
        procInstrs_sum=procInstrs_sum,
        total_cycles=cycles + ccycles,
        instructions=instrs,
    )
    return meta, per_core

def _build_llc_header_regexes(llc_names: List[str]) -> Tuple[re.Pattern, re.Pattern]:
    alt = "|".join(re.escape(n) for n in llc_names)
    slice_rx = re.compile(rf'^\s*({alt})-(\d+):\s*#\s*Cache stats\s*$', re.M)
    agg_rx   = re.compile(rf'^\s*({alt})\s*:\s*#\s*Cache stats\s*$', re.M)
    return slice_rx, agg_rx

def parse_l3(content: str, llc_names: List[str]) -> Dict[str, Any]:
    """
    Returns:
    {
      'llc_source': 'slices'|'aggregate'|'none',
      'slice_blocks': N, 'agg_blocks': M,
      'slice_totals_by_cat': {mGETS:.., mGETXIM:.., mGETXSM:..}, 'slice_total_misses': X,
      'agg_totals_by_cat':   {...},                               'agg_total_misses': Y,
      'per_slice_breakdown': [{'slice': idx, 'mGETS':..,'mGETXIM':..,'mGETXSM':..,'total':..}, ...]
    }
    """
    slice_rx, agg_rx = _build_llc_header_regexes(llc_names)

    slice_matches = [m for m in slice_rx.finditer(content)]
    slice_spans   = _blocks_from_headers(content, slice_matches)

    per_slice = []
    slice_totals = {k: 0 for k in MISS_CATS}
    for (m, (s, e)) in zip(slice_matches, slice_spans):
        block = content[s:e]
        rec = {"slice": int(m.group(2))}
        for k in MISS_CATS:
            rec[k] = _sum_key_in_block(block, k)
            slice_totals[k] += rec[k]
        rec["total"] = sum(rec[k] for k in MISS_CATS)
        per_slice.append(rec)

    slice_total_misses = sum(slice_totals.values())

    agg_matches = [m for m in agg_rx.finditer(content)]
    agg_spans   = _blocks_from_headers(content, agg_matches)

    agg_totals = {k: 0 for k in MISS_CATS}
    for (s, e) in agg_spans:
        block = content[s:e]
        for k in MISS_CATS:
            agg_totals[k] += _sum_key_in_block(block, k)
    agg_total_misses = sum(agg_totals.values())

    if per_slice:
        llc_source = "slices"
    elif agg_spans:
        llc_source = "aggregate"
    else:
        llc_source = "none"

    return {
        "llc_source": llc_source,
        "slice_blocks": len(per_slice),
        "agg_blocks": len(agg_spans),
        "slice_totals_by_cat": slice_totals,
        "slice_total_misses": slice_total_misses,
        "agg_totals_by_cat": agg_totals,
        "agg_total_misses": agg_total_misses,
        "per_slice_breakdown": sorted(per_slice, key=lambda r: r["slice"]),
    }

# ----------------------------- summarizer -----------------------------

def _safe_div(a: float, b: float) -> float:
    return a / b if b else 0.0

def parse_zsim_file(path: Path, llc_names: List[str]) -> Dict[str, Any]:
    try:
        content = path.read_text(encoding="utf-8", errors="ignore")
    except Exception as e:
        print(f"[WARN] {path}: read-failed: {e}")
        return {}

    core_meta, per_core = parse_cores(content)
    total_cycles = int(core_meta["total_cycles"])
    instrs       = int(core_meta["instructions"])

    l3 = parse_l3(content, llc_names)
    if l3["llc_source"] == "slices":
        used_by_cat = l3["slice_totals_by_cat"]
        used_total  = int(l3["slice_total_misses"])
        l3_slices   = l3["slice_blocks"]
    elif l3["llc_source"] == "aggregate":
        used_by_cat = l3["agg_totals_by_cat"]
        used_total  = int(l3["agg_total_misses"])
        l3_slices   = 0
    else:
        used_by_cat = {k: 0 for k in MISS_CATS}
        used_total  = 0
        l3_slices   = 0

    ipc = _safe_div(instrs, total_cycles)
    cpi = _safe_div(total_cycles, instrs)
    mpki = 1000.0 * _safe_div(used_total, instrs)

    core_cycles  = [int(d.get("cycles", 0)) + int(d.get("cCycles", 0)) for d in per_core]
    core_instrs  = [int(d.get("instrs", 0)) for d in per_core]
    core_ipc     = [_safe_div(i, c) for i, c in zip(core_instrs, core_cycles)] if core_cycles else []

    return {
        # original metrics
        "cycles": total_cycles,
        "instructions": instrs,
        "IPC": ipc,
        "L3_misses": used_total,
        "L3_slices": l3_slices,
        "L3_MPKI": mpki,
        # core provenance
        "ncores": core_meta["ncores"],
        "core_source": core_meta["core_source"],
        "CPI": cpi,
        "cycles_core_sum": core_meta["cycles_core_sum"],
        "cCycles_core_sum": core_meta["ccycles_core_sum"],
        "procCycles_sum": core_meta["procCycles_sum"],
        "procCCycles_sum": core_meta["procCCycles_sum"],
        "procInstrs_sum": core_meta["procInstrs_sum"],
        "per_core_cycles": json.dumps(core_cycles, separators=(",", ":")),
        "per_core_instrs": json.dumps(core_instrs, separators=(",", ":")),
        "per_core_ipc":    json.dumps(core_ipc,    separators=(",", ":")),
        # llc provenance
        "llc_source": l3["llc_source"],
        "llc_slice_blocks_found": l3["slice_blocks"],
        "llc_agg_blocks_found":   l3["agg_blocks"],
        "l3_mGETS":  int(used_by_cat.get("mGETS", 0)),
        "l3_mGETXIM":int(used_by_cat.get("mGETXIM", 0)),
        "l3_mGETXSM":int(used_by_cat.get("mGETXSM", 0)),
        "l3_slice_total": int(l3["slice_total_misses"]),
        "l3_agg_total":   int(l3["agg_total_misses"]),
        "l3_slice_by_cat": json.dumps(l3["slice_totals_by_cat"], separators=(",", ":")),
        "l3_agg_by_cat":   json.dumps(l3["agg_totals_by_cat"],   separators=(",", ":")),
        "l3_per_slice_breakdown": json.dumps(l3["per_slice_breakdown"], separators=(",", ":")),
    }

# ----------------------------- IO & CSV -----------------------------

def discover_runs(root: Path) -> List[Tuple[str, str, Path]]:
    runs: List[Tuple[str, str, Path]] = []
    if not root.is_dir():
        print(f"[ERR] {root} is not a directory")
        return runs
    for policy_dir in sorted(p for p in root.iterdir() if p.is_dir()):
        policy = policy_dir.name
        for bench_dir in sorted(p for p in policy_dir.iterdir() if p.is_dir()):
            bench = bench_dir.name
            zsim_path = bench_dir / "zsim.out"
            if not zsim_path.is_file():
                alts = sorted(bench_dir.glob("zsim*.out"))
                if alts:
                    zsim_path = alts[0]
                else:
                    print(f"[WARN] {policy}/{bench}: zsim.out not found")
                    continue
            runs.append((policy, bench, zsim_path))
    return runs

CSV_FIELDS = [
    "policy","benchmark","cycles","instructions","IPC","L3_misses","L3_slices","L3_MPKI","zsim_out",
    "ncores","core_source","CPI",
    "cycles_core_sum","cCycles_core_sum","procCycles_sum","procCCycles_sum","procInstrs_sum",
    "per_core_cycles","per_core_instrs","per_core_ipc",
    "llc_source","llc_slice_blocks_found","llc_agg_blocks_found",
    "l3_mGETS","l3_mGETXIM","l3_mGETXSM",
    "l3_slice_total","l3_agg_total","l3_slice_by_cat","l3_agg_by_cat","l3_per_slice_breakdown",
]

def write_csv(rows: List[Dict[str, Any]], out_path: Path):
    with out_path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=CSV_FIELDS)
        w.writeheader()
        for r in rows:
            r_out = dict(r)
            # pretty print floats
            r_out["IPC"] = f'{float(r["IPC"]):.8f}'
            r_out["L3_MPKI"] = f'{float(r["L3_MPKI"]):.8f}'
            r_out["CPI"] = f'{float(r["CPI"]):.8f}'
            w.writerow(r_out)
    print(f"[OK] Wrote CSV: {out_path}  (rows={len(rows)})")

# ----------------------------- plotting & wins -----------------------------

def _dynamic_figsize(n_bench: int, base_w: float = 24.0, base_h: float = 13.5, per_bench: float = 0.9) -> tuple:
    w = max(base_w, base_w + per_bench * max(0, n_bench - 12))
    return (w, base_h)

def _stack_group_labels(ax, x, values_by_pol, labels_by_pol, policies, colors_by_pol,
                        overall_ymax: float, line_frac: float = 0.030, top_pad_frac: float = 0.10,
                        fontsize: int = 14):
    n_p = len(policies)
    dy = overall_ymax * line_frac if overall_ymax > 0 else 1.0
    extra = overall_ymax * (top_pad_frac + line_frac * (n_p + 1))
    ax.set_ylim(0, overall_ymax + extra if overall_ymax > 0 else 1.0)
    for j in range(len(x)):
        col_top = max(values_by_pol[p][j] for p in policies)
        y0 = col_top + dy
        for i, p in enumerate(policies):
            ax.text(x[j], y0 + i * dy, labels_by_pol[p][j],
                    ha="center", va="bottom", color=colors_by_pol[p], fontsize=fontsize)

def _append_avg_column(benchmarks: List[str], series_by_pol: Dict[str, List[float]]) -> Tuple[List[str], Dict[str, List[float]]]:
    if not benchmarks:
        return benchmarks, series_by_pol
    avg_vals: Dict[str, float] = {p: (sum(vals)/len(vals) if vals else 0.0) for p, vals in series_by_pol.items()}
    new_series = {p: vals + [avg_vals[p]] for p, vals in series_by_pol.items()}
    new_bench = benchmarks + ["AVG"]
    return new_bench, new_series

def _compute_wins(rows: List[Dict[str, object]], metric: str, lower_is_better: bool) -> Dict[str, int]:
    wins: Dict[str, int] = {}
    from collections import defaultdict
    by_bench: Dict[str, List[Dict[str, object]]] = defaultdict(list)
    for r in rows:
        by_bench[r["benchmark"]].append(r)
    for bench, group in by_bench.items():
        if bench == "AVG":
            continue
        vals = [(g["policy"], float(g[metric])) for g in group]
        if not vals: continue
        if lower_is_better:
            best = min(v for _, v in vals); eps = 1e-12
            winners = [p for p, v in vals if v <= best + eps]
        else:
            best = max(v for _, v in vals); eps = 1e-12
            winners = [p for p, v in vals if v >= best - eps]
        for p in winners:
            wins[p] = wins.get(p, 0) + 1
    return wins

def maybe_plots(rows: List[Dict[str, object]], plots_dir: Optional[Path]):
    if not plots_dir:
        return
    plots_dir.mkdir(parents=True, exist_ok=True)

    if not rows:
        print("[WARN] No rows provided for plotting")
        return

    # Patterns are lowercase; we match by "starts with" so extra suffixes are fine
    SPEC_INT_PATTERNS = (
        "bzip2", "gcc", "mcf", "hmmer", "xalancbmk",
        "sjeng", "libquantum",
    )
    SPEC_FP_PATTERNS = (
        "milc", "cactusadm", "leslie3d", "namd", "calculix",
        "soplex", "lbm",
    )
    PARSEC_PATTERNS = (
        "blackscholes", "blackschoels",  # both spellings
        "bodytrack", "fluidanimate", "streamcluster", "swaptions",
        "canneal", "x264",
    )

    def classify_bench(bench_name: str) -> str:
        b = bench_name.lower()
        for p in SPEC_INT_PATTERNS:
            if b.startswith(p):
                return "SPEC_INT"
        for p in SPEC_FP_PATTERNS:
            if b.startswith(p):
                return "SPEC_FP"
        for p in PARSEC_PATTERNS:
            if b.startswith(p):
                return "PARSEC"
        return "OTHER"

    # Global policy set: every policy appears in every group with 0s if missing
    all_policies_global = sorted({r["policy"] for r in rows})

    # Partition rows by group
    groups: Dict[str, List[Dict[str, object]]] = {
        "SPEC_INT": [],
        "SPEC_FP": [],
        "PARSEC": [],
        "OTHER": [],
    }
    for r in rows:
        g = classify_bench(r["benchmark"])
        groups[g].append(r)

    # ----------------- per-group plotting helper -----------------
    def _plot_group(group_rows: List[Dict[str, object]], group_name: str):
        if not group_rows:
            print(f"[INFO] No rows for {group_name}, skipping plots")
            return

        group_dir = plots_dir / group_name
        group_dir.mkdir(parents=True, exist_ok=True)

        # Benchmarks in this group (full names, including suffixes)
        all_benchmarks = sorted({r["benchmark"] for r in group_rows})
        policies = all_policies_global

        # Subsets only for winner tallies / sanity, NOT for axis definitions
        good_ipc = [r for r in group_rows if r["cycles"] > 0 and r["instructions"] > 0]
        good_cyc = [r for r in group_rows if r["cycles"] > 0]

        def series(rows_subset: List[Dict[str, object]],
                   metric: str,
                   benchmarks: List[str],
                   policies: List[str]) -> Dict[str, List[float]]:
            by_pol: Dict[str, Dict[str, float]] = {}
            for r in rows_subset:
                pol = r["policy"]
                bench = r["benchmark"]
                by_pol.setdefault(pol, {})[bench] = float(r[metric])
            # For any missing (policy, benchmark), fill with 0.0 so bars still appear
            return {
                p: [by_pol.get(p, {}).get(b, 0.0) for b in benchmarks]
                for p in policies
            }

        import matplotlib.pyplot as plt
        import numpy as np

        TITLE_FS, LABEL_FS, TICK_FS, LEGEND_FS = 26, 18, 15, 15

        # ---------- IPC ----------
        if all_benchmarks and policies:
            benchmarks = all_benchmarks
            ipc_by_pol = series(group_rows, "IPC", benchmarks, policies)
            bench_ipc, ipc_by_pol = _append_avg_column(benchmarks, ipc_by_pol)

            x = np.arange(len(bench_ipc))
            width = 0.85 / max(1, len(policies))
            fig_w, fig_h = _dynamic_figsize(len(bench_ipc))
            fig, ax = plt.subplots(figsize=(fig_w, fig_h))

            colors_by_pol: Dict[str, Any] = {}
            ymax = 0.0
            for i, p in enumerate(policies):
                off = (i - (len(policies) - 1) / 2.0) * width
                vals = ipc_by_pol[p]
                bars = ax.bar(x + off, vals, width, label=p)
                colors_by_pol[p] = bars[0].get_facecolor()
                if vals:
                    ymax = max(ymax, max(vals))

            ax.set_xticks(x, bench_ipc, rotation=45, ha="right", fontsize=TICK_FS)
            ax.set_ylabel("IPC", fontsize=LABEL_FS)
            ax.set_xlabel("Benchmark", fontsize=LABEL_FS)
            ax.set_title(f"{group_name}: IPC by Benchmark (grouped by policy)", fontsize=TITLE_FS)
            ax.legend(fontsize=LEGEND_FS)
            ax.tick_params(axis='y', labelsize=TICK_FS)

            labels_by_pol = {
                p: [f"{v:.6f}" for v in ipc_by_pol[p]] for p in policies
            }
            _stack_group_labels(ax, x, ipc_by_pol, labels_by_pol, policies, colors_by_pol, ymax)
            fig.tight_layout()
            fig.savefig(group_dir / "ipc_by_benchmark.png", dpi=320)
            plt.close(fig)

        # ---------- L3 MPKI ----------
        if all_benchmarks and policies:
            benchmarks = all_benchmarks
            mpki_by_pol = series(group_rows, "L3_MPKI", benchmarks, policies)
            bench_mpki, mpki_by_pol = _append_avg_column(benchmarks, mpki_by_pol)

            x = np.arange(len(bench_mpki))
            width = 0.85 / max(1, len(policies))
            fig_w, fig_h = _dynamic_figsize(len(bench_mpki))
            fig, ax = plt.subplots(figsize=(fig_w, fig_h))

            colors_by_pol = {}
            ymax = 0.0
            for i, p in enumerate(policies):
                off = (i - (len(policies) - 1) / 2.0) * width
                vals = mpki_by_pol[p]
                bars = ax.bar(x + off, vals, width, label=p)
                colors_by_pol[p] = bars[0].get_facecolor()
                if vals:
                    ymax = max(ymax, max(vals))

            ax.set_xticks(x, bench_mpki, rotation=45, ha="right", fontsize=TICK_FS)
            ax.set_ylabel("L3 MPKI", fontsize=LABEL_FS)
            ax.set_xlabel("Benchmark", fontsize=LABEL_FS)
            ax.set_title(f"{group_name}: L3 MPKI by Benchmark (grouped by policy)", fontsize=TITLE_FS)
            ax.legend(fontsize=LEGEND_FS)
            ax.tick_params(axis='y', labelsize=TICK_FS)

            labels_by_pol = {
                p: [f"{v:.6f}" for v in mpki_by_pol[p]] for p in policies
            }
            _stack_group_labels(ax, x, mpki_by_pol, labels_by_pol, policies, colors_by_pol, ymax)
            fig.tight_layout()
            fig.savefig(group_dir / "l3_mpki_by_benchmark.png", dpi=320)
            plt.close(fig)

        # ---------- Cycles (billions) ----------
        if all_benchmarks and policies:
            benchmarks = all_benchmarks

            from collections import defaultdict
            raw_by_pol: Dict[str, Dict[str, float]] = defaultdict(dict)
            for r in group_rows:
                raw_by_pol[r["policy"]][r["benchmark"]] = float(r["cycles"])

            cyc_rows = [{**r, "cyclesG": float(r["cycles"]) / 1e9} for r in group_rows]
            cycG_by_pol = series(cyc_rows, "cyclesG", benchmarks, policies)
            bench_cyc, cycG_by_pol = _append_avg_column(benchmarks, cycG_by_pol)

            x = np.arange(len(bench_cyc))
            width = 0.85 / max(1, len(policies))
            fig_w, fig_h = _dynamic_figsize(len(bench_cyc), base_w=26.0, base_h=14.0, per_bench=1.0)
            fig, ax = plt.subplots(figsize=(fig_w, fig_h))

            colors_by_pol = {}
            ymax = 0.0
            for i, p in enumerate(policies):
                off = (i - (len(policies) - 1) / 2.0) * width
                valsG = cycG_by_pol[p]
                bars = ax.bar(x + off, valsG, width, label=p)
                colors_by_pol[p] = bars[0].get_facecolor()
                if valsG:
                    ymax = max(ymax, max(valsG))

            ax.set_xticks(x, bench_cyc, rotation=45, ha="right", fontsize=15)
            ax.set_ylabel("Cycles (billions)", fontsize=18)
            ax.set_xlabel("Benchmark", fontsize=18)
            ax.set_title(f"{group_name}: Cycles by Benchmark (grouped by policy)", fontsize=26)
            ax.legend(fontsize=15)
            ax.tick_params(axis='y', labelsize=15)

            labels_by_pol = {
                p: [
                    (
                        f"{raw_by_pol.get(p, {}).get(b, 0):,}"
                        if b != "AVG"
                        else f"{(sum(raw_by_pol.get(p, {}).get(bb, 0.0) for bb in benchmarks)) / len(benchmarks) / 1e9:.3f}G"
                    )
                    for b in bench_cyc
                ]
                for p in policies
            }
            _stack_group_labels(
                ax, x, cycG_by_pol, labels_by_pol, policies, colors_by_pol,
                ymax, line_frac=0.032, top_pad_frac=0.14, fontsize=13
            )
            fig.tight_layout()
            fig.savefig(group_dir / "cycles_by_benchmark.png", dpi=320)
            plt.close(fig)

            # ----- Winner tallies (still based on "good" subsets) -----
        def _rank_distribution(rows_subset, metric, lower_is_better):
            from collections import defaultdict

            by_bench = defaultdict(list)
            for r in rows_subset:
                by_bench[r["benchmark"]].append((r["policy"], float(r[metric])))

            placement_count = defaultdict(lambda: defaultdict(int))
            # placement_count[policy][rank] = count

            for bench, group in by_bench.items():
                if bench == "AVG":
                    continue

                # sort best → worst depending on metric direction
                group_sorted = sorted(group, key=lambda x: x[1], reverse=not lower_is_better)

                # assign rank positions
                rank = 1
                last_val = None
                same_rank = 1

                for i, (policy, value) in enumerate(group_sorted):
                    if last_val is not None and value != last_val:
                        rank = i+1
                    placement_count[policy][rank] += 1
                    last_val = value

            print(f"\n===== RANK DISTRIBUTION ({metric}) =====")
            for policy in placement_count:
                print(policy, dict(sorted(placement_count[policy].items())))
            print("=======================================\n")


        _rank_distribution(good_ipc, "IPC", False)
        _rank_distribution(good_ipc, "L3_MPKI", True)
        _rank_distribution(good_cyc, "cycles", True)

        print(f"[OK] Plots for {group_name} in: {group_dir}")

    # ----------------- run for each category -----------------
    _plot_group(groups["SPEC_INT"], "SPEC_INT")
    _plot_group(groups["SPEC_FP"],  "SPEC_FP")
    _plot_group(groups["PARSEC"],   "PARSEC")
    _plot_group(groups["OTHER"],    "OTHER")


# ----------------------------- main -----------------------------

def main():
    ap = argparse.ArgumentParser(description="Summarize zsim.out with provenance and plots.")
    ap.add_argument("root", type=str, help="Results root directory (contains policy subdirs)")
    ap.add_argument("--out", type=str, default="results.csv", help="Output CSV path")
    ap.add_argument("--plots", type=str, default=None, help="Directory to write plots (optional)")
    ap.add_argument("--llc-names", nargs="+", default=["l3", "llc"],
                    help="LLC block names to search (default: l3 llc)")
    args = ap.parse_args()

    root = Path(args.root)
    out_path = Path(args.out)
    plots_dir = Path(args.plots) if args.plots else None
    llc_names = args.llc_names

    benchmark_outputs = Path(args.root+"/benchmark_outputs")
    runs = discover_runs(benchmark_outputs)
    if not runs:
        print(f"[WARN] No runs discovered under {root}")

    rows_for_csv: List[Dict[str, Any]] = []
    rows_for_plots: List[Dict[str, Any]] = []

    for policy, bench, zsim_path in runs:
        metrics = parse_zsim_file(zsim_path, llc_names)
        if not metrics:
            continue
        rows_for_csv.append({
            "policy": policy,
            "benchmark": bench,
            "zsim_out": str(zsim_path),
            **metrics
        })
        rows_for_plots.append({
            "policy": policy,
            "benchmark": bench,
            "cycles": metrics["cycles"],
            "instructions": metrics["instructions"],
            "IPC": metrics["IPC"],
            "L3_misses": metrics["L3_misses"],
            "L3_slices": metrics["L3_slices"],
            "L3_MPKI": metrics["L3_MPKI"],
        })

    write_csv(rows_for_csv, out_path)
    maybe_plots(rows_for_plots, plots_dir)

if __name__ == "__main__":
    main()
