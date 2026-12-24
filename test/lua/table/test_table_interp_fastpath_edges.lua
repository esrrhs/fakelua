
local const_arr = { 10, 20, 30, 40, 50 }
local const_rec = { x = 7, y = 8, ab = 9 }

function test_fastpath_edges()
    -- 1. Const table reads (arr_ and quick_data_)
    assert(const_arr[1] == 10 and const_arr[5] == 50 and const_arr[6] == nil)
    assert(const_arr[0] == nil and const_arr[-1] == nil)
    assert(const_rec.x == 7 and const_rec.y == 8 and const_rec.ab == 9)
    assert(const_rec.bA == nil and const_rec.missing == nil)

    -- 2. Dense arr_ sequential append across cap growths (4 -> 8 -> 16 -> 32) + #t tracking
    local a = {}
    for i = 1, 20 do
        a[i] = i * 3
        assert(#a == i)
    end
    assert(a[1] == 3 and a[20] == 60 and a[21] == nil)
    -- In-bounds overwrite keeps #a intact
    a[5] = 500
    assert(a[5] == 500 and #a == 20)
    -- Writing nil at arr_size_ + 1 must not grow arr_size_ or change #a
    a[21] = nil
    assert(#a == 20 and a[21] == nil)
    -- Nil deletion inside arr_ shrinks #a; appending at arr_size_ + 1 must not advance #a past hole
    a[10] = nil
    assert(a[10] == nil and #a == 9)
    a[21] = 63
    assert(a[21] == 63 and #a == 9)
    -- Refilling hole restores full #a
    a[10] = 30
    assert(a[10] == 30 and #a == 21)

    -- 3. Float keys aliasing int keys (1.0, 2.0, -0.0) + non-integer float keys (1.5)
    local f = { 100, 200 }
    assert(f[1.0] == 100 and f[2.0] == 200)
    f[1.0] = 101
    assert(f[1] == 101 and f[1.0] == 101)
    f[-0.0] = 55
    assert(f[0] == 55 and f[-0.0] == 55)
    f[1.5] = 15
    assert(f[1.5] == 15 and f[1] == 101)

    -- 4. Negative / zero / OOB / extreme int keys in quick_data_
    local q = {}
    assert(q[0] == nil and q[-1] == nil and q[100] == nil)
    q[0] = 11
    q[-1] = 22
    q[1000] = 33
    q[math.mininteger] = 44
    q[math.maxinteger] = 55
    assert(q[0] == 11 and q[-1] == 22 and q[1000] == 33)
    assert(q[math.mininteger] == 44 and q[math.maxinteger] == 55)
    assert(q[1] == nil and q[-2] == nil)
    q[-1] = nil
    assert(q[-1] == nil and q[0] == 11)

    -- 5. quick_data_ StringId hits, misses, djb2 collisions ("ab" vs "bA"), dynamic String aliasing, and 8 -> 9 rehash
    local s = {}
    assert(s.ab == nil and s.bA == nil)
    s.ab = 1
    assert(s.ab == 1 and s.bA == nil and s.zz == nil)
    s.bA = 2
    assert(s.ab == 1 and s.bA == 2 and s.zz == nil)
    s.ab = 10
    assert(s.ab == 10 and s.bA == 2)
    s.ab = nil
    assert(s.ab == nil and s.bA == 2)

    local dyn = {}
    local kdyn = "he" .. "llo"
    dyn[kdyn] = 123
    assert(dyn.hello == 123)
    dyn.hello = 456
    assert(dyn[kdyn] == 456 and dyn.hello == 456)
    local cnt = 0
    for _, _ in pairs(dyn) do cnt = cnt + 1 end
    assert(cnt == 1)
    dyn[kdyn] = 789
    assert(dyn.hello == 789)

    local grow = {}
    grow.k1 = 1
    grow.k2 = 2
    grow.k3 = 3
    grow.k4 = 4
    grow.k5 = 5
    grow.k6 = 6
    grow.k7 = 7
    grow.k8 = 8
    grow.k9 = 9
    grow.k10 = 10
    assert(grow.k1 == 1 and grow.k8 == 8 and grow.k9 == 9 and grow.k10 == 10 and grow.k11 == nil)
    grow.k5 = 55
    assert(grow.k5 == 55)

    -- 6. Self-aliasing GETTABLE (cur = cur.a, idx = map[idx])
    local n3 = { v = 99 }
    local n2 = { a = n3 }
    local n1 = { a = n2 }
    local cur = n1
    while cur.a do cur = cur.a end
    assert(cur.v == 99)
    local map = { 2, 3, 4, 1 }
    local idx = 1
    idx = map[idx]
    idx = map[idx]
    assert(idx == 3)

    -- 7. Boxed locals (exercises InterpreterExecuteT<true>)
    local boxed_t = { 5, 6, 7, p = 10 }
    local boxed_k = 2
    local function bump()
        boxed_t[boxed_k] = boxed_t[boxed_k] + 1
        boxed_t.p = boxed_t.p + boxed_t[1]
        boxed_t.q = 42
        return boxed_t[boxed_k] + boxed_t.p + boxed_t.q
    end
    assert(bump() == (7 + 15 + 42))

    -- 8. ABI spec table read (spec_count > 0) and NativeObject spec table (spec_get/spec_set != nil, spec_count == 0)
    if check_abi_spec() ~= 0 then
        local sp = get_abi_spec_table()
        assert(sp[1] == 77 and sp.tag == 88 and sp.none == nil)
    end
    local nsp = get_native_spec_table()
    assert(nsp.x == 111 and nsp.missing == nil)
    nsp.x = 333
    nsp.y = 444
    assert(nsp.x == 333 and nsp.y == 444)

    return 1
end
