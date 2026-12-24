
        function child_exit_contracts()
            local output, errors, code = process.run({"sh", "-c", "exit 7"}, {timeout_ms = 1000})
            assert(output == "" and errors == "" and code == 7)
            output, errors, code = process.run({"sh", "-c", "kill -TERM $$"}, {timeout_ms = 1000})
            assert(output == "" and errors == "" and code == 143)
            output, errors, code = process.run({"sh", "-c", "sleep 0.05; kill -TERM $$"}, {timeout_ms = 0})
            assert(output == "" and errors == "" and code == 143)
            return 1
        end
    