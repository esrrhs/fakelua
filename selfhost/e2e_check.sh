#!/usr/bin/env bash
# e2e_check.sh <static-build-dir> [work-dir]
#
# 打包 + 干净室一键验证：package.sh 产出包后，clean_room_check.sh 在隔离副本内
# 用包内编译器完成自编译不动点与样例行为检查。CI 与本地验证共用此入口。
set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "usage: e2e_check.sh <static-build-dir> [work-dir]" >&2
    exit 2
fi

SELFHOST_DIR=$(cd "$(dirname "$0")" && pwd)
BUILD_DIR=$(cd "$1" && pwd)

KEEP_WORK=0
if [ "$#" -eq 2 ]; then
    WORK=$2
    KEEP_WORK=1
else
    WORK=$(mktemp -d)
fi
mkdir -p "$WORK"

"$SELFHOST_DIR/package.sh" "$BUILD_DIR" "$WORK/dist"
"$SELFHOST_DIR/clean_room_check.sh" "$WORK/dist" "$WORK/clean"

echo "e2e_check: PASS"
if [ "$KEEP_WORK" -eq 1 ]; then
    echo "e2e_check: package at $WORK/dist (workdir kept: $WORK)"
else
    rm -rf "$WORK"
fi
