
package "PatternPositionCapture"
function run_position_capture()
    if string.match("abc", "()%1") ~= 1 then return -1 end
    if string.match("abc", "()a%1") ~= nil then return -2 end
    if string.match("abc", "a()b%1") ~= nil then return -3 end
    local pos = string.match("abc", "a()")
    if pos ~= 2 then return -4 end
    return 1
end
