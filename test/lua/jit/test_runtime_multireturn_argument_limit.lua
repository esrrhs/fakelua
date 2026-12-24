function named_arity_target(...) return runtime_arg_count(...) end
function limit_named_regular(count)
local result = named_arity_target(1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,runtime_expanded_values(count))
return result
end
function limit_named_tail(count)
return named_arity_target(1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,runtime_expanded_values(count))
end
function limit_closure_regular(count)
local target = runtime_opaque_closure(function(...) return runtime_arg_count(...) end)
local result = target(1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,runtime_expanded_values(count))
return result
end
function limit_closure_tail(count)
local target = runtime_opaque_closure(function(...) return runtime_arg_count(...) end)
return target(1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,runtime_expanded_values(count))
end
