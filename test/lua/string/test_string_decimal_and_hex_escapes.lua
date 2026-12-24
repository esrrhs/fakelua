
function escapes()
    if string.byte("\033") ~= 33 then return 1 end
    if string.byte("\027") ~= 27 then return 2 end
    if string.byte("\x1b") ~= 27 then return 3 end
    if string.byte("\x1B") ~= 27 then return 4 end
    return 0
end
