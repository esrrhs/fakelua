
function dot_floats()
    if .5 ~= 0.5 then return 1 end
    if 1. ~= 1.0 then return 2 end
    if .5e2 ~= 50.0 then return 3 end
    if 1.e2 ~= 100.0 then return 4 end
    if -.5 ~= -0.5 then return 5 end
    if -1. ~= -1.0 then return 6 end
    if 0x.8 ~= 0.5 then return 7 end
    if 0x1. ~= 1.0 then return 8 end
    if 0x.8p2 ~= 2.0 then return 9 end
    if 0x1.p2 ~= 4.0 then return 10 end
    if math.type(.5) ~= "float" then return 11 end
    if math.type(1.) ~= "float" then return 12 end
    if (1. .. "x") ~= "1.0x" then return 13 end
    if ("a" .. 5) ~= "a5" then return 14 end
    return 0
end
