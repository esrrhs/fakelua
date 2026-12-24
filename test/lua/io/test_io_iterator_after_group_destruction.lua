
        function io_iterator_factory()
            local file = io.tmpfile()
            assert(file:write("line\n"))
            assert(file:seek("set", -1) == nil)
            file:seek("set", 0)
            io.input(file)
            return file, file:lines()
        end
        function io_standard_close_contracts()
            assert(io.stdin:close() and io.stdout:close() and io.stderr:close())
            assert(not pcall(function() return io.read("invalid-format") end))
            local pending = io.popen("echo io_lifecycle", "r")
            assert(pending ~= nil)
            return 1
        end
    