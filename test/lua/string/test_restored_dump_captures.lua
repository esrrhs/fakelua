
        package "main"
        function test_restored_dump_captures()
            local special = "a\\b\"c\nd\re\000\001\200"
            local text_capture = function() return special end
            local dumped_text = string.dump(text_capture)
            local read_text = load(dumped_text .. "return x")
            if type(read_text) ~= "function" then return -1 end
            if read_text() ~= special then return -2 end
            local plain = "plain-text"
            local plain_capture = function() return plain end
            if load(string.dump(plain_capture) .. "return x")() ~= plain then return -3 end
            local n, f, b = 7, 2.5, false
            local mixed = function() return n + f + (b and 1 or 0) end
            if load(string.dump(mixed) .. "return x")() ~= 7 then return -4 end
            local ok, via_pcall = pcall(read_text)
            if not ok or via_pcall ~= special then return -5 end
            return 1
        end
    