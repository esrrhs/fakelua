function f()
    repeat
        continue
        local function g() return 1 end
    until g ~= nil
end
