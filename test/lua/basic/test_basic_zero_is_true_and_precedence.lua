
function truth_and_prec()
    if not 0 then return 1 end
    if not (not false) then return 2 end
    if nil then return 3 end
    if false then return 4 end
    local a, b, c, d = 2, 5, 9, 4
    if a + b % 7 ~= 7 then return 5 end
    if a * b + c // d ~= 12 then return 6 end
    if 2 ^ 3 ^ 2 ~= 512 then return 7 end
    if ("a" .. "b" .. "c") ~= "abc" then return 8 end
    if (1 | 2 & 1) ~= 1 then return 9 end
    return 0
end
