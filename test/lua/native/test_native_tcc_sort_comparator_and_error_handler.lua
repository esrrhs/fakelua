
        function make_tcc_cmp(should_throw)
            return function(a, b)
                if should_throw then
                    error("tcc_cmp_boom")
                end
                return a > b
            end
        end
        function make_tcc_err_handler()
            return function(err)
                return "tcc_caught:" .. err
            end
        end
    