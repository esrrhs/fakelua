
package "OsTmp"
function test_tmpname()
    local a = os.tmpname()
    local b = os.tmpname()
    if type(a) ~= "string" or #a == 0 then return -1 end
    if a == b then return -2 end
    return 1
end
