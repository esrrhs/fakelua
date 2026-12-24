
            local secret = 70
            local exported = function(x) return x + secret end
            function install_exported()
                return exported(7)
            end
        