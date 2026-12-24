
--[=[comment with ]] and a[1]]=]
function long_strings()
    local s1 = [[hello]]
    if s1 ~= "hello" then return 1 end
    local s2 = [=[hello]=]
    if s2 ~= "hello" then return 2 end
    local s3 = [==[a[=[b]=]c]==]
    if s3 ~= "a[=[b]=]c" then return 3 end
    local s4 = [=[a[1]]=]
    if s4 ~= "a[1]" then return 4 end
    local s5 = [=[a[1]]]=]
    if s5 ~= "a[1]]" then return 5 end
    local s6 = [==[a]=]==]
    if s6 ~= "a]=" then return 6 end
    local s7 = [[a]b]]
    if s7 ~= "a]b" then return 7 end
    local s8 = [[
hello]]
    if s8 ~= "hello" then return 8 end
    local s9 = [[

hello]]
    if s9 ~= "\nhello" then return 9 end
    return 0
end
