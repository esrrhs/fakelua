#!/usr/bin/env python3
"""
Phase 4 Full Corpus Parity Harness for fakecc_port/build/flua vs C++ build/bin/flua (--jit_type=1).
Copies test/lua/ into /tmp/flcc_corpus_<pid> (never mutates test/lua/) and cleans up on exit.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
CPP_FLUA = os.path.join(REPO_ROOT, "build", "bin", "flua")
PORT_FLUA = os.path.join(REPO_ROOT, "fakecc_port", "build", "flua")
TEST_LUA_DIR = os.path.join(REPO_ROOT, "test", "lua")

TOP_FN_RE = re.compile(r"(?m)^function\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*\)")
PKG_RE = re.compile(r'(?m)^\s*package\s*(?:\(\s*["\']([^"\']+)["\']\s*\)|["\']([^"\']+)["\'])')
INIT_RE = re.compile(r"(?m)^function\s+init\s*\(\s*\)")

# Directories whose tests rely on C++ gtest host fixtures / live external daemons
CPP_HOST_ONLY_DIRS = {"native"}
CPP_HOST_ONLY_FILES = {
    "http/test_http_chunked_framing.lua",
    "http/test_http_live_wrapper_factory.lua",
    "net/test_net_live_wrapper_factory.lua",
    "redis/test_redis_live_wrapper_factory.lua",
}


def build_wrapper(rel_path: str, src: str, work_dir: str, idx: int):
    top_dir = rel_path.split(os.sep)[0] if os.sep in rel_path else "(root)"
    out_file = os.path.join(work_dir, f"t_{idx:04d}.lua")

    if top_dir == "syntax":
        wrapped = src
        if not PKG_RE.search(src):
            wrapped = 'package "main"\nfunction __syn_test()\n' + src + '\nend\nfunction init() return 0 end\nfunction fini() return 0 end\n'
        with open(out_file, "w", encoding="utf-8", errors="replace") as f:
            f.write(wrapped)
        return out_file, "syntax", []

    pkg_m = PKG_RE.search(src)
    pkg_name = (pkg_m.group(1) or pkg_m.group(2)) if pkg_m else None

    if pkg_name == "main" and INIT_RE.search(src):
        with open(out_file, "w", encoding="utf-8", errors="replace") as f:
            f.write(src)
        return out_file, "standalone_main", []

    if pkg_name is not None and pkg_name != "main":
        with open(out_file, "w", encoding="utf-8", errors="replace") as f:
            f.write(src)
        return out_file, "non_main_pkg", []

    fns = [
        fn for fn in TOP_FN_RE.findall(src)
        if fn not in ("init", "update", "fini")
    ]
    seen = set()
    uniq_fns = []
    for fn in fns:
        if fn not in seen:
            seen.add(fn)
            uniq_fns.append(fn)

    parts = []
    if pkg_name is None:
        parts.append('package "main"\n')
    parts.append(src)
    parts.append("\n\nlocal function __flcc_fmt(v)\n")
    parts.append("    local t = type(v)\n")
    parts.append('    if t == "table" then return "<table>" end\n')
    parts.append('    if t == "function" then return "<function>" end\n')
    parts.append('    if t == "userdata" then return "<userdata>" end\n')
    parts.append("    return tostring(v)\n")
    parts.append("end\n")
    parts.append("function init()\n")
    for fn in uniq_fns:
        parts.append(f'    local __ok, __r1, __r2, __r3 = pcall({fn})\n')
        parts.append('    if __ok then\n')
        parts.append(f'        print("{fn}", "OK", __flcc_fmt(__r1), __flcc_fmt(__r2), __flcc_fmt(__r3))\n')
        parts.append('    else\n')
        parts.append(f'        print("{fn}", "ERR")\n')
        parts.append('    end\n')
    parts.append("    return 0\n")
    parts.append("end\n")
    parts.append("function fini() return 0 end\n")

    with open(out_file, "w", encoding="utf-8", errors="replace") as f:
        f.write("".join(parts))
    mode = "fn_harness" if uniq_fns else "compile_only"
    return out_file, mode, uniq_fns


def run_bin(binary: str, script_path: str, cwd: str, timeout: float, jit_type: int = 1):
    try:
        p = subprocess.run(
            [binary, script_path, "--once", f"--jit_type={jit_type}"],
            cwd=cwd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
        )
        return p.returncode, p.stdout.decode("utf-8", errors="replace"), p.stderr.decode("utf-8", errors="replace")
    except subprocess.TimeoutExpired:
        return -999, "", "TIMEOUT"


def classify_error(err: str, out: str, rc: int) -> str:
    if rc == -999:
        return "TIMEOUT"
    combined = (err + "\n" + out).strip()
    for line in combined.splitlines():
        s = line.strip()
        if not s:
            continue
        s = re.sub(r"/tmp/flcc_corpus_[^:\s]+", "<tmp>", s)
        s = re.sub(r"line \d+", "line N", s)
        s = re.sub(r":\d+:\d+:", ":L:C:", s)
        s = re.sub(r":\d+:", ":L:", s)
        if len(s) > 120:
            s = s[:120]
        return s
    return f"exit_code={rc}"


def test_one(item):
    idx, rel_path, full_src_path, work_dir, timeout = item
    top_dir = rel_path.split(os.sep)[0] if os.sep in rel_path else "(root)"

    if top_dir in CPP_HOST_ONLY_DIRS or rel_path in CPP_HOST_ONLY_FILES:
        return (rel_path, top_dir, "skip_cpp_only", "C++ gtest multi-backend/host fixture", "")

    with open(full_src_path, "r", encoding="utf-8", errors="replace") as f:
        src = f.read()

    wrapped_path, mode, fns = build_wrapper(rel_path, src, work_dir, idx)
    if mode == "non_main_pkg":
        return (rel_path, top_dir, "skip_cpp_only", "non-main package module fixture", "")

    run_cwd = os.path.join(work_dir, f"cwd_{idx:04d}")
    os.makedirs(run_cwd, exist_ok=True)

    c_rc, c_out, c_err = run_bin(CPP_FLUA, wrapped_path, run_cwd, timeout)

    if mode == "syntax":
        if c_rc != 0 and "SemanticAnalysis" in c_err:
            return (rel_path, top_dir, "skip_cpp_only", "parser-only syntax fixture (fails C++ SemanticAnalysis)", "")
        p_rc, p_out, p_err = run_bin(PORT_FLUA, wrapped_path, run_cwd, timeout)
        if (c_rc != 0) == (p_rc != 0):
            return (rel_path, top_dir, "pass", "syntax_parity", "")
        return (rel_path, top_dir, "fail", f"syntax mismatch: cpp_rc={c_rc} port_rc={p_rc}", classify_error(p_err, p_out, p_rc))

    if c_rc != 0:
        return (rel_path, top_dir, "skip_cpp_only", f"cpp_rc={c_rc}: {classify_error(c_err, c_out, c_rc)}", "")

    p_rc, p_out, p_err = run_bin(PORT_FLUA, wrapped_path, run_cwd, timeout)

    if p_rc != 0:
        return (rel_path, top_dir, "fail", f"port_rc={p_rc}: {classify_error(p_err, p_out, p_rc)}", p_err[:300])

    if p_out != c_out:
        c_lines = c_out.splitlines()
        p_lines = p_out.splitlines()
        diff_msg = f"output mismatch (cpp {len(c_lines)}L vs port {len(p_lines)}L)"
        for li in range(max(len(c_lines), len(p_lines))):
            cl = c_lines[li] if li < len(c_lines) else "<EOF>"
            pl = p_lines[li] if li < len(p_lines) else "<EOF>"
            if cl != pl:
                diff_msg = f"mismatch L{li+1}: cpp={cl[:80]!r} vs port={pl[:80]!r}"
                break
        return (rel_path, top_dir, "fail", diff_msg, "")

    return (rel_path, top_dir, "pass", mode, "")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--workers", type=int, default=8)
    ap.add_argument("--timeout", type=float, default=8.0)
    ap.add_argument("--jit-type", type=int, default=1, help="1=GCC JIT, 2=Interpreter")
    ap.add_argument("--filter", type=str, default="", help="only run paths containing substring")
    ap.add_argument("--show-failures", type=int, default=30)
    args = ap.parse_args()

    if not os.path.isfile(CPP_FLUA):
        print(f"error: C++ flua not found at {CPP_FLUA}", file=sys.stderr)
        return 2
    if not os.path.isfile(PORT_FLUA):
        print(f"error: port flua not found at {PORT_FLUA}", file=sys.stderr)
        return 2

    all_files = []
    for dp, _, fns in os.walk(TEST_LUA_DIR):
        for fn in sorted(fns):
            if not fn.endswith(".lua"):
                continue
            full = os.path.join(dp, fn)
            rel = os.path.relpath(full, TEST_LUA_DIR)
            if args.filter and args.filter not in rel:
                continue
            all_files.append((rel, full))
    all_files.sort()

    work_dir = tempfile.mkdtemp(prefix="flcc_corpus_")
    try:
        items = [(i, rel, full, work_dir, args.timeout) for i, (rel, full) in enumerate(all_files)]
        results = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as ex:
            for r in ex.map(test_one, items):
                results.append(r)

        counts = Counter(r[2] for r in results)
        by_dir = defaultdict(Counter)
        fail_buckets = Counter()
        fail_examples = defaultdict(list)

        for rel, top_dir, status, reason, detail in results:
            by_dir[top_dir][status] += 1
            if status == "fail":
                bucket = reason
                if bucket.startswith("mismatch L"):
                    if "OK" in bucket and "ERR" in bucket:
                        bucket = f"[{top_dir}] cpp=OK vs port=ERR (or vice versa)"
                    else:
                        bucket = f"[{top_dir}] value/output mismatch"
                fail_buckets[bucket] += 1
                if len(fail_examples[bucket]) < 3:
                    fail_examples[bucket].append((rel, reason))

        total = len(results)
        runnable = counts["pass"] + counts["fail"]
        pct = (100.0 * counts["pass"] / runnable) if runnable else 0.0
        print("=== Phase 4 Corpus Parity Summary ===")
        print(f"Total discovered : {total}")
        print(f"Runnable parity  : {runnable}  (PASS={counts['pass']}, FAIL={counts['fail']}, rate={pct:.1f}%)")
        print(f"Skip (C++/env)   : {counts['skip_cpp_only']}")
        print()
        print("By directory (pass / fail / skip):")
        for d in sorted(by_dir.keys()):
            c = by_dir[d]
            print(f"  {d:20s}  pass={c['pass']:4d}  fail={c['fail']:4d}  skip={c['skip_cpp_only']:4d}")

        if fail_buckets:
            print()
            print(f"Top failure buckets (showing up to {args.show_failures}):")
            for bucket, cnt in fail_buckets.most_common(args.show_failures):
                print(f"  [{cnt:4d}] {bucket}")
                for ex_rel, ex_reason in fail_examples[bucket]:
                    print(f"         e.g. {ex_rel} -> {ex_reason}")

        return 0 if counts["fail"] == 0 else 1
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
