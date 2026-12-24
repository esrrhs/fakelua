
        package "main"
        function test_crypto_base64_single_symbol()

            if pcall(function() return crypto.base64_decode("A") end) then return -1 end
            if pcall(function() return crypto.base64_decode("Zm9vY") end) then return -2 end

            return 1
        end
    