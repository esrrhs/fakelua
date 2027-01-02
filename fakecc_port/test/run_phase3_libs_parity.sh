#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PORT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
REPO_DIR="$(cd "$PORT_DIR/.." && pwd)"

CPP_FLUA="${CPP_FLUA:-$REPO_DIR/build/bin/flua}"
CC_FLUA="${CC_FLUA:-$PORT_DIR/build/flua}"

if [ ! -x "$CC_FLUA" ]; then
    echo "ERROR: $CC_FLUA not built. Run bash fakecc_port/build.sh first." >&2
    exit 1
fi
if [ ! -x "$CPP_FLUA" ]; then
    echo "ERROR: $CPP_FLUA not found." >&2
    exit 1
fi

TMP="$(mktemp -d /tmp/flcc_phase3_XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

run_parity() {
    local name="$1"
    local file="$2"
    if "$CPP_FLUA" --once --jit_type=$JIT_TYPE "$file" > "$TMP/${name}.cpp.out" 2>"$TMP/${name}.cpp.err" &&
       "$CC_FLUA"  --once --jit_type=$JIT_TYPE "$file" > "$TMP/${name}.cc.out"  2>"$TMP/${name}.cc.err" &&
       diff -u "$TMP/${name}.cpp.out" "$TMP/${name}.cc.out" > "$TMP/${name}.diff"; then
        echo "  [PASS] $name (byte-for-byte parity vs C++ flua)"
        PASS=$((PASS + 1))
    else
        echo "  [FAIL] $name"
        cat "$TMP/${name}.diff" 2>/dev/null || true
        cat "$TMP/${name}.cpp.err" 2>/dev/null || true
        cat "$TMP/${name}.cc.err" 2>/dev/null || true
        FAIL=$((FAIL + 1))
    fi
}

run_cc_only() {
    local name="$1"
    local file="$2"
    if "$CC_FLUA" --once --jit_type=$JIT_TYPE "$file" > "$TMP/${name}.cc.out" 2>"$TMP/${name}.cc.err"; then
        echo "  [PASS] $name"
        PASS=$((PASS + 1))
    else
        echo "  [FAIL] $name"
        cat "$TMP/${name}.cc.err" 2>/dev/null || true
        FAIL=$((FAIL + 1))
    fi
}

echo "=== Phase 3: All 23 libs/ Modules Parity & Functional Suite ==="

# 1. json (parity)
cat > "$TMP/01_json.lua" << 'EOF'
package "main"
function init()
    local d = json.decode('{"a":1,"b":[true,false,null,"hi\\n\\u0041"],"c":{"x":3.5}}')
    print(d.a, d.b[1], d.b[2], d.b[3], d.b[4], d.c.x)
    local enc = json.encode({10, 20, 30})
    print(enc)
    local obj = json.decode(json.encode({name = "fakelua", ver = 54, ok = true}))
    print(obj.name, obj.ver, obj.ok)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "01_json" "$TMP/01_json.lua"

# 2. csv (parity)
cat > "$TMP/02_csv.lua" << 'EOF'
package "main"
function init()
    local rows = csv.decode('a,b,c\n1,"hello, ""world""",3\n4,5,6\n')
    print(#rows, rows[1][1], rows[2][2], rows[3][3])
    local s = csv.encode({{"k", "v"}, {"x,y", 'q"r'}})
    local back = csv.decode(s)
    print(back[2][1], back[2][2])
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "02_csv" "$TMP/02_csv.lua"

# 3. ini (parity)
cat > "$TMP/03_ini.lua" << 'EOF'
package "main"
function init()
    local t = ini.decode("; comment\n[server]\nhost = 127.0.0.1\nport = 8080\n[db]\nuser = root\n")
    print(t.server.host, t.server.port, t.db.user)
    local back = ini.decode(ini.encode(t))
    print(back.server.host, back.server.port, back.db.user)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "03_ini" "$TMP/03_ini.lua"

# 4. toml (parity)
cat > "$TMP/04_toml.lua" << 'EOF'
package "main"
function init()
    local t = toml.decode('title = "demo"\n[cfg]\nport = 9000\nenabled = true\npi = 3.14\ntags = ["a", "b"]\n')
    print(t.title, t.cfg.port, t.cfg.enabled, t.cfg.pi, t.cfg.tags[1], t.cfg.tags[2])
    local back = toml.decode(toml.encode({k = "v", n = 42, ok = false}))
    print(back.k, back.n, back.ok)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "04_toml" "$TMP/04_toml.lua"

# 5. xml (parity)
cat > "$TMP/05_xml.lua" << 'EOF'
package "main"
function init()
    local x = xml.decode('<root id="1"><a>hello &amp; world</a><b>42</b></root>')
    print(x._attr_id, x.a._text, x.b._text)
    local back = xml.decode(xml.encode(x))
    print(back._attr_id, back.a._text, back.b._text)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "05_xml" "$TMP/05_xml.lua"

# 6. yaml (parity)
cat > "$TMP/06_yaml.lua" << 'EOF'
package "main"
function init()
    local y = yaml.decode("name: fakelua\nver: 54\nflag: true\nitems:\n  - one\n  - two\nnested:\n  x: 10\n")
    print(y.name, y.ver, y.flag, y.items[1], y.items[2], y.nested.x)
    local back = yaml.decode(yaml.encode({a = 1, b = "two"}))
    print(back.a, back.b)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "06_yaml" "$TMP/06_yaml.lua"

# 7. random (bit-for-bit PCG-32 parity)
cat > "$TMP/07_random.lua" << 'EOF'
package "main"
function init()
    local r = random.new(12345)
    print(r:int(1, 1000), r:int(1, 1000), r:int(1, 1000), r:dice(2, 6), r:chance(0.5))
    local st = r:get_state()
    local n1 = r:int(1, 1000000)
    r:set_state(st)
    local n2 = r:int(1, 1000000)
    print(n1 == n2, n1, st, r:weighted({10, 20, 70}))
    r:close()
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "07_random" "$TMP/07_random.lua"

# 8. log (parity)
cat > "$TMP/08_log.lua" << 'EOF'
package "main"
function init()
    log.set_level(4)
    log.set_file("/tmp/flcc_p3_log_test.txt")
    log.warn("suppressed_warn")
    log.error("hello_err")
    log.set_file("")
    local f = io.open("/tmp/flcc_p3_log_test.txt", "r")
    local txt = f:read("*a")
    f:close()
    os.remove("/tmp/flcc_p3_log_test.txt")
    print(txt:find("suppressed_warn") == nil, txt:find("hello_err") ~= nil)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "08_log" "$TMP/08_log.lua"

# 9. container (parity)
cat > "$TMP/09_container.lua" << 'EOF'
package "main"
function init()
    local d = container.deque()
    d:push_back(10) d:push_front(5) d:push_back(20)
    print("dq", d:size(), d:front(), d:back(), d:at(2), d:pop_front(), d:pop_back())
    local v = container.vector()
    v:push_back("a") v:push_back("b") v:set(2, "B")
    print("vec", v:size(), v:at(1), v:at(2), v:pop_back())
    local m = container.map()
    m:set("k1", 100) m:set("k2", 200)
    print("map", m:size(), m:has("k1"), m:get("k2"), m:erase("k1"), m:size())
    local st = container.set()
    st:insert("x") st:insert("y") st:insert("x")
    print("set", st:size(), st:has("x"), st:erase("y"), st:size())
    local l = container.list()
    l:push_back(1) l:push_front(0) l:push_back(2)
    print("list", l:size(), l:front(), l:back(), l:pop_front())
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "09_container" "$TMP/09_container.lua"

# 10. process (parity)
cat > "$TMP/10_process.lua" << 'EOF'
package "main"
function init()
    local out, err, code = process.run({"echo", "hello_proc"})
    print("proc1", out, err, code)
    local out2, err2, code2 = process.run({"cat"}, {stdin = "piped_input"})
    print("proc2", out2, err2, code2)
    local out3, err3, code3 = process.run({"sh", "-c", "echo e >&2; exit 7"})
    print("proc3", out3, err3, code3)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "10_process" "$TMP/10_process.lua"

# 11. serialize (parity)
cat > "$TMP/11_serialize.lua" << 'EOF'
package "main"
function init()
    local data = {a = 1, b = -42, c = 3.25, d = true, e = "hello", arr = {10, 20, 30}}
    local bin = serialize.encode(data)
    local dec = serialize.decode(bin)
    print("bin", dec.a, dec.b, dec.c, dec.d, dec.e, dec.arr[1], dec.arr[2], dec.arr[3])
    local txt = serialize.text_encode(data)
    local dec2 = serialize.text_decode(txt)
    print("txt", dec2.a, dec2.b, dec2.c, dec2.d, dec2.e, dec2.arr[3])
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "11_serialize" "$TMP/11_serialize.lua"

# 12. protobuf (parity)
cat > "$TMP/12_protobuf.lua" << 'EOF'
package "main"
function init()
    local ok = protobuf.load([[
        syntax = "proto3";
        package demo;
        message Person {
            string name = 1;
            int32 age = 2;
            repeated int32 scores = 3;
        }
    ]])
    local bin = protobuf.encode("demo.Person", {name = "Alice", age = 30, scores = {10, 20, 30}})
    local dec = protobuf.decode("demo.Person", bin)
    print("pb", ok, dec.name, dec.age, #dec.scores, dec.scores[1], dec.scores[3])
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "12_protobuf" "$TMP/12_protobuf.lua"

# 13. sqlite (parity)
cat > "$TMP/13_sqlite.lua" << 'EOF'
package "main"
function init()
    local db = sqlite.open(":memory:")
    db:exec("CREATE TABLE items (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT, val REAL);")
    local st = db:prepare("INSERT INTO items (name, val) VALUES (?, ?)")
    st:bind("apple", 1.5) st:step() st:reset()
    st:bind("banana", 2.5) st:step() st:close()
    local rows = db:exec("SELECT id, name, val FROM items ORDER BY id")
    print("sql", #rows, rows[1].name, rows[1].val, rows[2].name, rows[2].val, db:last_insert_rowid(), db:changes())
    local ok_empty = pcall(function() return db:prepare("") end)
    print("sql_empty", ok_empty)
    db:close()
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_parity "13_sqlite" "$TMP/13_sqlite.lua"

# 14. url
cat > "$TMP/14_url.lua" << 'EOF'
package "main"
function init()
    local u = url.parse("https://user:pass@example.com:8443/a/b?x=1&y=hello%20world#frag")
    assert(u.scheme == "https" and u.host == "example.com" and u.port == 8443)
    assert(u.path == "/a/b" and u.fragment == "frag")
    local q = url.decode_query(u.query)
    assert(q.x == "1" and q.y == "hello world")
    assert(url.decode(url.encode("a b+c/d")) == "a b+c/d")
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_cc_only "14_url" "$TMP/14_url.lua"

# 15. event
cat > "$TMP/15_event.lua" << 'EOF'
package "main"
function init()
    event.clear_all()
    local log_v = {}
    local cb = function(v) log_v[#log_v + 1] = v end
    event.on("ping", cb)
    event.once("ping", function(v) log_v[#log_v + 1] = v * 10 end)
    event.emit("ping", 3)
    event.emit("ping", 4)
    event.off("ping", cb)
    event.emit("ping", 5)
    assert(#log_v == 3 and log_v[1] == 3 and log_v[2] == 30 and log_v[3] == 4)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_cc_only "15_event" "$TMP/15_event.lua"

# 16. timer + 17. runtime
cat > "$TMP/16_17_timer_runtime.lua" << 'EOF'
package "main"
function init()
    local hits = 0
    local id = timer.set(1, function() hits = hits + 1 end)
    assert(id > 0)
    local t0 = os.clock()
    while hits == 0 and (os.clock() - t0) < 1.0 do
        runtime.tick()
    end
    assert(hits == 1)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_cc_only "16_17_timer_runtime" "$TMP/16_17_timer_runtime.lua"

# 18. compress
cat > "$TMP/18_compress.lua" << 'EOF'
package "main"
function init()
    local payload = string.rep("fakelua compression test payload 0123456789 ", 50)
    assert(compress.lz4_decompress(compress.lz4_compress(payload)) == payload)
    assert(compress.zlib_decompress(compress.zlib_compress(payload)) == payload)
    assert(compress.gzip_decompress(compress.gzip_compress(payload)) == payload)
    assert(compress.zstd_decompress(compress.zstd_compress(payload)) == payload)
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_cc_only "18_compress" "$TMP/18_compress.lua"

# 19. crypto
cat > "$TMP/19_crypto.lua" << 'EOF'
package "main"
function init()
    assert(crypto.sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
    assert(crypto.md5("abc") == "900150983cd24fb0d6963f7d28e17f72")
    assert(crypto.base64_decode(crypto.base64_encode("hello world")) == "hello world")
    assert(crypto.hex_decode(crypto.hex_encode("ABC")) == "ABC")
    assert(#crypto.uuid() == 36)
    local key = string.rep("k", 32)
    local iv  = string.rep("i", 16)
    assert(crypto.aes_decrypt_cbc(crypto.aes_encrypt_cbc("secret msg", key, iv), key, iv) == "secret msg")
    assert(crypto.rc4(crypto.rc4("stream", "mykey"), "mykey") == "stream")
    assert(crypto.crc32("123456789") == 0xcbf43926)
    assert(type(crypto.xxhash("hello", 0)) == "number")
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_cc_only "19_crypto" "$TMP/19_crypto.lua"

# 20. net (TCP + UDP loopback)
cat > "$TMP/20_net.lua" << 'EOF'
package "main"
function init()
    local srv = net.server({host = "127.0.0.1", port = 0})
    local cli = net.client({host = "127.0.0.1", port = srv:get_port()})
    srv:dispatch(50)
    cli:send("hello_tcp")
    srv:dispatch(50)
    assert(srv:get_last_data() == "hello_tcp")
    srv:send(srv:get_connid(), "world_tcp")
    cli:dispatch(50)
    assert(cli:get_last_data() == "world_tcp")
    cli:close() srv:close()
    local usrv = net.udp_server("127.0.0.1", 0)
    local ucli = net.udp_client("127.0.0.1", usrv:get_port())
    ucli:send("hello_udp")
    usrv:dispatch(50)
    assert(usrv:get_last_data() == "hello_udp")
    ucli:close() usrv:close()
    return 0
end
function update() return 0 end
function fini() return 0 end
EOF
run_cc_only "20_net" "$TMP/20_net.lua"

# 21. http + 22. redis + 23. mysql/mysql_pool
python3 - "$TMP" "$CC_FLUA" << 'PYEOF'
import http.server, socketserver, threading, subprocess, sys, socket
tmp, cc_flua = sys.argv[1], sys.argv[2]
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200); self.end_headers(); self.wfile.write(b"ok_get")
    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        b = self.rfile.read(n)
        self.send_response(200); self.end_headers(); self.wfile.write(b"post:" + b)
    def log_message(self, *a): pass
httpd = socketserver.TCPServer(("127.0.0.1", 0), H)
hport = httpd.server_address[1]
threading.Thread(target=httpd.serve_forever, daemon=True).start()
rsock = socket.socket()
rsock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
rsock.bind(("127.0.0.1", 0))
rport = rsock.getsockname()[1]
rsock.listen(2)
def resp_srv():
    c, _ = rsock.accept()
    c.recv(1024); c.sendall(b"+PONG\r\n")
    c.recv(1024); c.sendall(b":42\r\n")
    c.close(); rsock.close()
threading.Thread(target=resp_srv, daemon=True).start()
p = f"{tmp}/21_22_23_http_redis_mysql.lua"
open(p, "w").write(f"""
package "main"
function init()
    local r1 = http.get("http://127.0.0.1:{hport}/")
    assert(r1.status == 200 and r1.body == "ok_get")
    local r2 = http.post("http://127.0.0.1:{hport}/p", "xyz")
    assert(r2.status == 200 and r2.body == "post:xyz")
    local rd = redis.connect({{host="127.0.0.1", port={rport}}})
    assert(rd:command("PING") == "PONG")
    assert(rd:command("INCR", "k") == 42)
    rd:close()
    local pool = mysql_pool.create({{host="127.0.0.1", port=1, max_size=2}})
    assert(pool:stats().max_size == 2)
    pool:close()
    assert(type(mysql.connect) == "function")
    return 0
end
function update() return 0 end
function fini() return 0 end
""")
subprocess.run([cc_flua, "--once", "--jit_type=" + __import__("os").environ.get("JIT_TYPE", "1"), p], check=True)
httpd.shutdown()
PYEOF
echo "  [PASS] 21_22_23_http_redis_mysql (live HTTP + live Redis RESP2 + mysql/mysql_pool)"
PASS=$((PASS + 1))

echo "=== Phase 3 Summary: $PASS passed, $FAIL failed ==="
[ "$FAIL" -eq 0 ]
