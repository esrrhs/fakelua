
        package "main"
        function test_log_reference_arguments()
            log.info("table arg", {1, 2}, "after")
            log.debug("function arg", function() return 1 end)
            log.warn("nil arg", nil, false)
            log.error("mixed", {}, nil, true, 3)
            return 1
        end
    