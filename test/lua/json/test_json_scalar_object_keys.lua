
        package "main"
        function test_json_scalar_object_keys()
            local mixed = json.decode('{"a": 1}')
            mixed[0] = "zero"
            mixed[true] = "yes"
            mixed[2.5] = "half"
            local encoded = json.encode(mixed)
            if string.find(encoded, '"0":"zero"', 1, true) == nil then return -1 end
            if string.find(encoded, '"true":"yes"', 1, true) == nil then return -2 end
            if string.find(encoded, '"2.5":"half"', 1, true) == nil then return -3 end
            local decoded = json.decode(encoded)
            if decoded["0"] ~= "zero" or decoded["true"] ~= "yes" or decoded.a ~= 1 then return -4 end
            return 1
        end
    