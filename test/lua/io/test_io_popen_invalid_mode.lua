
        function invalid_pipe_mode_contract()
            local file, message = io.popen("unused_command", "invalid-mode")
            assert(file == nil and type(message) == "string" and #message > 0)
            return 1
        end
    