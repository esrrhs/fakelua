function live_wrapper_factory() return redis.connect({host = "127.0.0.1", port = 6379}, "unused_callback") end
