-- Specialized math parameter reassignment widening regression tests.

-- 1. Chained multiply-add on multiple int math params (mirrors apply_tactic_weather_river).
function apply_multipliers(asa, aha, abrk, dsa)
    asa = asa * 1.25
    aha = aha * 1.1 + 0.5
    abrk = abrk * 0.75
    dsa = dsa * 1.5 + asa
    return asa + aha + abrk + dsa
end

-- 2. Conditional branch widening (int -> float).
function branch_widen(x, cond)
    if cond then
        x = x * 1.5
    end
    return x
end

-- 3. Loop widening including loop-carried use before assignment.
function loop_widen(x)
    for i = 1, 3 do
        x = x * 1.5
    end
    return x
end

function loop_use_before_widen(x)
    local s = 0
    for i = 1, 3 do
        s = s + x
        x = x * 1.5
    end
    return s
end

-- 4. Widening to non-numeric (string, nil, table) from int or float entry.
function widen_to_string(x, flag)
    x = x + 1
    if flag then
        x = "done"
    end
    return x
end

function widen_to_nil(x, flag)
    x = x * 2
    if flag then
        x = nil
    end
    return x
end

function widen_to_table(x)
    local n = x + 1
    x = { v = n }
    return x.v
end

-- 5. Collision safety: x alongside x_in, and user identifier __fl_param_x.
function collide_with_in_suffix(x, x_in)
    x = x * 1.25
    x_in = x_in * 1.5
    return x + x_in
end

function collide_with_fl_prefix(x, __fl_param_x)
    x = x * 1.25
    return x + __fl_param_x
end

-- 6. Unmodified param and inner-block shadow must NOT widen outer param.
function unchanged_param(x)
    local y = x + 1
    do
        local x = 1.5
        y = y + math.floor(x)
    end
    return y + x
end

-- 7. Recursive specialized function that widens its math param.
function rec_scale(x, n)
    if n <= 0 then
        return x
    end
    x = x * 1.5
    return rec_scale(x, n - 1)
end

-- 8. Specialized math param widened to T_DYNAMIC via non-numeric runtime value.
function widen_to_dynamic(x, dyn_val, flag)
    x = x + 1
    if flag then
        x = dyn_val
    end
    return x
end
