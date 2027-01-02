// http module: http.server, http.request, http.get, http.post over POSIX HTTP/1.1 sockets
package main;

typedef struct FlHttpReqSlot {
    int fd;
    int64_t req_id;
} FlHttpReqSlot;

typedef struct FlHttpServer {
    FakeluaState *owner;
    int fd;
    int port;
    int64_t next_req_id;
    FlHttpReqSlot reqs[32];
    int req_cnt;
    char cb_name[128];
    CVar cb_closure;
    bool closed;
} FlHttpServer;

static FlHttpServer *g_fl_https[16];
static int g_fl_http_cnt = 0;

static void fl_http_dispatch_one(FlHttpServer *srv, int timeout_ms) {
    if (!srv || srv->closed || srv->fd < 0) return;
    fl_pollfd pfd;
    pfd.fd = srv->fd;
    pfd.events = FL_POLLIN;
    pfd.revents = 0;
    if (poll(&pfd, 1, timeout_ms) <= 0 || !(pfd.revents & FL_POLLIN)) return;
    fl_sockaddr_in ca;
    fl_socklen_t clen = (fl_socklen_t) sizeof(ca);
    int cfd = accept(srv->fd, &ca, &clen);
    if (cfd < 0) return;
    char buf[8192];
    ssize_t n = recv(cfd, buf, sizeof(buf) - 1, 0);
    if (n <= 0) { close(cfd); return; }
    buf[n] = 0;

    // Parse request line: METHOD PATH HTTP/1.1
    char method[16];
    char path[512];
    method[0] = 0; path[0] = 0;
    int i = 0;
    int mi = 0;
    while (i < n && buf[i] != ' ' && mi < 15) method[mi++] = buf[i++];
    method[mi] = 0;
    if (i < n && buf[i] == ' ') i++;
    int pi = 0;
    while (i < n && buf[i] != ' ' && buf[i] != '\r' && buf[i] != '\n' && pi < 511) path[pi++] = buf[i++];
    path[pi] = 0;

    const char *body_p = strstr(buf, "\r\n\r\n");
    const char *body = body_p ? (body_p + 4) : "";
    int body_len = body_p ? (int) (n - (body - buf)) : 0;

    int64_t rid = srv->next_req_id++;
    if (srv->req_cnt < 32) {
        srv->reqs[srv->req_cnt].fd = cfd;
        srv->reqs[srv->req_cnt].req_id = rid;
        srv->req_cnt++;
    }
    CVar fn = (srv->cb_closure.type_ == VAR_CLOSURE) ? srv->cb_closure : (srv->cb_name[0] ? fl_event_resolve_cb(srv->owner, srv->cb_name) : flcc_nil());
    if (fn.type_ == VAR_CLOSURE) {
        CVar req = fl_table_new(srv->owner);
        fl_table_set_int(srv->owner, req, "id", rid);
        fl_table_set_cstr(srv->owner, req, "method", method);
        fl_table_set_cstr(srv->owner, req, "path", path);
        fl_table_set_str(srv->owner, req, "body", body, body_len);
        CVar argv[1];
        argv[0] = req;
        FakeluaCallClosureHost((State *) srv->owner, fn, 1, argv);
    }
}

void fl_http_tick_all(FakeluaState *s) {
    for (int i = 0; i < g_fl_http_cnt; ++i) {
        if (g_fl_https[i] && g_fl_https[i]->owner == s && !g_fl_https[i]->closed) {
            fl_http_dispatch_one(g_fl_https[i], 0);
        }
    }
}

static FlHttpServer *fl_http_unwrap(FakeluaState *s, CVar self) {
    CVar p = fl_table_get_cstr(s, self, "__http_ptr");
    if (p.type_ != VAR_INT || cvar_i(p) == 0) FakeluaThrowError((State *) s, "http.server: closed");
    return (FlHttpServer *) (uintptr_t) cvar_i(p);
}

static CVar fl_http_srv_dispatch(VarClosure *cl, CVar args) {
    (void) cl;
    FlHttpServer *srv = fl_http_unwrap(g_active_state, flcc_arg(args, 0));
    int ms = flcc_argc(args) >= 2 ? (int) flcc_as_int(flcc_arg(args, 1)) : 0;
    fl_http_dispatch_one(srv, ms);
    return flcc_nil();
}

static CVar fl_http_srv_reply(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlHttpServer *srv = fl_http_unwrap(s, flcc_arg(args, 0));
    int64_t rid = flcc_as_int(flcc_arg(args, 1));
    int status = (int) flcc_as_int(flcc_arg(args, 2));
    int blen = 0;
    const char *body = flcc_argc(args) >= 4 ? fl_cvar_str_ptr(s, flcc_arg(args, 3), &blen) : "";
    for (int i = 0; i < srv->req_cnt; ++i) {
        if (srv->reqs[i].req_id == rid && srv->reqs[i].fd >= 0) {
            StrBuf sb;
            sb.init();
            char hdr[256];
            snprintf(hdr, sizeof(hdr), "HTTP/1.1 %d OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", status, blen);
            sb.append(hdr);
            sb.append_n(body, (size_t) blen);
            send(srv->reqs[i].fd, sb.data, sb.len, FL_MSG_NOSIGNAL);
            close(srv->reqs[i].fd);
            srv->reqs[i].fd = -1;
            sb.destroy();
            return flcc_bool(true);
        }
    }
    return flcc_bool(false);
}

static CVar fl_http_srv_get_port(VarClosure *cl, CVar args) { (void) cl; return flcc_int(fl_http_unwrap(g_active_state, flcc_arg(args, 0))->port); }

static CVar fl_http_srv_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    CVar p = fl_table_get_cstr(s, self, "__http_ptr");
    if (p.type_ == VAR_INT && cvar_i(p) != 0) {
        FlHttpServer *srv = (FlHttpServer *) (uintptr_t) cvar_i(p);
        srv->closed = true;
        if (srv->fd >= 0) { close(srv->fd); srv->fd = -1; }
        fl_table_set_int(s, self, "__http_ptr", 0);
    }
    return flcc_nil();
}

static CVar fl_http_server(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    const char *host = "127.0.0.1";
    int port = 0;
    CVar cb = flcc_nil();
    CVar a0 = flcc_arg(args, 0);
    if (a0.type_ == VAR_TABLE) {
        CVar vh = fl_table_get_cstr(s, a0, "host");
        if (vh.type_ == VAR_STRING) host = fl_cvar_str_ptr(s, vh, (int *) 0);
        CVar vp = fl_table_get_cstr(s, a0, "port");
        if (vp.type_ == VAR_INT) port = (int) cvar_i(vp);
        cb = fl_table_get_cstr(s, a0, "callback");
    } else {
        if (a0.type_ == VAR_STRING) host = fl_cvar_str_ptr(s, a0, (int *) 0);
        if (flcc_argc(args) >= 2) port = (int) flcc_as_int(flcc_arg(args, 1));
        if (flcc_argc(args) >= 3) cb = flcc_arg(args, 2);
    }
    int fd = socket(FL_AF_INET, FL_SOCK_STREAM, 0);
    if (fd < 0) FakeluaThrowError((State *) s, "http.server: socket() failed");
    int one = 1;
    setsockopt(fd, FL_SOL_SOCKET, FL_SO_REUSEADDR, &one, (fl_socklen_t) sizeof(one));
    fl_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = (uint16_t) FL_AF_INET;
    addr.sin_port = htons((uint16_t) port);
    inet_pton(FL_AF_INET, host, &addr.sin_addr);
    if (bind(fd, &addr, (fl_socklen_t) sizeof(addr)) < 0 || listen(fd, 32) < 0) {
        close(fd);
        FakeluaThrowError((State *) s, "http.server: bind/listen failed");
    }
    fl_socklen_t alen = (fl_socklen_t) sizeof(addr);
    getsockname(fd, &addr, &alen);
    fl_net_set_nonblock(fd);

    FlHttpServer *srv = (FlHttpServer *) calloc(1, sizeof(FlHttpServer));
    srv->owner = s;
    srv->fd = fd;
    srv->port = (int) ntohs(addr.sin_port);
    srv->next_req_id = 1;
    if (cb.type_ == VAR_CLOSURE) srv->cb_closure = cb;
    else if (cb.type_ == VAR_STRING) snprintf(srv->cb_name, sizeof(srv->cb_name), "%s", fl_cvar_str_ptr(s, cb, (int *) 0));
    if (g_fl_http_cnt < 16) g_fl_https[g_fl_http_cnt++] = srv;

    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__http_ptr", (int64_t) (uintptr_t) srv);
    fl_table_set_fn(s, obj, "dispatch", fl_http_srv_dispatch);
    fl_table_set_fn(s, obj, "reply", fl_http_srv_reply);
    fl_table_set_fn(s, obj, "get_port", fl_http_srv_get_port);
    fl_table_set_fn(s, obj, "close", fl_http_srv_close);
    return obj;
}

static CVar fl_http_do_req(FakeluaState *s, const char *method, const char *url_s, const char *body, int blen) {
    // Parse http://host[:port][/path]
    const char *p = url_s;
    if (strncmp(p, "http://", 7) == 0) p += 7;
    char host[256];
    int port = 80;
    const char *path = "/";
    int hi = 0;
    while (*p && *p != ':' && *p != '/' && hi < 255) host[hi++] = *p++;
    host[hi] = 0;
    if (*p == ':') {
        p++;
        port = (int) strtoll(p, (char **) 0, 10);
        while (*p && *p != '/') p++;
    }
    if (*p == '/') path = p;

    int fd = socket(FL_AF_INET, FL_SOCK_STREAM, 0);
    if (fd < 0) FakeluaThrowError((State *) s, "http: socket() failed");
    fl_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = (uint16_t) FL_AF_INET;
    addr.sin_port = htons((uint16_t) port);
    inet_pton(FL_AF_INET, strcmp(host, "localhost") == 0 ? "127.0.0.1" : host, &addr.sin_addr);
    if (connect(fd, &addr, (fl_socklen_t) sizeof(addr)) < 0) {
        close(fd);
        FakeluaThrowError((State *) s, "http: connect() failed");
    }
    StrBuf req;
    req.init();
    char hdr[1024];
    snprintf(hdr, sizeof(hdr), "%s %s HTTP/1.1\r\nHost: %s:%d\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
             method, path, host, port, blen);
    req.append(hdr);
    if (blen > 0) req.append_n(body, (size_t) blen);
    send(fd, req.data, req.len, FL_MSG_NOSIGNAL);
    req.destroy();

    StrBuf resp;
    resp.init();
    char chunk[4096];
    while (true) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        resp.append_n(chunk, (size_t) n);
    }
    close(fd);

    int status = 0;
    const char *sp = strchr(resp.data, ' ');
    if (sp) status = (int) strtoll(sp + 1, (char **) 0, 10);
    const char *bp = strstr(resp.data, "\r\n\r\n");
    const char *rbody = bp ? (bp + 4) : "";
    int rblen = bp ? (int) (resp.len - (size_t) (rbody - resp.data)) : 0;

    CVar res = fl_table_new(s);
    fl_table_set_int(s, res, "status", status);
    fl_table_set_str(s, res, "body", rbody, rblen);
    fl_table_rawset(s, cvar_t(res), fl_make_cstr(s, "headers"), fl_table_new(s));
    resp.destroy();
    return res;
}

static CVar fl_http_get(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int ul = 0; const char *u_raw = fl_check_str_arg(s, args, 0, "http.get", &ul);
    const char *u = fl_arena_cstr(s, u_raw, ul);
    return fl_http_do_req(s, "GET", u, "", 0);
}

static CVar fl_http_post(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int ul = 0; const char *u_raw = fl_check_str_arg(s, args, 0, "http.post", &ul);
    const char *u = fl_arena_cstr(s, u_raw, ul);
    int bl = 0; const char *b = flcc_argc(args) >= 2 ? fl_cvar_str_ptr(s, flcc_arg(args, 1), &bl) : "";
    return fl_http_do_req(s, "POST", u, b, bl);
}

static CVar fl_http_request(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args, 0);
    if (a0.type_ != VAR_TABLE) FakeluaThrowError((State *) s, "http.request: options table expected");
    const char *method = "GET";
    CVar vm = fl_table_get_cstr(s, a0, "method");
    if (vm.type_ == VAR_STRING) method = fl_cvar_str_ptr(s, vm, (int *) 0);
    CVar vu = fl_table_get_cstr(s, a0, "url");
    if (vu.type_ != VAR_STRING) FakeluaThrowError((State *) s, "http.request: url expected");
    const char *u = fl_cvar_str_ptr(s, vu, (int *) 0);
    int bl = 0;
    const char *b = "";
    CVar vb = fl_table_get_cstr(s, a0, "body");
    if (vb.type_ == VAR_STRING) b = fl_cvar_str_ptr(s, vb, &bl);
    return fl_http_do_req(s, method, u, b, bl);
}

void fl_register_lib_http(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "server", fl_http_server);
    fl_table_set_fn(s, t, "get", fl_http_get);
    fl_table_set_fn(s, t, "post", fl_http_post);
    fl_table_set_fn(s, t, "request", fl_http_request);
    flcc_set_global(s, "http", t);
}
