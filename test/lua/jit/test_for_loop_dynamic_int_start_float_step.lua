-- Dynamic numeric for-loop whose start is an integer and whose step is a float.
-- The CVar loop path converts start/limit/step to float by assigning each
-- control CVar from an expression that reads the same CVar, so the conversion
-- must observe the value before the CVar's type is changed to float.
-- helper() keeps start/limit/step T_DYNAMIC so the CVar loop path is selected.
-- a=1, b=3, c=0.5 => i = 1, 1.5, 2, 2.5, 3 => sum = 10.0, count = 5
-- a=3, b=1, c=-0.5 => i = 3, 2.5, 2, 1.5, 1 => sum = 10.0, count = 5
function helper(x)
    return x
end

function test_int_start_float_step()
    local sum = 0.0
    local count = 0
    for i = helper(1), helper(3), helper(0.5) do
        sum = sum + i
        count = count + 1
    end
    return sum, count
end

function test_int_start_negative_float_step()
    local sum = 0.0
    local count = 0
    for i = helper(3), helper(1), helper(-0.5) do
        sum = sum + i
        count = count + 1
    end
    return sum, count
end
