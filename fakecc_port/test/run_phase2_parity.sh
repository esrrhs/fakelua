#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PORT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
REPO_ROOT="$(cd "$PORT_DIR/.." && pwd)"
CPP_FLUA="$REPO_ROOT/build/bin/flua"
PORT_FLUA="$PORT_DIR/build/flua"
PORT_LIB="$PORT_DIR/build/libfakelua_cc.a"

if [ ! -x "$PORT_FLUA" ] || [ ! -f "$PORT_LIB" ]; then
    echo "building fakecc_port first..."
    bash "$PORT_DIR/build.sh"
fi

if [ ! -x "$CPP_FLUA" ]; then
    echo "error: C++ reference binary not found: $CPP_FLUA" >&2
    exit 1
fi

TMP_DIR="$(mktemp -d /tmp/flcc_phase2_parity.XXXXXX)"
trap 'rm -rf "$TMP_DIR"' EXIT

PASS=0
FAIL=0

run_parity() {
    local name="$1"
    local code="$2"
    local script="$TMP_DIR/${name}.lua"
    cat > "$script" <<EOF
package "main"
function init()
$code
    return 0
end
function fini()
    return 0
end
EOF
    local cpp_out port_out
    cpp_out="$("$CPP_FLUA" "$script" --once --jit_type=$JIT_TYPE 2>&1)" || {
        echo "FAIL [$name]: C++ flua failed: $cpp_out"
        FAIL=$((FAIL + 1))
        return
    }
    port_out="$("$PORT_FLUA" "$script" --once 2>&1)" || {
        echo "FAIL [$name]: fakecc_port flua failed: $port_out"
        FAIL=$((FAIL + 1))
        return
    }
    if [ "$cpp_out" = "$port_out" ]; then
        echo "PASS [$name] (byte-for-byte parity)"
        PASS=$((PASS + 1))
    else
        echo "FAIL [$name]: output mismatch"
        echo "  C++:  $cpp_out"
        echo "  Port: $port_out"
        FAIL=$((FAIL + 1))
    fi
}

echo "=== Section 1: Lua 5.4 Standard Library Parity vs C++ flua (--jit_type=$JIT_TYPE) ==="

run_parity "stdlib_string_basic_and_metatable" '
    local s = "Hello, Lua 5.4!"
    print(string.len(s), s:len(), s:upper(), s:lower(), s:reverse())
    print(s:sub(1, 5), s:sub(-4, -2), string.rep("ab", 3, "-"))
    print(string.byte("ABC", 1, 3))
    print(string.char(70, 65, 75, 69))
'

run_parity "stdlib_string_patterns" '
    local a, b = string.find("hello 123 world", "%d+")
    print("find", a, b)
    local k, v = string.match("key=42", "(%a+)=(%d+)")
    print("match", k, v)
    local words = {}
    for w in string.gmatch("one two three", "%a+") do words[#words+1] = w end
    print("gmatch", table.concat(words, "|"))
    local g1, n1 = string.gsub("a1b22c333", "%d+", "#")
    print("gsub", g1, n1)
    local g2 = string.gsub("hello world", "(%w+)", "%1-%1")
    print("gsub_cap", g2)
    print("bal", string.match("a(b(c)d)e", "%b()"))
'

run_parity "stdlib_string_format_and_pack" '
    print(string.format("%d %x %X %o %.2f %s %c %%", 255, 255, 255, 64, 3.14159, "ok", 65))
    print(string.format("%q", "hello world"))
    local packed = string.pack("<I2i4B", 1000, -50000, 7)
    local u1, u2, u3, nxt = string.unpack("<I2i4B", packed)
    print("pack", #packed, string.packsize("<I2i4B"), u1, u2, u3, nxt)
'

run_parity "stdlib_math" '
    print(math.abs(-42), math.floor(3.9), math.ceil(3.1), math.max(3, 9, 1), math.min(3, 9, 1))
    print(math.type(10), math.type(10.5), math.type("x"), math.tointeger(5.0), math.tointeger(5.5))
    print(math.ult(1, 2), math.ult(-1, 1), math.ult(1, -1))
    local i, f = math.modf(3.25)
    print("modf", i, f)
    print(string.format("%.4f %.4f %.4f %.4f", math.sin(0), math.cos(0), math.sqrt(9), math.exp(0)))
    print(math.maxinteger > 0, math.mininteger < 0, math.huge > 1e300)
'

run_parity "stdlib_table" '
    local t = {30, 10, 50, 20, 40}
    table.insert(t, 2, 15)
    local rem = table.remove(t, 4)
    print("rem", rem, table.concat(t, ","))
    table.sort(t)
    print("asc", table.concat(t, ","))
    table.sort(t, function(a, b) return a > b end)
    print("desc", table.concat(t, ","))
    local dst = {0, 0, 0, 0, 0}
    table.move(t, 1, 3, 2, dst)
    print("move", table.concat(dst, ","))
    local p = table.pack(7, 8, 9)
    print("pack", p.n, table.unpack(p, 1, p.n))
'

run_parity "stdlib_utf8" '
    local s = "aé€𝄞"
    print("len", utf8.len(s), #s)
    print("cp", utf8.codepoint(s, 1, #s))
    print("char", utf8.char(97, 233, 8364, 119070) == s)
    print("off", utf8.offset(s, 1), utf8.offset(s, 2), utf8.offset(s, 3), utf8.offset(s, 4))
    local out = {}
    for pos, cp in utf8.codes(s) do out[#out+1] = pos .. ":" .. cp end
    print("codes", table.concat(out, ","))
'

run_parity "stdlib_os_and_io" '
    print("difftime", os.difftime(1000, 250))
    print("date_utc", os.date("!%Y-%m-%d", 0))
    local fpath = "'"$TMP_DIR"'/io_parity_test.txt"
    local f = io.open(fpath, "w")
    f:write("line1\nline2\n")
    f:flush()
    f:close()
    print("type_closed", io.type(f))
    local r = io.open(fpath, "r")
    print("type_open", io.type(r))
    local l1 = r:read("*l")
    local l2 = r:read("*l")
    r:close()
    print("lines", l1, l2)
    os.remove(fpath)
'

echo "=== Section 2: load / require / dofile ==="
LOAD_OUT="$("$PORT_FLUA" -e '
local fn = assert(load("local x, y = 4, 2; return x * 10 + y"))
assert(fn() == 42)
package.preload["demo_mod"] = function() return { val = 99 } end
local m = require("demo_mod")
assert(m.val == 99 and require("demo_mod") == m)
print("LOAD_REQUIRE_OK")
')"
if [ "$LOAD_OUT" = "LOAD_REQUIRE_OK" ]; then
    echo "PASS [stdlib_load_require]"
    PASS=$((PASS + 1))
else
    echo "FAIL [stdlib_load_require]: $LOAD_OUT"
    FAIL=$((FAIL + 1))
fi

echo "=== Section 3: Multi-file package, <const>, <close> ==="
PKG_DIR="$TMP_DIR/pkg_demo"
mkdir -p "$PKG_DIR"
cat > "$PKG_DIR/a_math.lua" << 'EOF'
package("MyMath")
local OFFSET = 5
function add_off(x) return x + OFFSET end
EOF
cat > "$PKG_DIR/b_main.lua" << 'EOF'
package "main"
function init()
    local x <const> = MyMath.add_off(37)
    local log = {}
    local function inner()
        local a <close> = setmetatable({}, { __close = function() log[#log+1] = "a" end })
        local b <close> = setmetatable({}, { __close = function() log[#log+1] = "b" end })
        return x
    end
    local r = inner()
    print("PKG_OK", r, table.concat(log, ","))
    return 0
end
function fini() return 0 end
EOF
PKG_OUT="$("$PORT_FLUA" "$PKG_DIR" --once)"
if [ "$PKG_OUT" = $'PKG_OK	42	b,a' ]; then
    echo "PASS [multifile_pkg_const_close]"
    PASS=$((PASS + 1))
else
    echo "FAIL [multifile_pkg_const_close]: $PKG_OUT"
    FAIL=$((FAIL + 1))
fi

if "$PORT_FLUA" -e 'local c <const> = 1; c = 2' 2>/dev/null; then
    echo "FAIL [const_reject]: allowed reassigning <const>"
    FAIL=$((FAIL + 1))
else
    echo "PASS [const_reject]"
    PASS=$((PASS + 1))
fi

echo "=== Section 4: AOT Compilation (--aot_out) ==="
"$PORT_FLUA" "$PKG_DIR" --aot_out="$TMP_DIR/pkg_aot_bin"
AOT_OUT="$("$TMP_DIR/pkg_aot_bin")"
if [ "$AOT_OUT" = $'PKG_OK	42	b,a' ]; then
    echo "PASS [aot_standalone_binary]"
    PASS=$((PASS + 1))
else
    echo "FAIL [aot_standalone_binary]: $AOT_OUT"
    FAIL=$((FAIL + 1))
fi

echo "=== Section 5: Public C Embedding API (test_embed.c + libfakelua_cc.a) ==="
gcc -O2 -rdynamic -I"$PORT_DIR/include" "$SCRIPT_DIR/test_embed.c" "$PORT_LIB" -lm -ldl -lpthread -o "$TMP_DIR/test_embed"
EMBED_OUT="$("$TMP_DIR/test_embed")"
if echo "$EMBED_OUT" | grep -q "EMBED_C_API_OK"; then
    echo "PASS [c_embedding_api]"
    PASS=$((PASS + 1))
else
    echo "FAIL [c_embedding_api]: $EMBED_OUT"
    FAIL=$((FAIL + 1))
fi

echo "=== Section 6: Repository test/lua/ Sweep (algo, utf8, math) ==="
SWEEP_OUT="$("$PORT_FLUA" -e '
dofile("'"$REPO_ROOT"'/test/lua/algo/fibonacci.lua")
assert(test(10) == 55, "fib(10)")
dofile("'"$REPO_ROOT"'/test/lua/algo/gcd.lua")
assert(test_gcd(48, 18) == 6, "gcd")
dofile("'"$REPO_ROOT"'/test/lua/algo/collatz.lua")
assert(collatz_len(27) == 112, "collatz")
dofile("'"$REPO_ROOT"'/test/lua/utf8/test_utf8_len.lua")
assert(test_utf8_len() == 6000, "utf8_len")
dofile("'"$REPO_ROOT"'/test/lua/utf8/test_utf8_offset.lua")
assert(test_utf8_offset() == 6000, "utf8_offset")
dofile("'"$REPO_ROOT"'/test/lua/utf8/test_utf8_codes.lua")
assert(test_utf8_codes() == 6000, "utf8_codes")
print("REPO_TEST_SWEEP_OK")
')"
if [ "$SWEEP_OUT" = "REPO_TEST_SWEEP_OK" ]; then
    echo "PASS [repo_test_lua_sweep]"
    PASS=$((PASS + 1))
else
    echo "FAIL [repo_test_lua_sweep]: $SWEEP_OUT"
    FAIL=$((FAIL + 1))
fi

echo "=== Phase 2 Parity Summary: $PASS passed, $FAIL failed ==="
[ "$FAIL" -eq 0 ]
