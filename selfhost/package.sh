#!/usr/bin/env bash
# package.sh <static-build-dir> <output-dir>
#
# Stage 3 打包：把静态构建产物装配成可整包搬迁的 selfhost 发行文件夹。
# 输入必须是 -DFAKELUA_BUILD_SHARED=OFF 的构建目录（其中已有 bin/flua、
# bin/fakelua_aot_deps.txt 与 lib*/libfakelua.a）。
#
# 产物布局：
#   bin/compiler       包装脚本（设定 SELFHOST_RUNTIME_HDR 后 exec 同目录的 compiler_v1）
#   bin/compiler_v1    种子 flua --aot_out 产出的自举编译器 exe
#   bin/build-program  包内构建脚本：单文件 Lua -> 独立可执行文件
#   bin/link-program   prog.c + glue.cpp -> 可执行文件（供高级/干净室链路复用）
#   include/           c_runtime_cov.h（编译器运行时读入生成代码）+ fakelua.h
#   src/               src 头文件树（胶水编译所需，源文件已剔除）
#   lib/*.a            deps 清单里全部归档的本地副本（清单改写为包内相对路径）
#   lib/libfakelua_*.so  外部原生模块动态插件（动态模式下由 flua/AOT 程序 dlopen）
#   generated/         构建期生成的头（若有）
#   third_party/       libtcc.h 等构建期头目录（若存在于 deps 清单）
#   fakelua_aot_deps.txt  改写后的本地依赖清单（相对路径以包根为基准）
#   selfhost/          compiler.lua / lexer.lua 源码副本（干净室自编译用）
#   SEED.txt / README.md  出处（种子 commit、哈希）与使用说明
#
# 注意：非 minimal 的全量构建，其 deps 清单里的 Boost/libevent 等系统头目录仍为
# 绝对路径，这类包需在依赖齐全的同类机器上使用；FAKELUA_MINIMAL=ON 的静态包
# 全部本地化，可直接整包搬迁（干净室脚本会拒绝含绝对 LIBRARY 路径的包）。
set -euo pipefail

if [ "$#" -ne 2 ]; then
    echo "usage: package.sh <static-build-dir> <output-dir>" >&2
    exit 2
fi

SELFHOST_DIR=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "$SELFHOST_DIR/.." && pwd)
BUILD_DIR=$(cd "$1" && pwd)
case "$2" in
    /*) OUT=$2 ;;
    *) OUT=$(pwd)/$2 ;;
esac

FLUA=$BUILD_DIR/bin/flua
DEPS=$BUILD_DIR/bin/fakelua_aot_deps.txt
if [ ! -x "$FLUA" ]; then
    echo "package.sh: '$FLUA' not found/executable (build the flua target first)" >&2
    exit 1
fi
if [ ! -f "$DEPS" ]; then
    echo "package.sh: '$DEPS' not found (static build required: -DFAKELUA_BUILD_SHARED=OFF)" >&2
    exit 1
fi
case "$OUT" in
    /|"$SRC"|"$BUILD_DIR"|"$HOME")
        echo "package.sh: refusing to use '$OUT' as output dir" >&2
        exit 1
        ;;
esac

rm -rf "$OUT"
mkdir -p "$OUT/bin" "$OUT/include" "$OUT/lib" "$OUT/selfhost"

# ── 头文件 ──
cp "$SRC/include/fakelua.h" "$OUT/include/fakelua.h"
cp "$SRC/src/compile/c_runtime_cov.h" "$OUT/include/c_runtime_cov.h"
cp -R "$SRC/src" "$OUT/src"
find "$OUT/src" -type f \( -name '*.cpp' -o -name '*.c' -o -name '*.cc' -o -name '*.o' -o -name '*.a' \) -delete
find "$OUT/src" -type d -empty -delete 2>/dev/null || true
if [ -d "$BUILD_DIR/generated" ]; then
    cp -R "$BUILD_DIR/generated" "$OUT/generated"
fi
if [ -d "$BUILD_DIR/third_party/tinycc_include" ]; then
    mkdir -p "$OUT/third_party"
    cp -R "$BUILD_DIR/third_party/tinycc_include" "$OUT/third_party/tinycc_include"
fi

# ── 编译器源码副本（干净室自编译的对象）──
cp "$SRC/selfhost/compiler.lua" "$OUT/selfhost/compiler.lua"
cp "$SRC/selfhost/lexer.lua" "$OUT/selfhost/lexer.lua"

# ── 用种子 flua AOT 出 v1 编译器 ──
"$FLUA" --aot_out="$OUT/bin/compiler_v1" "$SRC/selfhost/compiler.lua"
chmod +x "$OUT/bin/compiler_v1"

cat > "$OUT/bin/compiler" <<'EOF'
#!/usr/bin/env bash
# 自举编译器入口：compiler <in.lua> <out.c> [glue-out] [runtime-hdr]
# 未设 SELFHOST_RUNTIME_HDR 时默认指向包内 include/c_runtime_cov.h。
# 未设 FAKELUA_MODULE_PATH 时指向包内 lib/（外部原生模块 .so）。
set -eo pipefail
DIR=$(cd "$(dirname "$0")" && pwd)
if [ -z "${SELFHOST_RUNTIME_HDR:-}" ]; then
    SELFHOST_RUNTIME_HDR="$DIR/../include/c_runtime_cov.h"
    export SELFHOST_RUNTIME_HDR
fi
if [ -z "${FAKELUA_MODULE_PATH:-}" ] && [ -d "$DIR/../lib" ]; then
    export FAKELUA_MODULE_PATH="$DIR/../lib"
fi
exec "$DIR/compiler_v1" "$@"
EOF
chmod +x "$OUT/bin/compiler"

cp "$SELFHOST_DIR/build_program.sh" "$OUT/bin/build-program"
cp "$SELFHOST_DIR/link_program.sh" "$OUT/bin/link-program"
chmod +x "$OUT/bin/build-program" "$OUT/bin/link-program"

# ── 依赖清单本地化：归档拷进 lib/，清单路径改写为包内相对路径 ──
map_include() {
    local v=$1
    case "$v" in
        "$SRC"|"$SRC/."|"$SRC/src"|"$SRC/src/.") echo "src" ;;
        "$SRC/src/../include"|"$SRC/include") echo "include" ;;
        "$SRC/src/platform"|"$SRC/src/./platform") echo "src/platform" ;;
        "$BUILD_DIR/generated") echo "generated" ;;
        "$BUILD_DIR/third_party/tinycc_include") echo "third_party/tinycc_include" ;;
        *)
            echo "package.sh: NOTE: keeping external include dir '$v' as-is (package needs it on the target machine)" >&2
            echo "$v"
            ;;
    esac
}

OUT_DEPS=$OUT/fakelua_aot_deps.txt
{
    echo "# fakelua AOT link deps (packaged by selfhost/package.sh; relative paths are package-root relative)"
} > "$OUT_DEPS"

seen_includes=""
found_fakelua=0
# shellcheck disable=SC2162
while IFS='=' read -r key value || [ -n "${key:-}" ]; do
    value=${value%$'\r'}
    case "$key" in
        LIBRARY)
            [ -n "$value" ] || continue
            case "$value" in
                /*) lib_src=$value ;;
                *) lib_src=$BUILD_DIR/$value ;;
            esac
            base=$(basename "$lib_src")
            if [ ! -f "$lib_src" ]; then
                echo "package.sh: library '$lib_src' listed in deps but missing" >&2
                exit 1
            fi
            if [ -e "$OUT/lib/$base" ] && ! cmp -s "$lib_src" "$OUT/lib/$base"; then
                echo "package.sh: archive basename collision for '$base'" >&2
                exit 1
            fi
            cp "$lib_src" "$OUT/lib/$base"
            [ "$base" = "libfakelua.a" ] && found_fakelua=1
            echo "LIBRARY=lib/$base" >> "$OUT_DEPS"
            ;;
        INCLUDE_DIR)
            [ -n "$value" ] || continue
            mapped=$(map_include "$value")
            case "|$seen_includes|" in
                *"|$mapped|"*) ;;
                *)
                    seen_includes="$seen_includes|$mapped"
                    echo "INCLUDE_DIR=$mapped" >> "$OUT_DEPS"
                    ;;
            esac
            ;;
        DEFINE|LIBFLAG)
            echo "$key=$value" >> "$OUT_DEPS"
            ;;
    esac
done < "$DEPS"


if [ "$found_fakelua" -ne 1 ]; then
    echo "package.sh: libfakelua.a not present in $DEPS (static build required)" >&2
    exit 1
fi

# ── 外部模块动态插件：拷入 lib/，运行时靠 exe 旁 lib/、../lib/ 或 FAKELUA_MODULE_PATH ──
plugin_count=0
for plugin in "$BUILD_DIR"/lib/libfakelua_*.so "$BUILD_DIR"/lib64/libfakelua_*.so; do
    [ -e "$plugin" ] || continue
    base=$(basename "$plugin")
    cp "$plugin" "$OUT/lib/$base"
    plugin_count=$((plugin_count + 1))
done
if [ "$plugin_count" -gt 0 ]; then
    echo "package.sh: bundled $plugin_count external module plugin(s) into lib/"
fi

# ── 出处与说明 ──
sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    else
        shasum -a 256 "$1" | awk '{print $1}'
    fi
}
SEED_COMMIT=$(git -C "$SRC" rev-parse HEAD 2>/dev/null || echo "unknown")
{
    echo "fakelua selfhost package (Stage 3)"
    echo "seed_commit=$SEED_COMMIT"
    echo "built_utc=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "compiler_v1_sha256=$(sha256_of "$OUT/bin/compiler_v1")"
    echo "libfakelua_a_sha256=$(sha256_of "$OUT/lib/libfakelua.a")"
    echo "note=C++ frontend retained as the v0 seed; this package is the AOT product of selfhost/compiler.lua"
} > "$OUT/SEED.txt"

cat > "$OUT/README.md" <<'EOF'
# fakelua selfhost compiler package

由种子 `flua`（C++ 前端，保留作为 v0 种子）AOT 产出的纯 Lua 编译器
`compiler_v1`，以及它把 Lua 程序编译成独立可执行文件所需的全部本地依赖。

## 使用

编译并链接一个 Lua 程序（入口约定 `package "main"` + `init/update/fini`），
驱动本身是纯 Lua 的（打开文件、解析、生成 C、调用 gcc/g++ 编译链接全程在
编译器源码内完成）：

    SELFHOST_EXE=hello_exe SELFHOST_DEPS=$PWD/fakelua_aot_deps.txt \
    bin/compiler hello.lua prog.c

等价地也可用包内 shell 包装：`bin/build-program hello.lua hello_exe`。

只生成 C 代码（环境变量接口与仓库内测试一致）：

    SELFHOST_IN=hello.lua SELFHOST_OUT=prog.c \
    SELFHOST_GLUE_OUT=glue.cpp bin/compiler

位置参数接口等价：`bin/compiler hello.lua prog.c glue.cpp`。
运行时头缺省使用编译器内嵌副本（与 include/c_runtime_cov.h 逐字节一致），
显式传参/设 SELFHOST_RUNTIME_HDR 时读外部文件。

## 布局

- `bin/compiler` / `bin/compiler_v1`：自举编译器（包装脚本自动指向包内运行时头）
- `bin/build-program` / `bin/link-program`：包内编译与链接脚本
- `include/c_runtime_cov.h`：生成代码内嵌的运行时头；`include/fakelua.h`：公共头
- `src/`：胶水编译所需的宿主头文件树
- `lib/`：`libfakelua.a`、链接依赖归档，以及动态模式下的 `libfakelua_*.so` 外部模块插件；`fakelua_aot_deps.txt` 为包内相对路径清单
- 运行时：插件默认从 exe 旁 `lib/` / `../lib/` 加载；也可设 `FAKELUA_MODULE_PATH`（`:` 分隔）
- `selfhost/compiler.lua`：编译器源码副本；`SEED.txt`：种子 commit 与产物哈希

C++ 前端保留为种子：默认 `flua` 行为不变，本包只是多一条可独立分发、
可干净室自编译验证的编译器路径。
EOF

echo "package.sh: wrote $OUT"
