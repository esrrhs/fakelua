
        package "main"
        function test_xml_scalar_root_values()
            local s = xml.encode({root = "hello"})
            if string.find(s, "<root>hello</root>", 1, true) == nil then return -1 end
            s = xml.encode({root = 42})
            if string.find(s, "<root>42</root>", 1, true) == nil then return -2 end
            s = xml.encode({root = 2.5})
            if string.find(s, "2.5", 1, true) == nil then return -3 end
                        s = xml.encode({root = {child = function() end, other = "x"}})
            if type(s) ~= "string" then return -4 end
            s = xml.encode({root = {list = {1, 2}, names = {first = "a", second = "b"}}})
            if string.find(s, "names", 1, true) == nil then return -5 end
            s = xml.encode({alpha = "a", beta = "b"})
            if string.find(s, "<root>", 1, true) == nil then return -6 end
            s = xml.encode(function() end)
            if string.find(s, "<root", 1, true) == nil then return -7 end
            return 1
        end
    