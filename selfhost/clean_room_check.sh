#!/usr/bin/env bash
# clean_room_check.sh <package-dir> [work-dir]
#
# Stage 4 干净室验证：把包拷到隔离目录后，只用包内工具完成
#   v1 编译 selfhost/src -> c1_dir/glue1 -> 链接出 compiler_v2
#   v2 编译同一源码目录 -> c2_dir/glue2，断言 c1_dir==c2_dir、glue1==glue2（不动点）
#   包内编译器编译单文件与多文件样例程序并运行，核对输出与退出码
# 全程不调用种子 flua、不读取仓库构建树；包清单中出现绝对 LIBRARY 路径即失败。
set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "usage: clean_room_check.sh <package-dir> [work-dir]" >&2
    exit 2
fi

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
for f in bin/compiler bin/compiler_v1 bin/build-program bin/link-program          include/c_runtime_cov.h lib/libfakelua.a selfhost/src/main.lua; do
    if [ ! -e "$PKG_SRC/$f" ]; then
        echo "clean_room_check: package is missing '$f'" >&2
        exit 1
    fi
done
if [ "$(tail -c 8 "$PKG_SRC/bin/compiler_v1" 2>/dev/null || true)" != "FLSDK001" ]; then
    echo "clean_room_check: bin/compiler_v1 missing embedded SDK magic FLSDK001 (run package.sh with embed_sdk.sh)" >&2
    exit 1
fi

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
if [ -e "$ALONE/lib" ]; then
    echo "clean_room_check: FAIL: alone dir unexpectedly has lib/" >&2
    exit 1
fi

echo "clean_room_check: v1 (alone) compiles packaged selfhost/src -> c1_dir"
rm -rf "$WORK/c1_dir" "$WORK/c1_embedded_dir" "$WORK/c1_for_v2_dir" "$WORK/c2_dir"
"$ALONE/compiler_v1" "$PKG/selfhost/src" "$WORK/c1_dir" "$WORK/glue1.cpp" "$PKG/include/c_runtime_cov.h"

echo "clean_room_check: embedded runtime header equivalence (CLI args only)"
"$ALONE/compiler_v1" "$PKG/selfhost/src" "$WORK/c1_embedded_dir" "$WORK/glue_embedded.cpp"
diff -ru "$WORK/c1_dir" "$WORK/c1_embedded_dir" || {
    echo "clean_room_check: FAIL: embedded-header output differs from file-header output" >&2
    exit 1
}
cmp "$WORK/glue1.cpp" "$WORK/glue_embedded.cpp" || {
    echo "clean_room_check: FAIL: embedded glue differs" >&2
    exit 1
}

echo "clean_room_check: alone v1 links c1_dir -> compiler_v2 via embedded SDK (CLI args only)"
"$ALONE/compiler_v1" "$PKG/selfhost/src" "$WORK/c1_for_v2_dir" "$WORK/glue_for_v2.cpp" "" "$WORK/compiler_v2"
if [ ! -x "$WORK/compiler_v2" ]; then
    echo "clean_room_check: FAIL: compiler_v2 not produced by alone v1" >&2
    exit 1
fi
diff -ru "$WORK/c1_dir" "$WORK/c1_for_v2_dir" || {
    echo "clean_room_check: FAIL: c1_dir != C used for linking v2" >&2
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

echo "clean_room_check: alone v2 compiles same source dir -> c2_dir (fixed-point check)"
"$ALONE2/compiler_v2" "$PKG/selfhost/src" "$WORK/c2_dir" "$WORK/glue2.cpp"

diff -ru "$WORK/c1_dir" "$WORK/c2_dir" || {
    echo "clean_room_check: FAIL: c1_dir != c2_dir (fixed point broken)" >&2
    exit 1
}
cmp "$WORK/glue1.cpp" "$WORK/glue2.cpp" || {
    echo "clean_room_check: FAIL: glue1 != glue2" >&2
    exit 1
}
c_bytes=$(cat "$WORK/c1_dir"/*.c | wc -c)
c_count=$(find "$WORK/c1_dir" -maxdepth 1 -name '*.c' | wc -l)
echo "clean_room_check: fixed point OK ($c_count units, $c_bytes bytes)"

# 单文件样例程序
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
