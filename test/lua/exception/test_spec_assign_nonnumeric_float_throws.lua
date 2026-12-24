-- Runtime exception path: a helper that always returns a non-numeric string is
-- assigned to a math-specialised float parameter.  The reassigned parameter is
-- widened to a dynamic CVar slot, so (as in Lua) the string assignment itself
-- succeeds and the following arithmetic raises
-- "attempt to perform arithmetic on non-numeric value".
--
-- n is a math param, so the specialised clone is generated with the entry
-- signature taking __fl_param_n, which is copied into the widened CVar slot n.
--
-- Calling test(...) must throw; the return statement is never reached.

function make_string_val()
    return "hello"
end

function test(n)
    local x = n + 1.0
    n = make_string_val()
    return n + x
end
