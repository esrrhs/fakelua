#!/usr/bin/env bash
# package.sh <static-build-dir> <output-dir>
#
# Stage 3 打包：把静态构建产物装配成可整包搬迁的 selfhost 发行文件夹。
# 输入必须是 -DFAKELUA_BUILD_SHARED=OFF 的构建目录（其中已有 bin/flua、
# bin/fakelua_aot_deps.txt 与 lib*/libfakelua.a）。
# 推荐同时开 -DFAKELUA_DYNAMIC_EXTERNAL_MODULES=ON（默认）：核心单 exe 只含
# minimal；Boost/libevent/OpenSSL 等外部模块在 lib/libfakelua_*.so。
#
# 产物布局：
#   bin/flua           种子单 exe（末尾 FLSDK001：核心 lib/*.a + 头 + deps）
#   bin/compiler       包装脚本（FAKELUA_MODULE_PATH；启动参数走命令行）
#   bin/compiler_v1    自举编译器单 exe（同样嵌有核心 SDK）
#   bin/build-program  包内构建脚本：单文件 Lua -> 独立可执行文件
#   bin/link-program   prog.c + glue.cpp -> 可执行文件（供高级/干净室链路复用）
#   include/           c_runtime_cov.h + fakelua.h
#   src/               src 头文件树（胶水编译所需，源文件已剔除）
#   lib/*.a            核心链接归档（libfakelua.a、libtcc.a；已嵌入 exe 末尾）
#   lib/libfakelua_*.so  外部原生模块插件（不嵌进 exe；运行时 dlopen）
#   generated/         构建期生成的头（若有）
#   third_party/       libtcc.h 等核心构建期头（若存在于 deps 清单）
#   fakelua_aot_deps.txt  改写后的本地依赖清单（相对路径以包根为基准）
#   selfhost/src/      自举编译器模块化源码副本（lexer/parser/semantic/type_infer/spec_emit/codegen/embedded_runtime/driver/main）
#   SEED.txt / README.md
#
# 注意：嵌入 exe 的 SDK 只含核心 .a 与核心头，不含 Boost/libevent/OpenSSL 等。
# 第三方系统 .so（libstdc++ 等）不打进 exe；插件 .so 留在 lib/ 供按需加载。
# 干净室脚本会拒绝含绝对 LIBRARY 路径的包。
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
cp -R "$SRC/selfhost/src" "$OUT/selfhost/src"

# ── 用种子 flua AOT 出 v1 编译器 ──
"$FLUA" --aot_out="$OUT/bin/compiler_v1" "$SRC/selfhost/src"
chmod +x "$OUT/bin/compiler_v1"

cat > "$OUT/bin/compiler" <<'EOF'
#!/usr/bin/env bash
# 自举编译器入口：compiler <in.lua|in-dir> <out.c|out-dir> [glue-out] [runtime-hdr] [exe] [deps]
# 未显式传 runtime-hdr 时 compiler_v1 使用内嵌运行时头；如需包内头文件可传：
#   compiler in.lua out.c glue.cpp "$DIR/../include/c_runtime_cov.h"
# 未设 FAKELUA_MODULE_PATH 时指向包内 lib/（外部原生模块 .so，不嵌进 exe）。
set -eo pipefail
DIR=$(cd "$(dirname "$0")" && pwd)
if [ -z "${FAKELUA_MODULE_PATH:-}" ] && [ -d "$DIR/../lib" ]; then
    export FAKELUA_MODULE_PATH="$DIR/../lib"
fi
exec "$DIR/compiler_v1" "$@"
EOF
chmod +x "$OUT/bin/compiler"

# ── 包内构建 / 链接脚本 ──
cp "$SELFHOST_DIR/build_program.sh" "$OUT/bin/build-program"
cp "$SELFHOST_DIR/link_program.sh" "$OUT/bin/link-program"
chmod +x "$OUT/bin/build-program" "$OUT/bin/link-program"

# ── 依赖清单：归档拷入 lib/，路径改写为包内相对路径 ──
OUT_DEPS=$OUT/fakelua_aot_deps.txt
: > "$OUT_DEPS"
found_fakelua=0
seen_includes="|"

map_include() {
    local v=$1
    case "$v" in
        "$SRC"|"$SRC/."|"$SRC/src"|"$SRC/src/.") echo "src" ;;
        "$SRC/src/../include"|"$SRC/include") echo "include" ;;
        "$SRC/src/platform"|"$SRC/src/./platform") echo "src/platform" ;;
        "$BUILD_DIR/generated") echo "generated" ;;
        "$BUILD_DIR/third_party/tinycc_include") echo "third_party/tinycc_include" ;;
        *)
            # 核心动态模式下 deps 不应再带 Boost/libevent 等绝对头路径。
            # 若仍出现，拒绝打进发行包，避免「全量静态」回潮。
            case "$v" in
                */boost/*|*/Boost/*|*libevent*|*openssl*|*OpenSSL*|*hiredis*|*mariadb*|*mysql*)
                    echo "package.sh: refusing non-core include dir in AOT deps: $v" >&2
                    echo "package.sh: build with FAKELUA_DYNAMIC_EXTERNAL_MODULES=ON so core deps stay minimal" >&2
                    exit 1
                    ;;
            esac
            if [ ! -d "$v" ]; then
                echo "package.sh: NOTE: skipping missing include dir '$v'" >&2
                echo ""
            else
                sum=$(printf '%s' "$v" | sha256sum 2>/dev/null | awk '{print substr($1,1,12)}')
                [ -n "$sum" ] || sum=$(printf '%s' "$v" | shasum -a 256 | awk '{print substr($1,1,12)}')
                name="ext_inc_${sum}"
                if [ ! -d "$OUT/third_party/$name" ]; then
                    mkdir -p "$OUT/third_party"
                    cp -a "$v" "$OUT/third_party/$name"
                    echo "package.sh: localized include '$v' -> third_party/$name" >&2
                fi
                echo "third_party/$name"
            fi
            ;;
    esac
}

while IFS='=' read -r key value || [ -n "${key:-}" ]; do
    # 注释行（以 # 开头）原样保留
    case "$key" in
        \#*)
            echo "$key${value:+=$value}" >> "$OUT_DEPS"
            continue
            ;;
        "")
            echo >> "$OUT_DEPS"
            continue
            ;;
        LIBRARY)
            lib_src=$value
            if [ ! -f "$lib_src" ]; then
                echo "package.sh: LIBRARY not found: $lib_src" >&2
                exit 1
            fi
            base=$(basename "$lib_src")
            case "$base" in
                *.so|*.so.*|*.dylib|*.dll)
                    # LLVM/Clang are distro/Homebrew shared libraries linked into libfakelua.
                    # They are system toolchain libs, not bundled archives, so record them as
                    # linker flags. clean-room rejects absolute LIBRARY= paths, but LIBFLAG is kept.
                    case "$base" in
                        libclang-cpp*|libLLVM*|libclang.*|libclang-cpp.*)
                            libdir=$(dirname "$lib_src")
                            echo "LIBFLAG=-Wl,-rpath,$libdir" >> "$OUT_DEPS"
                            echo "LIBFLAG=$lib_src" >> "$OUT_DEPS"
                            continue
                            ;;
                    esac
                    echo "package.sh: refusing to put shared library into core AOT deps: $lib_src" >&2
                    exit 1
                    ;;
                *boost*|*ssl*|*crypto*|*event_*|*hiredis*|*mariadb*|*mysql*|*yaml*|*pugixml*|*lz4*|*zstd*)
                    # 允许仓库 PIC 的 libz.a（mysql/compress 插件自用，不应进核心 deps）。
                    # 核心清单里若出现这些名字，说明动态模式未生效或 deps 生成错了。
                    echo "package.sh: refusing non-core archive in AOT deps: $lib_src" >&2
                    echo "package.sh: core SDK must be minimal (libfakelua.a + libtcc.a); external libs belong in plugins" >&2
                    exit 1
                    ;;
            esac
            if [ -e "$OUT/lib/$base" ] && ! cmp -s "$lib_src" "$OUT/lib/$base"; then
                sum=$(sha256sum "$lib_src" 2>/dev/null | awk '{print substr($1,1,8)}')
                [ -n "$sum" ] || sum=$(shasum -a 256 "$lib_src" | awk '{print substr($1,1,8)}')
                base="${base%.a}_${sum}.a"
                echo "package.sh: NOTE: renamed colliding archive to lib/$base" >&2
            fi
            if [ ! -e "$OUT/lib/$base" ]; then
                cp "$lib_src" "$OUT/lib/$base"
            fi
            [ "$base" = "libfakelua.a" ] && found_fakelua=1
            echo "LIBRARY=lib/$base" >> "$OUT_DEPS"
            ;;
        INCLUDE_DIR)
            [ -n "$value" ] || continue
            mapped=$(map_include "$value")
            [ -n "$mapped" ] || continue
            case "|$seen_includes|" in
                *"|$mapped|"*) ;;
                *)
                    seen_includes="${seen_includes}${mapped}|"
                    echo "INCLUDE_DIR=$mapped" >> "$OUT_DEPS"
                    ;;
            esac
            ;;
        DEFINE|LIBFLAG)
            echo "$key=$value" >> "$OUT_DEPS"
            ;;
        *)
            echo "package.sh: unknown deps key '$key' (keeping as-is)" >&2
            echo "$key=$value" >> "$OUT_DEPS"
            ;;
    esac
done < "$DEPS"

if [ "$found_fakelua" -ne 1 ]; then
    echo "package.sh: fakelua_aot_deps.txt did not list libfakelua.a" >&2
    exit 1
fi

# ── 外部模块动态插件：拷入 lib/，不嵌入 exe；运行时靠 exe 旁 lib/ 或 FAKELUA_MODULE_PATH ──
plugin_count=0
for plugin in "$BUILD_DIR"/lib/libfakelua_*.so "$BUILD_DIR"/lib64/libfakelua_*.so \
              "$BUILD_DIR"/lib/libfakelua_*.dylib "$BUILD_DIR"/bin/libfakelua_*.dll; do
    [ -e "$plugin" ] || continue
    base=$(basename "$plugin")
    cp "$plugin" "$OUT/lib/$base"
    plugin_count=$((plugin_count + 1))
done
if [ "$plugin_count" -gt 0 ]; then
    echo "package.sh: bundled $plugin_count external module plugin(s) into lib/ (not embedded in exe)"
else
    echo "package.sh: NOTE: no libfakelua_*.so plugins found — core-only package (ok if modules disabled)"
fi

# ── 出处与说明 ──
sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    else
        shasum -a 256 "$1" | awk '{print $1}'
    fi
}

{
    echo "seed_commit=$(git -C "$SRC" rev-parse HEAD 2>/dev/null || echo unknown)"
    echo "seed_describe=$(git -C "$SRC" describe --always --dirty 2>/dev/null || echo unknown)"
    echo "flua_sha256=$(sha256_of "$FLUA")"
    echo "compiler_v1_sha256=$(sha256_of "$OUT/bin/compiler_v1")"
    echo "libfakelua_a_sha256=$(sha256_of "$OUT/lib/libfakelua.a")"
    echo "plugin_count=$plugin_count"
} > "$OUT/SEED.txt"

cat > "$OUT/README.md" <<'EOF'
# fakelua selfhost package

- `bin/flua` / `bin/compiler_v1`：核心单 exe。末尾 `FLSDK001` 嵌有核心链接 SDK（`libfakelua.a`、`libtcc.a`、头、deps）。
- Boost / libevent / OpenSSL / hiredis / MariaDB 等**不**进 exe；对应模块在 `lib/libfakelua_*.so`，运行时按需 dlopen。
- `bin/compiler`：设定 `FAKELUA_MODULE_PATH`（默认包内 `lib/`）后 exec `compiler_v1`；启动参数全部走命令行。
- `bin/build-program` / `bin/link-program`：包内编译与链接脚本
- `lib/*.a`：核心归档副本（亦已嵌入 exe）；`lib/libfakelua_*.so`：外部插件
- 单独拷走 `flua` / `compiler_v1` 即可再 AOT 出下一代（仍带 FLSDK001）；插件需另拷 `lib/libfakelua_*.so` 才加载可选模块。

C++ 前端保留为种子：默认 `flua` 行为不变，本包只是多一条可独立分发、
可干净室自编译验证的编译器路径。
EOF

# ── 把「核心」链接 SDK（仅 .a + 头 + deps）嵌进 compiler_v1 与种子 flua ──
# 故意不拷 lib/*.so：插件必须留在 exe 外。
cp "$FLUA" "$OUT/bin/flua"
chmod +x "$OUT/bin/flua"
SDK_STAGE=$(mktemp -d)
trap 'rm -rf "$SDK_STAGE"' EXIT
mkdir -p "$SDK_STAGE/lib"
cp "$OUT/fakelua_aot_deps.txt" "$SDK_STAGE/fakelua_aot_deps.txt"
# 只嵌入归档，跳过插件 .so
for a in "$OUT"/lib/*.a; do
    [ -e "$a" ] || continue
    cp "$a" "$SDK_STAGE/lib/$(basename "$a")"
done
cp -a "$OUT/include" "$SDK_STAGE/include"
cp -a "$OUT/src" "$SDK_STAGE/src"
if [ -d "$OUT/generated" ]; then
    cp -a "$OUT/generated" "$SDK_STAGE/generated"
fi
if [ -d "$OUT/third_party" ]; then
    cp -a "$OUT/third_party" "$SDK_STAGE/third_party"
fi
"$SELFHOST_DIR/embed_sdk.sh" "$OUT/bin/compiler_v1" "$SDK_STAGE"
"$SELFHOST_DIR/embed_sdk.sh" "$OUT/bin/flua" "$SDK_STAGE"
rm -rf "$SDK_STAGE"
trap - EXIT

# 刷新 SEED（嵌入后 flua / v1 哈希变了）
{
    echo "seed_commit=$(git -C "$SRC" rev-parse HEAD 2>/dev/null || echo unknown)"
    echo "seed_describe=$(git -C "$SRC" describe --always --dirty 2>/dev/null || echo unknown)"
    echo "flua_sha256=$(sha256_of "$OUT/bin/flua")"
    echo "compiler_v1_sha256=$(sha256_of "$OUT/bin/compiler_v1")"
    echo "libfakelua_a_sha256=$(sha256_of "$OUT/lib/libfakelua.a")"
    echo "plugin_count=$plugin_count"
    echo "note_sdk=core lib archives and headers embedded in flua/compiler_v1 (FLSDK001); plugins stay as lib/libfakelua_*.so"
} > "$OUT/SEED.txt"

echo "package.sh: wrote $OUT (core single-exe + $plugin_count external plugin(s))"
