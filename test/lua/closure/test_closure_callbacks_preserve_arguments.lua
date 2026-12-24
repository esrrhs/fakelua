
        function make_fixed_callback()
            return function(a, b) return a + b end
        end
        function make_vararg_callback()
            return function(a, ...) return a + select("#", ...) end
        end
        function invoke_fixed_callback(fn) return fn(2, 3) end
        function invoke_vararg_callback(fn) return fn(2, 3, 4, 5) end
    