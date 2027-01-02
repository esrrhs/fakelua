#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PORT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
REPO_ROOT="$(cd "$PORT_DIR/.." && pwd)"
CPP_FLUA="${CPP_FLUA:-$REPO_ROOT/build/bin/flua}"
JIT_TYPE="${JIT_TYPE:-1}"
CC_FLUA="$PORT_DIR/build/flua"

if [ ! -x "$CPP_FLUA" ]; then
    echo "error: C++ flua binary not found: $CPP_FLUA" >&2
    exit 1
fi

echo "=== Building fakecc_port/build/flua ==="
bash "$PORT_DIR/build.sh"

TMP="$(mktemp -d /tmp/flcc_parity.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

run_parity() {
    local name="$1"
    local script="$2"
    local file="$TMP/${name}.lua"
    printf '%s\n' "$script" > "$file"

    local cpp_out="$TMP/${name}.cpp.out"
    local cc_out="$TMP/${name}.cc.out"

    if ! "$CPP_FLUA" "$file" --once --jit_type=$JIT_TYPE > "$cpp_out" 2>"$TMP/${name}.cpp.err"; then
        echo "[FAIL] $name (C++ flua failed: $(head -n 2 "$TMP/${name}.cpp.err"))"
        FAIL=$((FAIL + 1))
        return
    fi
    if ! "$CC_FLUA" "$file" --once --jit_type=$JIT_TYPE > "$cc_out" 2>"$TMP/${name}.cc.err"; then
        echo "[FAIL] $name (fakecc_port flua failed: $(head -n 2 "$TMP/${name}.cc.err"))"
        FAIL=$((FAIL + 1))
        return
    fi

    if diff -u "$cpp_out" "$cc_out" > "$TMP/${name}.diff"; then
        echo "[PASS] parity: $name"
        PASS=$((PASS + 1))
    else
        echo "[FAIL] parity mismatch: $name"
        cat "$TMP/${name}.diff"
        FAIL=$((FAIL + 1))
    fi
}

run_parity "01_arith_ops" '
package "main"
function init()
    print(1 + 2 * 3, (1 + 2) * 3, 17 // 5, -17 // 5, 17 % 5, -17 % 5)
    print(2 ^ 10, 10 / 4, 10.0, -0.0, 3.5 + 1.5)
    print(0xFF & 0x0F, 0xF0 | 0x0F, 0xAA ~ 0x55, 1 << 10, 1024 >> 3, ~0)
    print(not false, not nil, not 0, not "", true and 42, false or 99, nil or "ok")
    print(1 < 2, 2 <= 2, 3 > 2, 3 >= 4, 1 == 1.0, 1 ~= 2)
    return 0
end
function fini() return 0 end
'

run_parity "02_strings" '
package "main"
function init()
    local a = "hello"
    local b = "world"
    print(a .. " " .. b, #(a .. b), "n=" .. 42)
    local esc = "A\x42\67\t1\n2"
    print(#esc, string.sub(esc, 1, 3))
    local ls = [[line1
line2]]
    print(ls, #ls)
    print(tostring(123), tostring(12.0), tostring(3.25), tostring(true), tostring(nil))
    print(tonumber("42"), tonumber("3.5"), tonumber("ff", 16), tonumber("nope"))
    return 0
end
function fini() return 0 end
'

run_parity "03_tables" '
package "main"
function init()
    local t = {10, 20, 30, a = 1, ["b"] = 2}
    print(#t, t[1], t[3], t.a, t["b"], t.missing)
    table.insert(t, 40)
    table.insert(t, 2, 15)
    print(#t, table.concat(t, ","))
    local x, y, z = table.unpack({7, 8, 9})
    print(x, y, z)
    local sum = 0
    for i, v in ipairs(t) do
        sum = sum + i * v
    end
    print("ipairs_sum=" .. sum)
    local m = {k1 = 10, k2 = 20, k3 = 30}
    local psum = 0
    for k, v in pairs(m) do
        psum = psum + v
    end
    print("pairs_sum=" .. psum)
    m["k4"] = 40
    print(m["k4"], #t, #"abcd")
    return 0
end
function fini() return 0 end
'

run_parity "04_control_flow" '
package "main"
function init()
    local res = 0
    for i = 1, 10 do
        if i % 3 == 0 then
            res = res + i * 10
        elseif i % 2 == 0 then
            res = res + i
        else
            res = res + 1
        end
    end
    local desc = 0
    for i = 10, 1, -2 do
        desc = desc + i
    end
    local w = 1
    while w < 100 do
        w = w * 2
        if w == 64 then break end
    end
    local r = 0
    repeat
        r = r + 3
    until r >= 12
    local g = 0
    goto skip
    g = 999
    ::skip::
    g = g + 7
    local shadow = 1
    do
        local shadow = 2
        g = g + shadow
    end
    print(res, desc, w, r, g, shadow)
    return 0
end
function fini() return 0 end
'

run_parity "05_fib_recursion" '
package "main"
local function fib(n)
    if n < 2 then return n end
    return fib(n - 1) + fib(n - 2)
end
local function multi(x)
    return x, x * 2, x * 3
end
function init()
    print(fib(0), fib(1), fib(10), fib(20))
    local a, b, c = multi(5)
    a, b = b, a
    print(a, b, c)
    local p, q, r, s = 1, multi(4)
    print(p, q, r, s)
    return 0
end
function fini() return 0 end
'

run_parity "06_sieve" '
package "main"
function init()
    local n = 10000
    local is_prime = {}
    for i = 2, n do is_prime[i] = true end
    local i = 2
    while i * i <= n do
        if is_prime[i] then
            for j = i * i, n, i do
                is_prime[j] = false
            end
        end
        i = i + 1
    end
    local count = 0
    local last = 0
    for k = 2, n do
        if is_prime[k] then
            count = count + 1
            last = k
        end
    end
    print("primes=" .. count, "last=" .. last)
    return 0
end
function fini() return 0 end
'

run_parity "07_matmul" '
package "main"
function init()
    local n = 20
    local A = {}
    local B = {}
    local C = {}
    for i = 1, n do
        A[i] = {}
        B[i] = {}
        C[i] = {}
        for j = 1, n do
            A[i][j] = (i * 3 + j) % 7
            B[i][j] = (i + j * 5) % 11
            C[i][j] = 0
        end
    end
    for i = 1, n do
        for k = 1, n do
            local aik = A[i][k]
            for j = 1, n do
                C[i][j] = C[i][j] + aik * B[k][j]
            end
        end
    end
    local total = 0
    for i = 1, n do
        for j = 1, n do
            total = total + C[i][j]
        end
    end
    print("matmul_sum=" .. total, "c11=" .. C[1][1], "cnn=" .. C[n][n])
    return 0
end
function fini() return 0 end
'

run_parity "08_bubble_sort" '
package "main"
function init()
    local n = 200
    local a = {}
    local seed = 12345
    for i = 1, n do
        seed = (seed * 1103515245 + 12345) % 2147483648
        a[i] = seed % 10000
    end
    for i = 1, n - 1 do
        for j = 1, n - i do
            if a[j] > a[j + 1] then
                a[j], a[j + 1] = a[j + 1], a[j]
            end
        end
    end
    local ok = true
    for i = 1, n - 1 do
        if a[i] > a[i + 1] then ok = false end
    end
    print(ok, a[1], a[100], a[n])
    return 0
end
function fini() return 0 end
'

run_parity "09_closures_upvalues" '
package "main"
local function make_counter(start)
    local n = start
    return function(delta)
        n = n + (delta or 1)
        return n
    end
end
function init()
    local c1 = make_counter(10)
    local c2 = make_counter(100)
    print(c1(), c1(5), c2(), c1(), c2(10))
    local fns = {}
    for i = 1, 5 do
        fns[i] = function() return i * i end
    end
    print(fns[1](), fns[2](), fns[3](), fns[4](), fns[5]())
    local function compose(f, g)
        return function(x) return f(g(x)) end
    end
    local h = compose(function(x) return x + 1 end, function(x) return x * 3 end)
    print(h(7))
    return 0
end
function fini() return 0 end
'

run_parity "10_varargs_pcall" '
package "main"
local function vsum(...)
    local n = select("#", ...)
    local s = 0
    for i = 1, n do
        local v = select(i, ...)
        s = s + v
    end
    return n, s
end
function init()
    local cnt, tot = vsum(10, 20, 30, 40)
    print(cnt, tot)
    local ok1, r1 = pcall(function() return 123 end)
    local ok2, r2 = pcall(function() error("boom") end)
    local ok3, r3 = xpcall(function() error("oops") end, function(e) return "caught:" .. tostring(e) end)
    assert(ok1 == true and r1 == 123)
    assert(ok2 == false)
    assert(ok3 == false)
    print(ok1, r1, ok2, ok3)
    return 0
end
function fini() return 0 end
'

# Extra FakeCC port Lua 5.4 raw* / method / metatable + CLI checks
RAW_METH_OUT="$("$CC_FLUA" -e '
local Obj = {}
function Obj:add(x)
    self.v = self.v + x
    return self.v
end
local o = {v = 5, add = Obj.add}
rawset(o, "k", 99)
print(o:add(7), o:add(3), rawget(o, "k"), rawequal(1, 1.0), rawlen("abcd"))
')"
if [ "$RAW_METH_OUT" = "$(printf '12\t15\t99\ttrue\t4')" ]; then
    echo "[PASS] extra: 11_methods_and_rawops"
    PASS=$((PASS + 1))
else
    echo "[FAIL] extra: 11_methods_and_rawops (got: $RAW_METH_OUT)"
    FAIL=$((FAIL + 1))
fi

# Extra FakeCC port Lua 5.4 metatable + CLI checks
META_OUT="$("$CC_FLUA" -e '
local mt = {
    __index = { fallback = 77 },
    __add = function(a, b) return { x = a.x + b.x } end,
    __tostring = function(a) return "Vec(" .. a.x .. ")" end,
    __call = function(a, k) return a.x * k end,
    __len = function(a) return a.x end,
}
local v1 = setmetatable({ x = 10 }, mt)
local v2 = setmetatable({ x = 25 }, mt)
local v3 = setmetatable(v1 + v2, mt)
print(v1.fallback, tostring(v3), v1(4), #v2, getmetatable(v1) == mt)
')"
if [ "$META_OUT" = "$(printf '77\tVec(35)\t40\t25\ttrue')" ]; then
    echo "[PASS] extra: 12_metatables"
    PASS=$((PASS + 1))
else
    echo "[FAIL] extra: 12_metatables (got: $META_OUT)"
    FAIL=$((FAIL + 1))
fi

if "$CC_FLUA" -v | grep -q "fakecc_port" && \
   "$CC_FLUA" -h | grep -q "usage: flua" && \
   "$CC_FLUA" --dump-c -e 'print(1)' | grep -q "__flcc_chunk_entry"; then
    echo "[PASS] extra: 13_cli_flags"
    PASS=$((PASS + 1))
else
    echo "[FAIL] extra: 13_cli_flags"
    FAIL=$((FAIL + 1))
fi

echo "=== Phase 1 Parity Summary: $PASS passed, $FAIL failed ==="
[ "$FAIL" -eq 0 ]
