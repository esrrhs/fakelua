
        function nested_multi_elseif(n)
            if n < 0 then return 0 elseif n > 0 then return n, n + 1 end
            return 0
        end
        function nested_multi_else(n)
            if n < 0 then return 0 else return n, n + 1 end
        end
        function nested_multi_while(n)
            while n > 0 do return n, n + 1 end
            return 0
        end
        function nested_multi_repeat(n)
            repeat return n, n + 1 until true
        end
        function nested_multi_numeric_for(n)
            for i = 1, n do return n, n + 1 end
            return 0
        end
        function nested_multi_generic_for(n)
            for _, value in ipairs({n}) do return value, value + 1 end
            return 0
        end
        function nested_multi_do(n)
            do return n, n + 1 end
        end
        function nested_multivalue_contracts()
            local a, b = nested_multi_elseif(1) assert(a == 1 and b == 2)
            a, b = nested_multi_else(1) assert(a == 1 and b == 2)
            a, b = nested_multi_while(1) assert(a == 1 and b == 2)
            a, b = nested_multi_repeat(1) assert(a == 1 and b == 2)
            a, b = nested_multi_numeric_for(1) assert(a == 1 and b == 2)
            a, b = nested_multi_generic_for(1) assert(a == 1 and b == 2)
            a, b = nested_multi_do(1) assert(a == 1 and b == 2)
            local x, y = table.unpack({3, 4, 5}, 2)
            assert(x == 4 and y == 5)
            repeat until true
            return 1
        end
    