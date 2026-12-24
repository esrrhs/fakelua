
            function churn_arena()
                local acc = ""
                for i = 1, 64 do
                    local tmp = { a = tostring(i) .. "_overwrite_temp_arena", b = i * 3 }
                    acc = tmp.a
                end
                return #acc
            end
        