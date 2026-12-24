
                    function test_legacy_abi_table()
                        local value = legacy_abi_table()
                        assert(value.ab == 42)
                        assert(value.bA == nil and value.zz == nil)
                        value.ab = 99
                        assert(value.ab == 99)
                        return 1
                    end
                