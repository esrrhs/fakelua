#!/usr/bin/env bash
# clean_room_check.sh <package-dir> [work-dir]
#
# Stage 4 干净室验证：把包拷到隔离目录后，只用包内工具完成
#   v1 编译 compiler.lua -> C1/glue1 -> 链接出 compiler_v2
#   v2 编译同一源码 -> C2/glue2，断言 C1==C2、glue1==glue2（不动点）
#   包内编译器编译样例程序并运行，核对输出与退出码（覆盖度冒烟）
# 全程不调用种子 flua、不读取仓库构建树；包清单中出现绝对 LIBRARY 路径即失败。
set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "usage: clean_room_check.sh <package-dir> [work-dir]" >&2
    exit 2
fi

# 清洗调用方环境里可能残留的 SELFHOST_*（驱动入口env优先于argv，会污染隔离验证）
unset SELFHOST_IN SELFHOST_OUT SELFHOST_RUNTIME_HDR SELFHOST_GLUE_OUT SELFHOST_EXE SELFHOST_DEPS \
      SELFHOST_MODE SELFHOST_VERSION SELFHOST_SYMBOLS SELFHOST_TOOLCHAIN SELFHOST_CC SELFHOST_CXX \
      SELFHOST_WORKDIR SELFHOST_KEEP_WORK SELFHOST_NO_START_GROUP \
      SELFHOST_ARGV_1 SELFHOST_ARGV_2 SELFHOST_ARGV_3 SELFHOST_ARGV_4 SELFHOST_ARGV_5 SELFHOST_ARGV_6

PKG_SRC=$(cd "$1" && pwd)
KEEP_WORK=0
if [ "$#" -eq 2 ]; then
    WORK=$2
    KEEP_WORK=1
    mkdir -p "$WORK"
    WORK=$(cd "$WORK" && pwd)
else
    WORK=$(mktemp -d)
fi
cleanup() {
    if [ "$KEEP_WORK" -eq 0 ] && [ "${1:-0}" = "0" ]; then
        rm -rf "$WORK"
    fi
}
trap 'cleanup $?' ERR

DEPS=$PKG_SRC/fakelua_aot_deps.txt
if [ ! -f "$DEPS" ]; then
    echo "clean_room_check: '$DEPS' not found (package first with package.sh)" >&2
    exit 1
fi
if grep -q '^LIBRARY=/' "$DEPS"; then
    echo "clean_room_check: package deps still contain absolute LIBRARY paths, not self-contained:" >&2
    grep '^LIBRARY=/' "$DEPS" >&2
    exit 1
fi
for f in bin/compiler bin/compiler_v1 bin/build-program bin/link-program \
         include/c_runtime_cov.h lib/libfakelua.a selfhost/compiler.lua; do
    if [ ! -e "$PKG_SRC/$f" ]; then
        echo "clean_room_check: package is missing '$f'" >&2
        exit 1
    fi
done
if [ "$(tail -c 8 "$PKG_SRC/bin/compiler_v1" 2>/dev/null || true)" != "FLSDK001" ]; then
    echo "clean_room_check: bin/compiler_v1 missing embedded SDK magic FLSDK001 (run package.sh with embed_sdk.sh)" >&2
    exit 1
fi

# 隔离：整包拷入工作区，后续只用副本，工作目录就是隔离区本身。
# 复用 workdir 时先删旧副本，避免 cp -R 嵌套拷入脏目录跑陈旧产物。
rm -rf "$WORK/pkg"
cp -R "$PKG_SRC" "$WORK/pkg"
PKG=$WORK/pkg
cd "$WORK"

echo "clean_room_check: single-exe isolation — only compiler_v1 in empty dir"
ALONE=$WORK/alone_v1
rm -rf "$ALONE"
mkdir -p "$ALONE"
cp "$PKG/bin/compiler_v1" "$ALONE/compiler_v1"
chmod +x "$ALONE/compiler_v1"
# 确认旁边没有 lib/
if [ -e "$ALONE/lib" ]; then
    echo "clean_room_check: FAIL: alone dir unexpectedly has lib/" >&2
    exit 1
fi

echo "clean_room_check: v1 (alone) compiles packaged compiler.lua -> C1"
"$ALONE/compiler_v1" "$PKG/selfhost/compiler.lua" "$WORK/c1.c" "$WORK/glue1.cpp"

echo "clean_room_check: embedded runtime header equivalence (no SELFHOST_RUNTIME_HDR)"
env -u SELFHOST_RUNTIME_HDR -u SELFHOST_IN -u SELFHOST_OUT -u SELFHOST_GLUE_OUT -u SELFHOST_EXE -u SELFHOST_DEPS \
    "$ALONE/compiler_v1" "$PKG/selfhost/compiler.lua" "$WORK/c1_embedded.c" "$WORK/glue_embedded.cpp"
cmp "$WORK/c1.c" "$WORK/c1_embedded.c" || {
    echo "clean_room_check: FAIL: embedded-header output differs from file-header output" >&2
    exit 1
}
cmp "$WORK/glue1.cpp" "$WORK/glue_embedded.cpp" || {
    echo "clean_room_check: FAIL: embedded glue differs" >&2
    exit 1
}

echo "clean_room_check: alone v1 links C1 -> compiler_v2 via embedded SDK (no SELFHOST_DEPS, no package lib/)"
# argv: in out glue hdr exe  — deps 省略，驱动从自身 FLSDK001 解出
env -u SELFHOST_DEPS -u SELFHOST_IN -u SELFHOST_OUT -u SELFHOST_GLUE_OUT -u SELFHOST_EXE -u SELFHOST_RUNTIME_HDR \
    "$ALONE/compiler_v1" "$PKG/selfhost/compiler.lua" "$WORK/c1_for_v2.c" "$WORK/glue_for_v2.cpp" "" "$WORK/compiler_v2"
if [ ! -x "$WORK/compiler_v2" ]; then
    echo "clean_room_check: FAIL: compiler_v2 not produced by alone v1" >&2
    exit 1
fi
# C1 与驱动为链接而重生成的 C 应一致（同一源）
cmp "$WORK/c1.c" "$WORK/c1_for_v2.c" || {
    echo "clean_room_check: FAIL: C1 != C used for linking v2" >&2
    exit 1
}

echo "clean_room_check: v2 trailer must carry FLSDK001"
if [ "$(tail -c 8 "$WORK/compiler_v2")" != "FLSDK001" ]; then
    echo "clean_room_check: FAIL: compiler_v2 missing embedded SDK magic" >&2
    exit 1
fi

echo "clean_room_check: single-exe isolation — only compiler_v2 in empty dir"
ALONE2=$WORK/alone_v2
rm -rf "$ALONE2"
mkdir -p "$ALONE2"
cp "$WORK/compiler_v2" "$ALONE2/compiler_v2"
chmod +x "$ALONE2/compiler_v2"

echo "clean_room_check: alone v2 compiles same source -> C2 (fixed-point check)"
env -u SELFHOST_RUNTIME_HDR -u SELFHOST_DEPS -u SELFHOST_EXE \
    "$ALONE2/compiler_v2" "$PKG/selfhost/compiler.lua" "$WORK/c2.c" "$WORK/glue2.cpp"

cmp "$WORK/c1.c" "$WORK/c2.c" || {
    echo "clean_room_check: FAIL: C1 != C2 (fixed point broken)" >&2
    exit 1
}
cmp "$WORK/glue1.cpp" "$WORK/glue2.cpp" || {
    echo "clean_room_check: FAIL: glue1 != glue2" >&2
    exit 1
}
echo "clean_room_check: fixed point OK ($(wc -c < "$WORK/c1.c") bytes)"

# 样例程序：数值循环 + 表构造 + 闭包计数器 + 字符串拼接 + argv + set_exit，
# 覆盖编译器自身之外的构造，核对行为（输出片段与退出码）而非生成代码字节。
cat > "$WORK/sample.lua" <<'LUAEOF'
package "main"

local function make_counter(start)
    local n = start
    local function step()
        n = n + 1
        return n
    end
    return step
end

function init()
    local total = 0
    for i = 1, 4 do
        total = total + i
    end
    local words = {"alpha", "beta", "gamma"}
    local joined = words[1]
    local letters = 0
    for i = 1, 3 do
        letters = letters + #words[i]
        if i > 1 then
            joined = joined .. "-" .. words[i]
        end
    end
    local next_count = make_counter(40)
    local a = flua.args()
    print("TOTAL", total, "COUNTER", next_count(), "LEN", letters, "JOIN", joined, "ARGC", #a, a[1])
    flua.set_exit(7)
    return 0
end

function fini()
    print("FINI")
    return 0
end
LUAEOF

echo "clean_room_check: alone v1 builds sample program via embedded SDK (no package deps)"
env -u SELFHOST_DEPS -u SELFHOST_RUNTIME_HDR \
    "$ALONE/compiler_v1" "$WORK/sample.lua" "$WORK/sample.c" "$WORK/sample_glue.cpp" "" "$WORK/sample_exe"

set +e
sample_out=$("$WORK/sample_exe" hello 2>&1)
sample_code=$?
set -e
echo "$sample_out"
if [ "$sample_code" -ne 7 ]; then
    echo "clean_room_check: FAIL: sample exit code $sample_code != 7" >&2
    exit 1
fi
for frag in "TOTAL" "10" "COUNTER" "41" "LEN" "14" "JOIN" "alpha-beta-gamma" "ARGC" "hello" "FINI"; do
    case "$sample_out" in
        *"$frag"*) ;;
        *)
            echo "clean_room_check: FAIL: sample output missing '$frag'" >&2
            exit 1
            ;;
    esac
done

echo "clean_room_check: PASS (workdir: $WORK)"
cleanup 0
trap - ERR
