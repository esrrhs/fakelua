#!/usr/bin/env python3
"""FakeLua vs Native Lua CI benchmark guardrail.

Runs the exact same Lua benchmark suite on native Lua 5.4 and on each FakeLua
backend (INTERP, TCC, GCC, LLVM) back-to-back on the same host, computes
speedup = lua_median_ms / flua_median_ms, and enforces the red-line ratios
declared in benchmark/guardrail_thresholds.json.

Anti-flakiness design:
  1. Same-host ratio (lua_ms / flua_ms) cancels out CI runner CPU speed variance.
  2. CPU time (os.clock()) avoids false positives from OS scheduler preemption.
  3. Warmup + median of N iterations filters single-sample spikes.
  4. Targeted retry: any (case, backend) that misses its red-line on pass 1 is
     re-measured back-to-back with native Lua before declaring failure.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import re
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Dict, List

SAMPLE_RE = re.compile(r"^BENCH_SAMPLE\s+(\S+)\s+(\d+)\s+([0-9]+(?:\.[0-9]+)?)\s+(\S+)\s*$")


def build_lua_wrapper(suite_path: Path, tmp_dir: Path) -> Path:
    """Create a standard Lua 5.4 runnable copy of guardrail_suite.lua."""
    lines = suite_path.read_text(encoding="utf-8").splitlines(keepends=True)
    if lines and lines[0].strip() == 'package "main"':
        lines = lines[1:]
    out = tmp_dir / "guardrail_suite_native_lua.lua"
    out.write_text("".join(lines) + "\ninit()\nfini()\n", encoding="utf-8")
    return out


def run_engine(
    cmd: List[str],
    case: str,
    warmup: int,
    iters: int,
    timeout_s: int = 300,
) -> Dict[str, List[float]]:
    env = os.environ.copy()
    env["BENCH_CASE"] = case
    env["BENCH_WARMUP"] = str(warmup)
    env["BENCH_ITERS"] = str(iters)

    proc = subprocess.run(
        cmd,
        env=env,
        capture_output=True,
        text=True,
        timeout=timeout_s,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Command failed (exit {proc.returncode}): {' '.join(cmd)}\n"
            f"--- stdout ---\n{proc.stdout}\n--- stderr ---\n{proc.stderr}"
        )

    samples: Dict[str, List[float]] = {}
    for line in proc.stdout.splitlines():
        m = SAMPLE_RE.match(line.strip())
        if m:
            name, _iter, ms_str, _res = m.groups()
            samples.setdefault(name, []).append(float(ms_str))
    return samples


def geometric_mean(values: List[float]) -> float:
    return math.exp(sum(math.log(v) for v in values) / len(values))


def format_markdown_table(
    cases: List[str],
    backends: List[str],
    backend_cfg: Dict[str, dict],
    results: Dict[str, Dict[str, dict]],
    geomean_results: Dict[str, dict],
) -> str:
    lines: List[str] = []
    lines.append("## FakeLua vs Native Lua Benchmark Guardrail")
    lines.append("")
    lines.append("Metric: **speedup = native Lua median CPU ms / FakeLua median CPU ms** (higher is better; `> 1.00x` means faster than native Lua).")
    lines.append("")

    for b in backends:
        label = backend_cfg[b]["label"]
        gm = geomean_results[b]
        gm_status = "PASS" if gm["passed"] else "FAIL"
        lines.append(f"### {label} (`--jit_type={backend_cfg[b]['jit_type']}`) — Geomean: **{gm['speedup']:.2f}x** (red-line >= {gm['min_speedup']:.2f}x) [{gm_status}]")
        lines.append("")
        lines.append("| Benchmark | Lua (ms) | FakeLua (ms) | Speedup | Red-line | Status |")
        lines.append("|---|---:|---:|---:|---:|:---:|")
        for c in cases:
            r = results[b][c]
            status = "PASS" if r["passed"] else "FAIL"
            if r["retried"]:
                status += " (retried)"
            lines.append(
                f"| `{c}` | {r['lua_ms']:.2f} | {r['flua_ms']:.2f} | "
                f"{r['speedup']:.2f}x | >= {r['min_speedup']:.2f}x | {status} |"
            )
        lines.append("")
    return "\n".join(lines)


def print_console_summary(
    cases: List[str],
    backends: List[str],
    backend_cfg: Dict[str, dict],
    results: Dict[str, Dict[str, dict]],
    geomean_results: Dict[str, dict],
) -> None:
    print("=" * 88)
    print("FakeLua vs Native Lua Benchmark Guardrail (speedup = lua_ms / flua_ms)")
    print("=" * 88)
    for b in backends:
        label = backend_cfg[b]["label"]
        gm = geomean_results[b]
        gm_tag = "PASS" if gm["passed"] else "FAIL"
        print(f"\n[{label}] --jit_type={backend_cfg[b]['jit_type']}")
        print(f"{'Case':<14} {'Lua(ms)':>9} {'FLua(ms)':>10} {'Speedup':>9} {'RedLine':>9}  {'Status'}")
        print("-" * 68)
        for c in cases:
            r = results[b][c]
            tag = "PASS" if r["passed"] else "FAIL"
            if r["retried"]:
                tag += " (retried)"
            print(
                f"{c:<14} {r['lua_ms']:9.2f} {r['flua_ms']:10.2f} "
                f"{r['speedup']:8.2f}x {r['min_speedup']:8.2f}x  {tag}"
            )
        print("-" * 68)
        print(
            f"{'GEOMEAN':<14} {'':>9} {'':>10} "
            f"{gm['speedup']:8.2f}x {gm['min_speedup']:8.2f}x  {gm_tag}"
        )
    print("")


def main() -> int:
    parser = argparse.ArgumentParser(description="Run FakeLua vs Native Lua benchmark guardrails.")
    parser.add_argument("--flua", required=True, help="Path to Release flua executable")
    parser.add_argument("--lua", default="lua", help="Path to native Lua 5.4 executable (default: lua)")
    parser.add_argument("--suite", default="benchmark/guardrail_suite.lua", help="Path to guardrail_suite.lua")
    parser.add_argument("--config", default="benchmark/guardrail_thresholds.json", help="Path to guardrail_thresholds.json")
    parser.add_argument("--warmup", type=int, default=1, help="Warmup iterations per benchmark")
    parser.add_argument("--iters", type=int, default=5, help="Measured iterations per benchmark")
    parser.add_argument("--retries", type=int, default=1, help="Targeted retry count on a red-line miss")
    parser.add_argument("--backends", default="", help="Comma-separated subset of backends (default: all)")
    parser.add_argument("--json-out", default="", help="Optional path to write full JSON results")
    parser.add_argument("--summary-out", default="", help="Optional path to write Markdown summary")
    parser.add_argument("--no-fail", action="store_true", help="Report results without exiting non-zero")
    args = parser.parse_args()

    flua_bin = Path(args.flua).resolve()
    suite_path = Path(args.suite).resolve()
    config_path = Path(args.config).resolve()

    if not flua_bin.is_file():
        print(f"ERROR: flua binary not found: {flua_bin}", file=sys.stderr)
        return 2
    if not suite_path.is_file():
        print(f"ERROR: suite not found: {suite_path}", file=sys.stderr)
        return 2

    cfg = json.loads(config_path.read_text(encoding="utf-8"))
    backend_cfg: Dict[str, dict] = cfg["backends"]
    case_cfg: Dict[str, dict] = cfg["cases"]
    cases = list(case_cfg.keys())

    if args.backends:
        backends = [b.strip() for b in args.backends.split(",") if b.strip()]
        for b in backends:
            if b not in backend_cfg:
                print(f"ERROR: unknown backend '{b}'", file=sys.stderr)
                return 2
    else:
        backends = list(backend_cfg.keys())

    with tempfile.TemporaryDirectory(prefix="fakelua-bench-") as tmp:
        lua_wrapper = build_lua_wrapper(suite_path, Path(tmp))

        print(f"Running native Lua baseline ({args.lua}) ...", flush=True)
        lua_samples = run_engine([args.lua, str(lua_wrapper)], "all", args.warmup, args.iters)
        for c in cases:
            if c not in lua_samples or len(lua_samples[c]) < args.iters:
                raise RuntimeError(f"Missing native Lua samples for case '{c}'")

        lua_medians = {c: statistics.median(lua_samples[c]) for c in cases}

        results: Dict[str, Dict[str, dict]] = {}
        failures: List[str] = []

        for b in backends:
            jt = backend_cfg[b]["jit_type"]
            label = backend_cfg[b]["label"]
            print(f"Running FakeLua {label} (--jit_type={jt}) ...", flush=True)
            flua_cmd = [str(flua_bin), str(suite_path), "--once", f"--jit_type={jt}"]
            flua_samples = run_engine(flua_cmd, "all", args.warmup, args.iters)

            results[b] = {}
            for c in cases:
                if c not in flua_samples or len(flua_samples[c]) < args.iters:
                    raise RuntimeError(f"Missing FakeLua ({b}) samples for case '{c}'")

                lua_ms = lua_medians[c]
                flua_ms = statistics.median(flua_samples[c])
                min_sp = float(case_cfg[c]["min_speedup"][b])
                speedup = lua_ms / flua_ms if flua_ms > 0 else float("inf")
                passed = speedup >= min_sp
                retried = False

                attempts = 0
                while not passed and attempts < args.retries:
                    attempts += 1
                    retried = True
                    print(
                        f"  [retry {attempts}/{args.retries}] {label}/{c} measured {speedup:.2f}x "
                        f"< {min_sp:.2f}x; re-running paired with native Lua ...",
                        flush=True,
                    )
                    retry_lua = run_engine([args.lua, str(lua_wrapper)], c, args.warmup, args.iters)
                    retry_flua = run_engine(flua_cmd, c, args.warmup, args.iters)
                    lua_ms = statistics.median(retry_lua[c])
                    flua_ms = statistics.median(retry_flua[c])
                    speedup = lua_ms / flua_ms if flua_ms > 0 else float("inf")
                    passed = speedup >= min_sp

                results[b][c] = {
                    "lua_ms": lua_ms,
                    "flua_ms": flua_ms,
                    "speedup": speedup,
                    "min_speedup": min_sp,
                    "passed": passed,
                    "retried": retried,
                }
                if not passed:
                    failures.append(
                        f"{label}/{c}: {speedup:.2f}x < red-line {min_sp:.2f}x "
                        f"(lua={lua_ms:.2f}ms, flua={flua_ms:.2f}ms)"
                    )

        geomean_results: Dict[str, dict] = {}
        for b in backends:
            label = backend_cfg[b]["label"]
            gm_val = geometric_mean([results[b][c]["speedup"] for c in cases])
            min_gm = float(backend_cfg[b]["min_geomean"])
            gm_passed = gm_val >= min_gm
            geomean_results[b] = {
                "speedup": gm_val,
                "min_speedup": min_gm,
                "passed": gm_passed,
            }
            if not gm_passed:
                failures.append(f"{label}/GEOMEAN: {gm_val:.2f}x < red-line {min_gm:.2f}x")

    print_console_summary(cases, backends, backend_cfg, results, geomean_results)

    md_summary = format_markdown_table(cases, backends, backend_cfg, results, geomean_results)
    if args.summary_out:
        out_path = Path(args.summary_out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(md_summary + "\n", encoding="utf-8")

    gh_summary = os.environ.get("GITHUB_STEP_SUMMARY", "")
    if gh_summary:
        with open(gh_summary, "a", encoding="utf-8") as fh:
            fh.write(md_summary + "\n")

    if args.json_out:
        json_path = Path(args.json_out)
        json_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "metric": "speedup_vs_lua",
            "warmup": args.warmup,
            "iters": args.iters,
            "retries": args.retries,
            "cases": cases,
            "backends": backends,
            "results": results,
            "geomean": geomean_results,
            "failures": failures,
            "passed": len(failures) == 0,
        }
        json_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    if failures:
        print("BENCHMARK GUARDRAIL FAILED:", file=sys.stderr)
        for f in failures:
            print(f"  - {f}", file=sys.stderr)
        return 0 if args.no_fail else 1

    print("ALL BENCHMARK GUARDRAILS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
