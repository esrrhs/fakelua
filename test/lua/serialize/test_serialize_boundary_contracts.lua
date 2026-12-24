
        function serialization_boundary_contracts()
            local unsupported = function() return 1 end
            for _, encode in ipairs({function(v) return serialize.encode(v) end, function(v) return serialize.text_encode(v) end, function(v) return serialize.xml_encode(v) end}) do
                local ok, message = pcall(encode, unsupported)
                assert(not ok and string.find(message, "unsupported", 1, true))
            end
            local deep = {}
            local cursor = deep
            for i = 1, 65 do local child = {} cursor.next = child cursor = child end
            for _, encode in ipairs({function(v) return serialize.encode(v) end, function(v) return serialize.text_encode(v) end, function(v) return serialize.xml_encode(v) end}) do
                local ok, message = pcall(encode, deep)
                assert(not ok and string.find(message, "nesting too deep", 1, true))
            end
            assert(not pcall(function() return serialize.xml_decode("<not-an-archive>") end))
            local xml = serialize.xml_encode(7)
            local unknown, replacements = string.gsub(xml, "<kind>2</kind>", "<kind>99</kind>")
            assert(replacements == 1)
            local ok, message = pcall(function() return serialize.xml_decode(unknown) end)
            assert(not ok and string.find(message, "unknown kind", 1, true))
            return 1
        end
    