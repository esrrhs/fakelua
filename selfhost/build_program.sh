#!/usr/bin/env bash
# build_program.sh <input.lua | input-dir> <output-exe>
#
# 用包内自举编译器（bin/compiler）把单个 Lua 程序或目录编译并链接成独立可执行文件。
# 仓库内 selfhost/build_program.sh 是模板源，package.sh 将其拷为包内 bin/build-program。
set -eo pipefail

if [ "$#" -ne 2 ]; then
    echo "usage: build-program <input.lua | input-dir> <output-exe>" >&2
    exit 2
fi
INPUT=$1
OUTEXE=$2

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
if [ ! -x "$SCRIPT_DIR/compiler" ] || [ ! -x "$SCRIPT_DIR/link-program" ]; then
    echo "build-program: packaged compiler/link-program not found next to $SCRIPT_DIR; run the packaged copy" >&2
    exit 1
fi

case "$INPUT" in
    /*) ;;
    *) INPUT=$(pwd)/$INPUT ;;
esac
case "$OUTEXE" in
    /*) ;;
    *) OUTEXE=$(pwd)/$OUTEXE ;;
esac

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

if [ -d "$INPUT" ]; then
    "$SCRIPT_DIR/compiler" "$INPUT" "$WORK/c_units" "$WORK/glue.cpp"
    "$SCRIPT_DIR/link-program" "$WORK/c_units" "$WORK/glue.cpp" "$OUTEXE"
else
    "$SCRIPT_DIR/compiler" "$INPUT" "$WORK/prog.c" "$WORK/glue.cpp"
    "$SCRIPT_DIR/link-program" "$WORK/prog.c" "$WORK/glue.cpp" "$OUTEXE"
fi
