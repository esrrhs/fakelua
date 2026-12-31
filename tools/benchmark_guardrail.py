#!/usr/bin/env python3
"""FakeLua vs Native Lua CI benchmark guardrail.

Runs the exact same Lua benchmark suite on native Lua 5.4 and on each FakeLua
backend (INTERP, TCC, GCC, LLVM) back-to-back on the same host, computes
speedup = lua_median_ms / flua_median_ms, and enforces the red-line ratios
declared in benchmark/guardrail_thresholds.json.

Optional same-runner A/B regression guardrail (pull requests):
  With --baseline-flua <base flua>, every (case, backend) is additionally
  measured on the PR base build and the head build back-to-back on the same
  runner, and ab_ratio = base_median_ms / head_median_ms is checked against
  the "ab_guardrails" thresholds (1.00x = identical, < 1.00x = head slower
  than base). Because both builds run on the same CPU, this check is immune
  to cross-cloud runner microarchitecture variance.

Anti-flakiness design:
  1. Same-host ratio (lua_ms / flua_ms, base_ms / head_ms) cancels out CI
     runner CPU speed variance.
  2. CPU time (os.clock()) avoids false positives from OS scheduler preemption.
  3. Warmup + median of N iterations filters single-sample spikes.
  4. Targeted retry: any (case, backend) that misses its red-line on pass 1 is
     re-measured back-to-back with its reference (native Lua, or the base
     build for A/B) before declaring failure.

Runner diagnostics (CPU model, cores, caches, OS, g++ version) are printed to
the log and embedded in the Markdown summary and JSON report so each run can
be attributed to its runner hardware.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import platform
import re
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Dict, List, Optional, Tuple

SAMPLE_RE = re.compile(r"^BENCH_SAMPLE\s+(\S+)\s+(\d+)\s+([0-9]+(?:\.[0-9]+)?)\s+(\S+)\s*$")

DEFAULT_AB_MIN_CASE_RATIO = 0.75
DEFAULT_AB_MIN_GEOMEAN_RATIO = 0.88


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


def ratio(numer: float, denom: float) -> float:
    return numer / denom if denom > 0 else float("inf")


def flua_command(binary: Path, suite_path: Path, jit_type: int) -> List[str]:
    return [str(binary), str(suite_path), "--once", f"--jit_type={jit_type}"]


def _run_text(cmd: List[str]) -> str:
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
    except (OSError, subprocess.SubprocessError):
        return ""
    return proc.stdout if proc.returncode == 0 else ""


def _parse_lscpu(text: str) -> Dict[str, str]:
    fields: Dict[str, str] = {}
    for line in text.splitlines():
        if ":" not in line:
            continue
        key, value = line.split(":", 1)
        fields[key.strip()] = value.strip()
    return fields


def _proc_cpuinfo_model() -> str:
    try:
        text = Path("/proc/cpuinfo").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""
    for line in text.splitlines():
        if line.lower().startswith(("model name", "cpu model", "hardware")) and ":" in line:
            return line.split(":", 1)[1].strip()
    return ""


def _os_description() -> str:
    try:
        pretty = platform.freedesktop_os_release().get("PRETTY_NAME")
        if pretty:
            return f"{pretty} ({platform.machine()})"
    except (OSError, AttributeError):
        pass
    return f"{platform.system()} {platform.release()} ({platform.machine()})"


def environment_summary_line(env: Dict[str, object]) -> str:
    cpu = f"CPU: {env.get('cpu_model', 'unknown')}"
    if env.get("cpu_vendor"):
        cpu += f" ({env['cpu_vendor']})"
    parts = [cpu]
    cores = f"logical CPUs: {env.get('logical_cpus', 'unknown')}"
    if env.get("cores_per_socket"):
        cores += f", cores/socket: {env['cores_per_socket']}"
    parts.append(cores)
    caches = env.get("caches") or {}
    if isinstance(caches, dict) and caches:
        parts.append("cache: " + ", ".join(f"{k} {v}" for k, v in caches.items()))
    parts.append(f"OS: {env.get('os', 'unknown')}")
    if env.get("gxx_version"):
        parts.append(str(env["gxx_version"]))
    return " | ".join(parts)


def collect_environment() -> Dict[str, object]:
    """Collect runner CPU / OS / compiler diagnostics (best effort)."""
    lscpu_text = _run_text(["lscpu"])
    fields = _parse_lscpu(lscpu_text)

    caches: Dict[str, str] = {}
    for key in ("L1d cache", "L1i cache", "L2 cache", "L3 cache"):
        if key in fields:
            caches[key.split()[0]] = fields[key]

    gxx = _run_text(["g++", "--version"]).splitlines()
    gcc = _run_text(["gcc", "--version"]).splitlines()

    env: Dict[str, object] = {
        "cpu_model": fields.get("Model name") or _proc_cpuinfo_model() or platform.processor() or "unknown",
        "cpu_vendor": fields.get("Vendor ID", ""),
        "logical_cpus": fields.get("CPU(s)") or str(os.cpu_count() or "unknown"),
        "cores_per_socket": fields.get("Core(s) per socket", ""),
        "sockets": fields.get("Socket(s)", ""),
        "threads_per_core": fields.get("Thread(s) per core", ""),
        "caches": caches,
        "os": _os_description(),
        "kernel": platform.release(),
        "gxx_version": gxx[0].strip() if gxx else "",
        "gcc_version": gcc[0].strip() if gcc else "",
        "python_version": platform.python_version(),
    }
    for var, key in (("RUNNER_OS", "runner_os"), ("ImageOS", "runner_image")):
        if os.environ.get(var):
            env[key] = os.environ[var]
    env["summary"] = environment_summary_line(env)
    env["lscpu"] = lscpu_text.strip()
    return env


def print_environment(env: Dict[str, object]) -> None:
    print("=" * 88)
    print("Runner hardware / compiler diagnostics")
    print("=" * 88)
    print(env["summary"])
    lscpu_text = str(env.get("lscpu") or "")
    if lscpu_text:
        print("--- lscpu ---")
        print(lscpu_text)
    print("=" * 88, flush=True)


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


def format_ab_markdown_table(
    cases: List[str],
    backends: List[str],
    backend_cfg: Dict[str, dict],
    ab_results: Dict[str, Dict[str, dict]],
    ab_geomean: Dict[str, dict],
    baseline_label: str,
    min_case_ratio: float,
    min_geomean_ratio: float,
) -> str:
    lines: List[str] = []
    lines.append(f"## Same-runner A/B Regression Guardrail (head vs {baseline_label})")
    lines.append("")
    lines.append(
        f"Metric: **ab_ratio = {baseline_label} median CPU ms / head median CPU ms** "
        "(`1.00x` = identical; `< 1.00x` = head slower than base; `> 1.00x` = head faster than base). "
        f"Red-lines: per case >= {min_case_ratio:.2f}x, per-backend geomean >= {min_geomean_ratio:.2f}x."
    )
    lines.append("")

    for b in backends:
        label = backend_cfg[b]["label"]
        gm = ab_geomean[b]
        gm_status = "PASS" if gm["passed"] else "FAIL"
        lines.append(
            f"### {label} (`--jit_type={backend_cfg[b]['jit_type']}`) — A/B Geomean: **{gm['ab_ratio']:.2f}x** "
            f"(red-line >= {gm['min_ratio']:.2f}x) [{gm_status}]"
        )
        lines.append("")
        lines.append(f"| Benchmark | {baseline_label} (ms) | head (ms) | A/B ratio | Red-line | Status |")
        lines.append("|---|---:|---:|---:|---:|:---:|")
        for c in cases:
            r = ab_results[b][c]
            status = "PASS" if r["passed"] else "FAIL"
            if r["retried"]:
                status += " (retried)"
            lines.append(
                f"| `{c}` | {r['base_ms']:.2f} | {r['head_ms']:.2f} | "
                f"{r['ab_ratio']:.2f}x | >= {r['min_ratio']:.2f}x | {status} |"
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


def print_ab_console_summary(
    cases: List[str],
    backends: List[str],
    backend_cfg: Dict[str, dict],
    ab_results: Dict[str, Dict[str, dict]],
    ab_geomean: Dict[str, dict],
    baseline_label: str,
) -> None:
    print("=" * 88)
    print(f"Same-runner A/B Regression Guardrail (ab_ratio = {baseline_label}_ms / head_ms)")
    print("=" * 88)
    for b in backends:
        label = backend_cfg[b]["label"]
        gm = ab_geomean[b]
        gm_tag = "PASS" if gm["passed"] else "FAIL"
        print(f"\n[{label}] --jit_type={backend_cfg[b]['jit_type']}")
        print(f"{'Case':<14} {'Base(ms)':>9} {'Head(ms)':>10} {'A/B':>9} {'RedLine':>9}  {'Status'}")
        print("-" * 68)
        for c in cases:
            r = ab_results[b][c]
            tag = "PASS" if r["passed"] else "FAIL"
            if r["retried"]:
                tag += " (retried)"
            print(
                f"{c:<14} {r['base_ms']:9.2f} {r['head_ms']:10.2f} "
                f"{r['ab_ratio']:8.2f}x {r['min_ratio']:8.2f}x  {tag}"
            )
        print("-" * 68)
        print(
            f"{'GEOMEAN':<14} {'':>9} {'':>10} "
            f"{gm['ab_ratio']:8.2f}x {gm['min_ratio']:8.2f}x  {gm_tag}"
        )
    print("")


def run_ab_guardrail(
    cases: List[str],
    backends: List[str],
    backend_cfg: Dict[str, dict],
    head_bin: Path,
    base_bin: Path,
    suite_path: Path,
    warmup: int,
    iters: int,
    retries: int,
    min_case_ratio: float,
    min_geomean_ratio: float,
    baseline_label: str,
) -> Tuple[Dict[str, Dict[str, dict]], Dict[str, dict], List[str]]:
    """Run base and head builds back-to-back per backend and evaluate A/B ratios."""
    ab_results: Dict[str, Dict[str, dict]] = {}
    ab_failures: List[str] = []

    def measure_pair(head_cmd: List[str], base_cmd: List[str], case: str, head_first: bool, b: str) -> Tuple[float, float]:
        got: Dict[str, Dict[str, List[float]]] = {}
        order = [("head", head_cmd), ("base", base_cmd)] if head_first else [("base", base_cmd), ("head", head_cmd)]
        for name, cmd in order:
            samples = run_engine(cmd, case, warmup, iters)
            for c in ([case] if case != "all" else cases):
                if c not in samples or len(samples[c]) < iters:
                    raise RuntimeError(f"Missing FakeLua {name} ({b}) samples for case '{c}'")
            got[name] = samples
        return got["head"], got["base"]  # type: ignore[return-value]

    for idx, b in enumerate(backends):
        jt = backend_cfg[b]["jit_type"]
        label = backend_cfg[b]["label"]
        head_cmd = flua_command(head_bin, suite_path, jt)
        base_cmd = flua_command(base_bin, suite_path, jt)
        # Alternate which build runs first per backend to balance ordering effects.
        head_first = idx % 2 == 0
        print(
            f"Running A/B pair FakeLua {label} (--jit_type={jt}): head vs {baseline_label} ...",
            flush=True,
        )
        head_samples, base_samples = measure_pair(head_cmd, base_cmd, "all", head_first, b)

        ab_results[b] = {}
        for c in cases:
            head_ms = statistics.median(head_samples[c])
            base_ms = statistics.median(base_samples[c])
            ab_ratio = ratio(base_ms, head_ms)
            passed = ab_ratio >= min_case_ratio
            retried = False

            attempts = 0
            while not passed and attempts < retries:
                attempts += 1
                retried = True
                print(
                    f"  [A/B retry {attempts}/{retries}] {label}/{c} measured {ab_ratio:.2f}x "
                    f"< {min_case_ratio:.2f}x; re-running head paired with {baseline_label} ...",
                    flush=True,
                )
                rh, rb = measure_pair(head_cmd, base_cmd, c, head_first, b)
                head_ms = statistics.median(rh[c])
                base_ms = statistics.median(rb[c])
                ab_ratio = ratio(base_ms, head_ms)
                passed = ab_ratio >= min_case_ratio

            ab_results[b][c] = {
                "base_ms": base_ms,
                "head_ms": head_ms,
                "ab_ratio": ab_ratio,
                "min_ratio": min_case_ratio,
                "passed": passed,
                "retried": retried,
            }
            if not passed:
                ab_failures.append(
                    f"A/B {label}/{c}: {ab_ratio:.2f}x < red-line {min_case_ratio:.2f}x "
                    f"({baseline_label}={base_ms:.2f}ms, head={head_ms:.2f}ms)"
                )

    ab_geomean: Dict[str, dict] = {}
    for b in backends:
        label = backend_cfg[b]["label"]
        gm_val = geometric_mean([ab_results[b][c]["ab_ratio"] for c in cases])
        gm_passed = gm_val >= min_geomean_ratio
        ab_geomean[b] = {
            "ab_ratio": gm_val,
            "min_ratio": min_geomean_ratio,
            "passed": gm_passed,
        }
        if not gm_passed:
            ab_failures.append(f"A/B {label}/GEOMEAN: {gm_val:.2f}x < red-line {min_geomean_ratio:.2f}x")

    return ab_results, ab_geomean, ab_failures


def main() -> int:
    parser = argparse.ArgumentParser(description="Run FakeLua vs Native Lua benchmark guardrails.")
    parser.add_argument("--flua", required=True, help="Path to Release flua executable (head)")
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
    parser.add_argument(
        "--baseline-flua",
        default="",
        help="Optional path to the PR base Release flua; enables the same-runner A/B regression guardrail",
    )
    parser.add_argument("--baseline-label", default="base", help="Label for the baseline build in reports (default: base)")
    args = parser.parse_args()

    flua_bin = Path(args.flua).resolve()
    suite_path = Path(args.suite).resolve()
    config_path = Path(args.config).resolve()
    baseline_bin: Optional[Path] = Path(args.baseline_flua).resolve() if args.baseline_flua else None
    baseline_label = args.baseline_label or "base"

    if not flua_bin.is_file():
        print(f"ERROR: flua binary not found: {flua_bin}", file=sys.stderr)
        return 2
    if baseline_bin is not None and not baseline_bin.is_file():
        print(f"ERROR: baseline flua binary not found: {baseline_bin}", file=sys.stderr)
        return 2
    if not suite_path.is_file():
        print(f"ERROR: suite not found: {suite_path}", file=sys.stderr)
        return 2

    env_info = collect_environment()
    print_environment(env_info)

    cfg = json.loads(config_path.read_text(encoding="utf-8"))
    backend_cfg: Dict[str, dict] = cfg["backends"]
    case_cfg: Dict[str, dict] = cfg["cases"]
    cases = list(case_cfg.keys())
    ab_cfg: Dict[str, object] = cfg.get("ab_guardrails", {}) or {}
    ab_min_case = float(ab_cfg.get("min_case_ratio", DEFAULT_AB_MIN_CASE_RATIO))  # type: ignore[arg-type]
    ab_min_geomean = float(ab_cfg.get("min_geomean_ratio", DEFAULT_AB_MIN_GEOMEAN_RATIO))  # type: ignore[arg-type]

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
            flua_cmd = flua_command(flua_bin, suite_path, jt)
            flua_samples = run_engine(flua_cmd, "all", args.warmup, args.iters)

            results[b] = {}
            for c in cases:
                if c not in flua_samples or len(flua_samples[c]) < args.iters:
                    raise RuntimeError(f"Missing FakeLua ({b}) samples for case '{c}'")

                lua_ms = lua_medians[c]
                flua_ms = statistics.median(flua_samples[c])
                min_sp = float(case_cfg[c]["min_speedup"][b])
                speedup = ratio(lua_ms, flua_ms)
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
                    speedup = ratio(lua_ms, flua_ms)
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

        ab_results: Dict[str, Dict[str, dict]] = {}
        ab_geomean: Dict[str, dict] = {}
        ab_failures: List[str] = []
        if baseline_bin is not None:
            ab_results, ab_geomean, ab_failures = run_ab_guardrail(
                cases,
                backends,
                backend_cfg,
                flua_bin,
                baseline_bin,
                suite_path,
                args.warmup,
                args.iters,
                args.retries,
                ab_min_case,
                ab_min_geomean,
                baseline_label,
            )

    print(f"Environment: {env_info['summary']}")
    print_console_summary(cases, backends, backend_cfg, results, geomean_results)
    if baseline_bin is not None:
        print_ab_console_summary(cases, backends, backend_cfg, ab_results, ab_geomean, baseline_label)

    md_parts = [
        f"**Environment:** {env_info['summary']}",
        "",
        format_markdown_table(cases, backends, backend_cfg, results, geomean_results),
    ]
    if baseline_bin is not None:
        md_parts.append(
            format_ab_markdown_table(
                cases, backends, backend_cfg, ab_results, ab_geomean, baseline_label, ab_min_case, ab_min_geomean
            )
        )
    all_failures = failures + ab_failures
    if all_failures:
        md_parts.append("### Failures\n")
        md_parts.extend(f"- {f}" for f in all_failures)
        md_parts.append("")
    md_summary = "\n".join(md_parts)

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
        payload: Dict[str, object] = {
            "metric": "speedup_vs_lua",
            "environment": env_info,
            "warmup": args.warmup,
            "iters": args.iters,
            "retries": args.retries,
            "cases": cases,
            "backends": backends,
            "results": results,
            "geomean": geomean_results,
            "vs_lua_failures": failures,
            "ab_enabled": baseline_bin is not None,
            "failures": all_failures,
            "passed": len(all_failures) == 0,
        }
        if baseline_bin is not None:
            payload["ab"] = {
                "metric": "ab_ratio_base_over_head",
                "baseline_label": baseline_label,
                "baseline_flua": str(baseline_bin),
                "head_flua": str(flua_bin),
                "min_case_ratio": ab_min_case,
                "min_geomean_ratio": ab_min_geomean,
                "results": ab_results,
                "geomean": ab_geomean,
                "failures": ab_failures,
                "passed": len(ab_failures) == 0,
            }
        json_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    if all_failures:
        print("BENCHMARK GUARDRAIL FAILED:", file=sys.stderr)
        for f in all_failures:
            print(f"  - {f}", file=sys.stderr)
        return 0 if args.no_fail else 1

    print("ALL BENCHMARK GUARDRAILS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
