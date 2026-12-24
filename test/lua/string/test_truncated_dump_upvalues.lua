
        package "main"
        function test_truncated_dump_upvalues()
            local special = "some captured text"
            local text_capture = function() return special end
            local dumped_text = string.dump(text_capture)
            -- header (7 bytes) + type byte, cut before the string length/payload
            local cut_text = string.sub(dumped_text, 1, 8) .. "return x"
            local ok1, r1 = pcall(function() local f = load(cut_text) return f and f() end)
            print("CUT TEXT", ok1, r1)
            local n = 7
            local int_capture = function() return n end
            local dumped_int = string.dump(int_capture)
            local t = string.byte(dumped_int, 8)
            local unknown = string.sub(dumped_int, 1, 7) .. string.char(99) .. string.sub(dumped_int, 9) .. "return x"
            local ok2, r2 = pcall(function() local f = load(unknown) return f and f() end)
            print("UNKNOWN", t, ok2, r2)
            local cut_int = string.sub(dumped_int, 1, 9) .. "return x"
            local ok3, r3 = pcall(function() local f = load(cut_int) return f and f() end)
            print("CUT INT", ok3, r3)
            local bad_len = string.sub(dumped_text, 1, 8) .. string.char(255, 255, 255, 127) .. "ab" .. "return x"
            local ok4, r4 = pcall(function() local f = load(bad_len) return f and f() end)
            print("BAD LEN", ok4, r4)
            return 1
        end
    