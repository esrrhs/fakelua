-- io.stdin / io.stdout / io.stderr 是标准流文件对象（Lua 5.4 语义），不是 0 参函数
function test_io_std_handles()
    -- 1. 不带括号直接作为值使用
    if io.type(io.stdin) ~= "file" then return 1 end
    if io.type(io.stdout) ~= "file" then return 2 end
    if io.type(io.stderr) ~= "file" then return 3 end

    local f = io.stderr
    if io.type(f) ~= "file" then return 4 end
    if io.type(io.stderr) ~= "file" or io.type(f) ~= io.type(io.stderr) then return 5 end

    -- 2. 作为函数实参
    if io.type(io.output(io.stdout)) ~= "file" then return 6 end
    if io.type(io.input(io.stdin)) ~= "file" then return 7 end

    -- 3. 冒号方法调用与点号方法调用
    if not io.stderr:write("") then return 8 end
    if not io.stdout:write("") then return 9 end
    if not io.stderr.write(io.stderr, "") then return 10 end
    if not io.stdout.flush(io.stdout) then return 11 end

    -- 4. 加括号调用必须失败（Lua 5.4：attempt to call a userdata value）
    if pcall(function() return io.stdin() end) then return 12 end
    if pcall(function() return io.stdout() end) then return 13 end
    if pcall(function() return io.stderr() end) then return 14 end
    if pcall(f) then return 15 end

    -- 5. 局部变量 io 遮蔽模块名时按普通表字段访问
    local io = { stderr = function() return 1 end, stdin = 2 }
    if io.stderr() ~= 1 then return 16 end
    if io.stdin ~= 2 then return 17 end

    return 5000
end
