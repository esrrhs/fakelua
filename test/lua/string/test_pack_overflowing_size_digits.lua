
        package "main"
        function test_pack_overflowing_sizes()
            local huge = "99999999999999999999999999"
            local bigger = "99999999999999999999999999999999999999999999"
            local cases = {
                function() return string.pack("i" .. huge, 1) end,
                function() return string.pack("c" .. bigger, "a") end,
                function() return string.pack("!" .. bigger .. "i4", 1) end,
                function() return string.unpack("i" .. huge, "abcdefgh") end,
                function() return string.unpack("c" .. bigger, "abcdefgh") end,
                function() return string.packsize("i" .. huge) end,
                function() return string.packsize("c" .. bigger) end,
            }
            local hits = 0
            for i, f in ipairs(cases) do
                local ok, err = pcall(f)
                print("PACKSIZE", i, ok, err)
                if not ok and string.find(tostring(err), "out of limits", 1, true) then hits = hits + 1 end
            end
            return hits
        end
    