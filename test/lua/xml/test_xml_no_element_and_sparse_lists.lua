
        package "main"
        function test_xml_document_shapes()
            local ok_comment, only_comment = pcall(function() return xml.decode("<!-- just a comment -->") end)
            if ok_comment and type(only_comment) ~= "table" then return -1 end
            local ok_decl, decl_only = pcall(function() return xml.decode("<?xml version=\"1.0\"?>") end)
            if ok_decl and type(decl_only) ~= "table" then return -2 end
            local sparse = xml.encode({root = {[1] = "a", [3] = "b"}})
            if type(sparse) ~= "string" then return -3 end
            local zero_key = xml.encode({root = {[0] = "z", name = "n"}})
            if type(zero_key) ~= "string" then return -4 end
            local big_key = xml.encode({root = {[2000000] = "big"}})
            if type(big_key) ~= "string" then return -5 end
            local bool_val = xml.encode({root = {flag = false, fn_text = "x"}})
            if string.find(bool_val, "false", 1, true) == nil then return -6 end
            local with_comment = xml.decode("<root><!-- c --><?pi data?><child>v</child></root>")
            if type(with_comment) ~= "table" then return -7 end
            return 1
        end
    