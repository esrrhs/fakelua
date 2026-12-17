#!/usr/bin/env bash
# embed_sdk.sh <exe> <sdk-dir>
#
# 把 sdk-dir 打成 tar，追加到 exe 末尾，再写 8 字节小端长度 + 魔数 FLSDK001。
# 这样单文件 compiler_v1/v2 在链接下一代时可以自解出 lib/*.a 与头文件，
# 不必再依赖旁边的包目录。第三方 .so 不进入此载荷。
set -euo pipefail

if [ "$#" -ne 2 ]; then
    echo "usage: embed_sdk.sh <exe> <sdk-dir>" >&2
    exit 2
fi

EXE=$1
SDK=$2
if [ ! -f "$EXE" ]; then
    echo "embed_sdk.sh: exe not found: $EXE" >&2
    exit 1
fi
if [ ! -d "$SDK" ]; then
    echo "embed_sdk.sh: sdk dir not found: $SDK" >&2
    exit 1
fi
if [ ! -f "$SDK/fakelua_aot_deps.txt" ]; then
    echo "embed_sdk.sh: sdk missing fakelua_aot_deps.txt" >&2
    exit 1
fi
if ! grep -q '^LIBRARY=' "$SDK/fakelua_aot_deps.txt"; then
    echo "embed_sdk.sh: sdk deps have no LIBRARY entries" >&2
    exit 1
fi

write_u64_le() {
    local n=$1
    local i b
    for i in 0 1 2 3 4 5 6 7; do
        b=$((n % 256))
        printf "%b" "$(printf '\\x%02x' "$b")"
        n=$((n / 256))
    done
}

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# 确定性打包：排序文件列表，避免 tar 元数据导致载荷抖动。
( cd "$SDK" && find . -type f | LC_ALL=C sort | tar --owner=0 --group=0 --numeric-owner -cf "$WORK/sdk.tar" -T - )

SIZE=$(wc -c < "$WORK/sdk.tar" | tr -d ' ')
# 若 exe 末尾已有旧载荷，先剥掉再追加，避免重复嵌套。
if [ "$(wc -c < "$EXE" | tr -d ' ')" -ge 16 ]; then
    # 用 cmp 避免二进制尾含 NUL 时 bash 告警
    if tail -c 8 "$EXE" 2>/dev/null | cmp -s - <(printf 'FLSDK001'); then
        OLD_SIZE=$(od -An -t u8 -N 8 -j "$(($(wc -c < "$EXE" | tr -d ' ')-16))" "$EXE" | tr -d ' ')
        if [ -n "$OLD_SIZE" ] && [ "$OLD_SIZE" -gt 0 ]; then
            KEEP=$(( $(wc -c < "$EXE" | tr -d ' ') - OLD_SIZE - 16 ))
            if [ "$KEEP" -gt 0 ]; then
                head -c "$KEEP" "$EXE" > "$WORK/exe.stripped"
                mv "$WORK/exe.stripped" "$EXE"
                chmod +x "$EXE"
            fi
        fi
    fi
fi

cat "$WORK/sdk.tar" >> "$EXE"
write_u64_le "$SIZE" >> "$EXE"
printf 'FLSDK001' >> "$EXE"
echo "embed_sdk.sh: embedded ${SIZE} byte sdk into $EXE"
