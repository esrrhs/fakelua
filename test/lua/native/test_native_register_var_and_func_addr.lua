
function test_native_var()
    local t = cov_make_tbl()
    if t.a ~= 1 then return 1 end
    local n = cov_nil_cb()
    if n ~= nil then return 2 end
    return 0
end
