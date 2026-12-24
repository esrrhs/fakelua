
package "CryptoErr"
function test_errors()
    local bad_alg1 = pcall(function() return crypto.hash("no_such_digest", "abc") end)
    local bad_alg2 = pcall(function() return crypto.hmac("no_such_digest", "k", "abc") end)
    local bad_key = pcall(function() return crypto.aes_encrypt("short", "1234567890123456", "hello") end)
    local bad_iv = pcall(function() return crypto.aes_encrypt("1234567890123456", "short", "hello") end)
    local bad_dec = pcall(function() return crypto.aes_decrypt("1234567890123456", "1234567890123456", "not_a_block") end)
    local bad_evp = pcall(function() return crypto.encrypt("no-such-cipher", "1234567890123456", "1234567890123456", "hi") end)
    local bad_hex = pcall(function() return crypto.from_hex("zz") end)
    if bad_alg1 or bad_alg2 or bad_key or bad_iv or bad_dec or bad_evp or bad_hex then
        return -1
    end
    return 1
end
