
package "PatternOptionalBacktrack"
function run_optional_backtrack()
    if string.match("a", "a?a") ~= "a" then return -1 end
    if string.match("ab", "a?ab") ~= "ab" then return -2 end
    if string.match("xa", ".?a") ~= "xa" then return -3 end
    local i, j = string.find("ba", "b?a")
    if i ~= 1 or j ~= 2 then return -4 end
    return 1
end
