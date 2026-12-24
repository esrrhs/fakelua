function f()
    local t = { 1, 2 }
    return pcall(table.concat, t, "-")
end
