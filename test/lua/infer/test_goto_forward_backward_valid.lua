
package "GotoValid"
function run_goto()
    local sum = 0
    local i = 1
    ::loop::
    if i > 4 then goto done end
    sum = sum + i
    i = i + 1
    goto loop
    ::done::
    return sum
end
