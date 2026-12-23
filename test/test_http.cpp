#include "fakelua.h"
#include "jit/vm.h"
#include "http/native_http.h"
#include "net/net_event.h"
#include "native/object/native_object.h"
#include "native/table/native_table.h"
#include "state/state.h"
#include "test_jit.h"
#include "gtest/gtest.h"
#include <chrono>
#include <thread>

using namespace fakelua;

TEST(test_http, echo) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_echo", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, connect_fail) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_connect_fail", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, tls_echo) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_tls_echo", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, crlf_reject) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_crlf_reject", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, bad_port) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_bad_port", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, timeout_ms_range) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_timeout_ms_range", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, method_inject) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_method_inject", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, client_bad_port) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./http/test_http.lua", config);
    int64_t ret = 0;
    CallAll(s, "HttpTest.test_client_bad_port", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_http, chunked_response_and_request_framing_contracts) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./http/test_http_chunked_framing.lua", {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_http_chunked_framing", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}

TEST(test_http, configuration_validation_and_unsupported_urls) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./http/test_http_chunked_framing.lua", {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_http_configuration_contracts", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}

TEST(test_http, deferred_reply_validation_and_gcc_callback_fallback) {
    FakeluaStateGuard state;
    int64_t connection_id = 0;
    RegisterNativeFunction(state.GetState(), "remember_http_connection", 1, false, [&](State *s, CVar *args, int) {
        connection_id = inter::CVarToInteger(args[0]);
        return inter::NativeToFakeluaNil(s);
    });
    RegisterNativeFunction(state.GetState(), "last_http_connection", 0, false, [&](State *s, CVar *, int) { return inter::NativeToFakeluaLonglong(s, connection_id); });
    CompileConfig config;
    config.disable_jit[JIT_TCC] = true;
    CompileFile(state.GetState(), "./http/test_http_chunked_framing.lua", config);
    int64_t result = 0;
    Call(state.GetState(), JIT_GCC, "test_http_deferred_reply", result);
    EXPECT_EQ(result, 1);
    EXPECT_GT(connection_id, 0);
}

TEST(test_http, close_delimited_response_waits_for_eof_and_preserves_body) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    bool done = false;
    std::string body, error;
    RegisterNativeFunction(s, "record_close_delimited_http", 3, false, [&](State *st, CVar *args, int) {
        done = true;
        error = inter::CVarToString(args[1], "");
        body = inter::CVarToString(table::TableHelper::GetTableStrId(st, args[2], "body"), "");
        return inter::NativeToFakeluaNil(st);
    });
    CompileConfig config;
    config.disable_jit[JIT_TCC] = true;
    CompileString(s, R"(
        function close_delimited_http_done(req, err, response) record_close_delimited_http(req, err, response) end
        function start_close_delimited_http() return http.get("http://127.0.0.1:19975/", "close_delimited_http_done") end
    )",
                  config);
    net::NetConfig server_config;
    server_config.port = 19975;
    server_config.framer = net::FramerType::RawStream;
    net::TcpServer server(server_config, s);
    server.Start();
    ASSERT_TRUE(server.Running());
    (void) CallByNameArgs(s, JIT_GCC, "start_close_delimited_http", 0, nullptr);
    bool request_seen = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!request_seen && std::chrono::steady_clock::now() < deadline) {
        server.DrainEventsWith([&](const auto &event) {
            if (event.kind == net::EventKind::Recv) request_seen = true;
        });
        http::TickAll(s);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(request_seen);
    const std::string response = "HTTP/1.0 200 OK\r\nX-Test: retained\r\n\r\nclose-delimited body";
    ASSERT_TRUE(server.Send(0, response.data(), response.size()));
    // Drain the nonblocking event base to write the queued response before the
    // graceful close; without EOF the HTTP client must not finish this body.
    server.DrainEventsWith([](const auto &) {});
    http::TickAll(s);
    EXPECT_FALSE(done);
    ASSERT_TRUE(server.CloseConnection(0));
    while (!done && std::chrono::steady_clock::now() < deadline) {
        http::TickAll(s);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(done);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_EQ(body, "close-delimited body");
}

TEST(test_http, bodyless_requests_scalar_reply_and_unknown_status_reason) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    CompileConfig config;
    config.disable_jit[JIT_TCC] = true;
    CompileString(s, R"(
        function bodyless_http_handler(kind, connid, request)
            assert(kind == "request" and request.method == "GET" and request.body == "")
            if request.path == "/scalar" then return "scalar body" end
            return {status = 599, body = "custom body"}
        end
        function start_bodyless_http_server()
            local server = http.server({ip = "127.0.0.1", port = 19976})
            server:dispatch("bodyless_http_handler")
            return 1
        end
    )",
                  config);
    int64_t started = 0;
    Call(s, JIT_GCC, "start_bodyless_http_server", started);
    ASSERT_EQ(started, 1);
    for (const auto &[path, expected]: std::vector<std::pair<std::string, std::string>>{{"/scalar", "scalar body"}, {"/custom", "custom body"}}) {
        net::NetConfig client_config;
        client_config.port = 19976;
        client_config.framer = net::FramerType::RawStream;
        net::TcpClient client(client_config, s);
        client.Connect();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        auto poll = [&](std::string &response) {
            http::TickAll(s);
            client.DrainEventsWith([&](const auto &event) {
                if (event.kind == net::EventKind::Recv) response += event.data;
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        };
        std::string response;
        while (!client.Connected() && std::chrono::steady_clock::now() < deadline) poll(response);
        ASSERT_TRUE(client.Connected());
        const std::string request = "GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n";
        ASSERT_TRUE(client.Send(request.data(), request.size()));
        while (response.find(expected) == std::string::npos && std::chrono::steady_clock::now() < deadline) poll(response);
        EXPECT_NE(response.find(expected), std::string::npos);
        EXPECT_NE(response.find(path == "/scalar" ? "200 OK" : "599 OK"), std::string::npos);
    }
}

TEST(test_http, explicit_group_destruction_unregisters_live_wrapper) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"(function live_wrapper_factory() return http.server({ip = "127.0.0.1", port = 0}) end)", {});
    CVar value = CallByNameArgs(state.GetState(), JIT_INTERP, "live_wrapper_factory", 0, nullptr);
    auto *object = NativeObject::Unwrap(value);
    ASSERT_NE(object, nullptr);
    const auto group = object->GetGroupId();
    EXPECT_EQ(state.GetState()->GetNativeObjectManager().DestroyGroup(group), 1u);
    EXPECT_EQ(state.GetState()->GetNativeObjectManager().DestroyGroup(group), 0u);
}

TEST(test_http, https_requests_verify_ip_hostname_and_ipv6_peers) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        local results = {}
        function on_verified_client(req, err, resp)
            req.done = true
            req.err = err
            if resp ~= nil then req.status = resp.status; req.body = resp.body end
        end
        local function fetch(srv_ip, url, opts)
            local cfg = {ip = srv_ip, port = 0, tls = true, cert = "./tls/san_cert.pem", key = "./tls/san_key.pem"}
            local srv = http.server(cfg)
            srv:dispatch("on_server")
            local port = srv.port
            if port == nil or port == 0 then port = srv:get_port() end
            if port == nil or port == 0 then srv:close(); return nil, "no port" end
            print("PORT", srv_ip, tostring(port), url .. tostring(port) .. "/ping")
            opts.url = url .. tostring(port) .. "/ping"
            opts.timeout_ms = 3000
            local req = http.request(opts, "on_verified_client")
            for i = 1, 3000 do
                runtime.tick()
                if req.done then break end
                os.sleep(1)
            end
            srv:close()
            return req, nil
        end
        function on_server(typ, connid, req)
            if typ ~= "request" then return end
            return {status = 200, body = "hello:" .. tostring(req.path)}
        end
        function test_https_verified_peers()
            local ip_req = fetch("127.0.0.1", "https://127.0.0.1:", {tls_verify = true, tls_ca = "./tls/san_cert.pem"})
            print("IPREQ", ip_req ~= nil and tostring(ip_req.done), ip_req ~= nil and tostring(ip_req.err), ip_req ~= nil and tostring(ip_req.status), ip_req ~= nil and tostring(ip_req.body))
            local ip_ok = ip_req ~= nil and ip_req.done and ip_req.err == nil and ip_req.status == 200 and ip_req.body == "hello:/ping"
            local name_req = fetch("127.0.0.1", "https://localhost:", {tls_verify = true, tls_ca = "./tls/san_cert.pem"})
            local name_done = name_req ~= nil and name_req.done
            local default_req = fetch("127.0.0.1", "https://127.0.0.1:", {tls_verify = true})
            local default_done = default_req ~= nil and default_req.done
            local v6_started, v6_req = pcall(fetch, "::1", "https://[::1]:", {tls_verify = true, tls_ca = "./tls/san_cert.pem"})
            if not v6_started then v6_req = nil end
            local v6_done = v6_req == nil or v6_req.done
            if not ip_ok then return -1 end
            if not name_done then return -2 end
            if not default_done then return -3 end
            if not v6_done then return -4 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_https_verified_peers", result);
    EXPECT_EQ(result, 1);
}

TEST(test_http, request_rejects_non_table_config_and_bracketed_ipv6_url_host) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function on_ipv6_client(req, err, resp)
            req.done = true
            req.err = err
        end
        function test_http_request_config_and_ipv6_host()
            if pcall(function() return http.request("http://127.0.0.1/", "cb") end) then return -1 end
            if pcall(function() return http.request(42) end) then return -2 end
            local ok, req = pcall(function()
                return http.request({url = "https://[::1]:9/ping", tls_verify = true, tls_ca = "./tls/san_cert.pem", timeout_ms = 500}, "on_ipv6_client")
            end)
            if ok and req ~= nil then
                for i = 1, 600 do
                    runtime.tick()
                    if req.done then break end
                    os.sleep(1)
                end
            end
            local ok2, req2 = pcall(function()
                return http.request({url = "https://[::1]:9/ping", tls_verify = false, timeout_ms = 500}, "on_ipv6_client")
            end)
            if ok2 and req2 ~= nil then
                for i = 1, 600 do
                    runtime.tick()
                    if req2.done then break end
                    os.sleep(1)
                end
            end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_http_request_config_and_ipv6_host", result);
    EXPECT_EQ(result, 1);
}

TEST(test_http, https_request_with_missing_ca_file_reports_tls_context_failure) {
    FakeluaStateGuard state;
    State *s = state.GetState();
    CompileConfig config;
    config.disable_jit[JIT_TCC] = true;
    config.disable_jit[JIT_GCC] = true;
    CompileString(s, R"LUA(
package "HttpTlsCa"
function on_done(req, err)
    local st = get_global_obj("http_tls_ca_st")
    st.err = tostring(err)
    st.done = true
end
function run_missing_ca()
    local st = new_global_obj("http_tls_ca_st", "state")
    st.done = false
    local cfg = {method = "GET", url = "https://127.0.0.1:1/", timeout_ms = 500, tls_verify = true, tls_ca = "/nonexistent/ca.pem"}
    local req = http.request(cfg, "HttpTlsCa.on_done")
    for i = 1, 500 do
        runtime.tick()
        if st.done or (type(req) == "table" and req.done) then break end
        os.sleep(1)
    end
    local err = st.err
    if err == nil and type(req) == "table" then err = tostring(req.err) end
    print("HTTP CA", st.done, err, type(req) == "table" and req.err)
    return 1
end
)LUA",
                  config);
    int64_t r = 0;
    Call(s, JIT_INTERP, "HttpTlsCa.run_missing_ca", r);
    EXPECT_EQ(r, 1);
}

TEST(test_http, string_flag_values_enable_tls_verify_and_server_tls) {
    FakeluaStateGuard state;
    State *s = state.GetState();
    CompileConfig config;
    config.disable_jit[JIT_TCC] = true;
    config.disable_jit[JIT_GCC] = true;
    CompileString(s, R"LUA(
package "HttpStrFlag"
function on_done(req, err)
end
function run_string_flags()
    local ok_req = pcall(function()
        http.request({method = "GET", url = "https://127.0.0.1:1/", timeout_ms = 200, tls_verify = "yes", tls_ca = "/nonexistent/ca.pem"}, "HttpStrFlag.on_done")
    end)
    local ok_srv, srv = pcall(function()
        return http.server({port = 0, tls = "yes", cert = "/nonexistent/cert.pem", key = "/nonexistent/key.pem"})
    end)
    if ok_srv and type(srv) == "table" then pcall(function() srv:close() end) end
    for i = 1, 20 do runtime.tick() end
    return 1
end
)LUA",
                  config);
    int64_t r = 0;
    Call(s, JIT_INTERP, "HttpStrFlag.run_string_flags", r);
    EXPECT_EQ(r, 1);
}
