
function crlf_long()
    local a = [[
hi]]
    local b = [[x
yz
w]]
    if a ~= "hi" then return 1 end
    if b ~= "x\ny\nz\nw" then return 2 end
    return 0
end
