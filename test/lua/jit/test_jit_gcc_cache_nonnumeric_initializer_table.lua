
        local text = cache_load_seed()
        local config = {name=text, enabled=true}
        function cache_read_seed() return config.name end
    