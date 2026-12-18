#!/usr/bin/env bash
# link_program.sh <prog.c | prog-dir> <glue.cpp> <output-exe>
#
# 把编译器生成的单个 C 翻译单元或 C 目录 + AOT 胶水链接成独立可执行文件，依赖全部来自
# 包内的 fakelua_aot_deps.txt（相对路径以包根目录为基准，可整包搬迁）。
# 仓库内 selfhost/link_program.sh 是模板源，package.sh 将其拷为包内 bin/link-program。
set -eo pipefail

if [ "$#" -ne 3 ]; then
    echo "usage: link-program <prog.c | prog-dir> <glue.cpp> <output-exe>" >&2
    exit 2
fi
PROG=$1
GLUE=$2
OUTEXE=$3

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
PKG=""
if [ -f "$SCRIPT_DIR/../fakelua_aot_deps.txt" ]; then
    PKG=$(cd "$SCRIPT_DIR/.." && pwd)
elif [ -n "${FAKELUA_SELFHOST_PKG:-}" ]; then
    PKG=$FAKELUA_SELFHOST_PKG
else
    echo "link-program: package root (fakelua_aot_deps.txt) not found next to $SCRIPT_DIR; run the packaged copy" >&2
    exit 1
fi
DEPS=$PKG/fakelua_aot_deps.txt

CC=${FAKELUA_CC:-gcc}
CXX=${FAKELUA_CXX:-g++}
if [ "$(uname -s)" = "Darwin" ]; then
    CC=${FAKELUA_CC:-clang}
    CXX=${FAKELUA_CXX:-clang++}
fi

INCLUDES=()
DEFS=()
LIBS=()
LIBFLAGS=()
# shellcheck disable=SC2162
while IFS='=' read -r key value || [ -n "${key:-}" ]; do
    value=${value%$'\r'}
    case "$key" in
        INCLUDE_DIR)
            case "$value" in
                /*) INCLUDES+=("$value") ;;
                *) INCLUDES+=("$PKG/$value") ;;
            esac
            ;;
        DEFINE) DEFS+=("-D$value") ;;
        LIBRARY)
            case "$value" in
                /*) LIBS+=("$value") ;;
                *) LIBS+=("$PKG/$value") ;;
            esac
            ;;
        LIBFLAG) LIBFLAGS+=("$value") ;;
    esac
done < "$DEPS"

if [ "${#LIBS[@]}" -eq 0 ]; then
    echo "link-program: no LIBRARY entries in $DEPS" >&2
    exit 1
fi

# 输出路径转绝对，避免 mktemp 工作目录切换后相对路径错位。
case "$OUTEXE" in
    /*) ;;
    *) OUTEXE=$(pwd)/$OUTEXE ;;
esac
mkdir -p "$(dirname "$OUTEXE")"

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

OBJS=()
if [ -d "$PROG" ]; then
    idx=0
    while IFS= read -r cfile; do
        obj="$WORK/u${idx}.o"
        "$CC" -O1 -DFAKELUA_JIT_TYPE=1 -c "$cfile" -o "$obj"
        OBJS+=("$obj")
        idx=$((idx + 1))
    done < <(find "$PROG" -maxdepth 1 -type f -name '*.c' | LC_ALL=C sort)
    if [ "${#OBJS[@]}" -eq 0 ]; then
        echo "link-program: no .c files found in $PROG" >&2
        exit 1
    fi
else
    "$CC" -O1 -DFAKELUA_JIT_TYPE=1 -c "$PROG" -o "$WORK/prog.o"
    OBJS+=("$WORK/prog.o")
fi

GLUE_CMD=("$CXX" -O1 -std=c++23)
for d in ${DEFS[@]+"${DEFS[@]}"}; do GLUE_CMD+=("$d"); done
for d in ${INCLUDES[@]+"${INCLUDES[@]}"}; do GLUE_CMD+=("-I$d"); done
GLUE_CMD+=(-c "$GLUE" -o "$WORK/glue.o")
"${GLUE_CMD[@]}"

LINK_CMD=("$CXX" -O1 -pthread "$WORK/glue.o" "${OBJS[@]}")
if [ "$(uname -s)" != "Darwin" ]; then
    # 归档之间可能有循环引用（如 libevent ↔ OpenSSL），整组重扫一遍。
    LINK_CMD+=(-Wl,--start-group)
fi
for lib in "${LIBS[@]}"; do LINK_CMD+=("$lib"); done
if [ "$(uname -s)" != "Darwin" ]; then
    LINK_CMD+=(-Wl,--end-group)
fi
for f in ${LIBFLAGS[@]+"${LIBFLAGS[@]}"}; do LINK_CMD+=("$f"); done
LINK_CMD+=(-o "$OUTEXE")
"${LINK_CMD[@]}"
