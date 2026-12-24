
package "NetParserErr"
function bad_parser(buf)
    error("parser boom")
end
function on_server(kind, connid, data, length, reason)
end
function run_parser_error()
    local server = net.server({ ip = "127.0.0.1", port = 19967, parser = "NetParserErr.bad_parser" })
    server:dispatch("NetParserErr.on_server")
    local client = net.client({ ip = "127.0.0.1", port = 19967 })
    for i = 1, 100 do runtime.tick() os.sleep(1) end
    client:send("hello")
    local ok, err = pcall(function()
        for i = 1, 100 do runtime.tick() os.sleep(1) end
    end)
    pcall(function() client:close() end)
    pcall(function() server:close() end)
    if ok then return -1 end
    if not string.find(tostring(err), "parser boom", 1, true) then return -2 end
    return 1
end
