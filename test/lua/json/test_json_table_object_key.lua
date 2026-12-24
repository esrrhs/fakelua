
        package "main"
        function test_json_table_key()
            local t = {}
            t[{}] = 1
            t.name = "x"
            local ok, err = pcall(function() return json.encode(t) end)
            if ok then return -1 end
            if not string.find(tostring(err), "unsupported object key type", 1, true) then return -2 end
            return 1
        end
    