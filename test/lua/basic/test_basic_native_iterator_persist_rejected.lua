-- 原生迭代器闭包持有临时 arena 状态指针，写入持久化 const 上值盒必须被拒绝
local function make_const_box()
    local slot = nil
    return function(v)
        slot = v
        return slot
    end
end

local store_in_const_box = make_const_box()

local function expect_persist_err(fn)
    local ok, err = pcall(fn)
    if ok then
        return false
    end
    return string.find(tostring(err), "cannot persist native iterator closure", 1, true) ~= nil
end

function test_native_iterator_persist_rejected()
    -- 1. pairs / ipairs / string.gmatch / utf8.codes 直接写入 const 上值盒均报错
    if not expect_persist_err(function()
        local it = pairs({ a = 1, b = 2 })
        store_in_const_box(it)
    end) then
        return 1
    end

    if not expect_persist_err(function()
        local it = ipairs({ 10, 20, 30 })
        store_in_const_box(it)
    end) then
        return 2
    end

    if not expect_persist_err(function()
        local it = string.gmatch("a,b,c", "[^,]+")
        store_in_const_box(it)
    end) then
        return 3
    end

    if not expect_persist_err(function()
        local it = utf8.codes("abc")
        store_in_const_box(it)
    end) then
        return 4
    end

    -- 2. 包裹在 table 里写入 const 上值盒同样被递归拦截
    if not expect_persist_err(function()
        local it = string.gmatch("x y", "%S+")
        store_in_const_box({ iter = it })
    end) then
        return 5
    end

    -- 3. 包裹在普通 Lua 闭包上值里写入 const 上值盒同样被递归拦截
    if not expect_persist_err(function()
        local it = pairs({ k = 9 })
        store_in_const_box(function() return it() end)
    end) then
        return 6
    end

    -- 4. 常规局部迭代不受影响
    local psum = 0
    for k, v in pairs({ a = 3, b = 4 }) do
        psum = psum + v
    end
    if psum ~= 7 then
        return 7
    end

    local isum = 0
    for i, v in ipairs({ 10, 20, 30 }) do
        isum = isum + i * v
    end
    if isum ~= 140 then
        return 8
    end

    local gcnt = 0
    for w in string.gmatch("one two three", "%a+") do
        gcnt = gcnt + 1
    end
    if gcnt ~= 3 then
        return 9
    end

    local ucnt = 0
    for _, cp in utf8.codes("hi!") do
        ucnt = ucnt + 1
    end
    if ucnt ~= 3 then
        return 10
    end

    return 100
end
