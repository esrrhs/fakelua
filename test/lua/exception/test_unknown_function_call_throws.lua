function test_unknown_function_call_throws()
    return unknown_fn(1, 2)
end

function test_unknown_library_function_call_throws()
    return string.no_such_fn("a")
end
