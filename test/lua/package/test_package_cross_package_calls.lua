
function use_packages()
    if Left.add(2, 3) ~= 5 then return 1 end
    if Right.add(5, 1) ~= 4 then return 2 end
    if Mid.add(3, 4) ~= 12 then return 3 end
    return 0
end
