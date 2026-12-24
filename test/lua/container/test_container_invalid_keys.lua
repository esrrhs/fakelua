
        package "main"
        function test_container_invalid_keys()

            local m = container.map()
            if pcall(function() m:set({}, 1) end) then return -1 end
            if pcall(function() m:set(function() end, 1) end) then return -2 end
            local s = container.set()
            if pcall(function() s:insert({}) end) then return -3 end
            m:set("a", 1)
            if m:get("missing") ~= nil then return -4 end

            return 1
        end
    