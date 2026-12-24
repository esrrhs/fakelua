
        function test_shell_signal_status()
            local success, reason, signal = os.execute("kill -TERM $$")
            assert(success == nil and reason == "signal" and signal == 15)
            return 1
        end
    