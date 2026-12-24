
function utf8_escapes()
    if #"\u{0}" ~= 1 or string.byte("\u{0}") ~= 0 then return 1 end
    if "\u{41}" ~= "A" then return 2 end
    if "\u{0000000000000041}" ~= "A" then return 3 end
    if string.byte("\u{7f}") ~= 0x7f then return 4 end
    local s80 = "\u{80}"
    if #s80 ~= 2 or string.byte(s80, 1) ~= 0xc2 or string.byte(s80, 2) ~= 0x80 then return 5 end
    local s7ff = "\u{7ff}"
    if #s7ff ~= 2 or string.byte(s7ff, 1) ~= 0xdf or string.byte(s7ff, 2) ~= 0xbf then return 6 end
    local s800 = "\u{800}"
    if #s800 ~= 3 or string.byte(s800, 1) ~= 0xe0 or string.byte(s800, 2) ~= 0xa0 or string.byte(s800, 3) ~= 0x80 then return 7 end
    if "\u{4e2d}" ~= utf8.char(0x4e2d) then return 8 end
    local sd800 = "\u{d800}"
    if #sd800 ~= 3 or string.byte(sd800, 1) ~= 0xed or string.byte(sd800, 2) ~= 0xa0 or string.byte(sd800, 3) ~= 0x80 then return 9 end
    if "\u{1f600}" ~= utf8.char(0x1f600) then return 10 end
    if "\u{10ffff}" ~= utf8.char(0x10ffff) then return 11 end
    local s110000 = "\u{110000}"
    if #s110000 ~= 4 or string.byte(s110000, 1) ~= 0xf4 or string.byte(s110000, 2) ~= 0x90 then return 12 end
    local smax = "\u{7fffffff}"
    if #smax ~= 6 or string.byte(smax, 1) ~= 0xfd or string.byte(smax, 6) ~= 0xbf then return 13 end
    if "\x41\u{42}\067" ~= "ABC" then return 14 end
    return 0
end
