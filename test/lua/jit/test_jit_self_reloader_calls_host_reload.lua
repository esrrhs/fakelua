
            function self_reloader()
                local before = 40
                local added = host_reload_fn()
                return before + added
            end
        