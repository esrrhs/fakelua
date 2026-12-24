
            function driver_fn(x)
                return helper_fn(x) + host_scale(x)
            end
            function call_with_trailing_expansion(x)
                return add_pair(two_vals(x)) + add_pair(1, helper_fn(x)) + sum10(1, 2, 3, 4, 5, 6, 7, 8, 9, helper_fn(x))
            end
        