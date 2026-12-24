
        package "main"
        function test_load_escaped_upvalue()
            local special = "a\\b\"c\nd\re\000\001"
            local make = load("local s = ...\nreturn function() return s end")
            if make == nil then return -1 end
            local fn = make(special)
            if type(fn) ~= "function" then return -2 end
            local out = fn() .. '_ok'
            if out ~= special .. '_ok' then return -3 end
            if string.sub(out, -3) ~= "_ok" then return -4 end
            if #out ~= #special + 3 then return -5 end
            local lit = load("return function() return \"x\\ny\" end")
            if lit == nil then return -6 end
            if lit()() ~= "x\ny" then return -7 end
            return 1
        end
    