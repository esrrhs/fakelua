
                local other = 1000
                local f = function(y) return y + other end
                function self_reloader()
                    return f(9)
                end
            