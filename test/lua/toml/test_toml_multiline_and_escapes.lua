
package "TomlEdge"
function test_multiline_and_escapes()
    local src = "# header comment\n"
        .. "s1 = \"hello \\\"world\\\"\"\n"
        .. "s2 = '''line1\nline2'''\n"
        .. "s3 = \"\"\"multi\n\\\"quoted\\\"\"\"\"\n"
        .. "s4 = 'literal'\n"
        .. "arr = [1, 2, 3]\n"
    local t = toml.decode(src)
    if t.s1 ~= 'hello "world"' then return -1 end
    if t.s2 ~= "line1\nline2" then return -2 end
    if t.s4 ~= "literal" then return -3 end
    if #t.arr ~= 3 then return -4 end
    return 1
end
