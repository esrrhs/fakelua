function test_os_date_validation()
    local ok_bad_spec, err_bad_spec = pcall(function() return os.date("%Q", 0) end)
    if ok_bad_spec then return -1 end
    if type(err_bad_spec) ~= "string" then return -2 end

    local ok_trailing_pct, err_trailing_pct = pcall(function() return os.date("prefix%", 0) end)
    if ok_trailing_pct then return -3 end
    if type(err_trailing_pct) ~= "string" then return -4 end

    local ok_oob_utc, err_oob_utc = pcall(function() return os.date("!%Y", 9223372036854775807) end)
    if ok_oob_utc then return -5 end
    if type(err_oob_utc) ~= "string" then return -6 end

    local ok_oob_tbl, err_oob_tbl = pcall(function() return os.date("!*t", 9223372036854775807) end)
    if ok_oob_tbl then return -7 end
    if type(err_oob_tbl) ~= "string" then return -8 end

    -- Valid specifiers including %% and !UTC still work
    local valid = os.date("!%Y-%m-%d%%", 0)
    if valid ~= "1970-01-01%" then return -9 end

    return 1
end
