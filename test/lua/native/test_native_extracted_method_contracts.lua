
        function extracted_method_contracts()
            local owner = get_global_obj("extracted_method_owner")
            local method = owner.echo
            assert(method(17) == 17)
            assert(method(owner, 19) == 19)
            owner[2] = nil
            assert(owner[2] == nil)
            del_global_obj("extracted_method_owner")
            assert(not pcall(function() return method(21) end))
            assert(owner.not_an_object == nil)
            owner.new_field = 1
            assert(owner.new_field == nil)
            local count = 0
            for key, value in pairs(owner) do count = count + 1 end
            assert(count == 0)
            assert(not pcall(function() new_native_obj(nil, "invalid", "invalid") end))
            return 1
        end
    