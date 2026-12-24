
            local store, load_val = (function()
                local box = { tag = "init", n = 0 }
                return function(v) box = v end, function() return box end
            end)()

            function save_runtime_table(prefix, num)
                local nested = { label = prefix .. "_inner", val = num + 10 }
                local fn = function(delta)
                    return nested.val + delta
                end
                store({ msg = prefix .. "_outer", sub = nested, cb = fn })
                return 1
            end

            function read_saved_table()
                local t = load_val()
                return t.msg .. ":" .. t.sub.label .. ":" .. tostring(t.cb(5))
            end
        