function live_wrapper_factory() return mysql.connect({host = "127.0.0.1", user = "root"}, "unused_callback") end
