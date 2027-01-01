// net module: TCP/UDP/WebSocket server & client over POSIX non-blocking sockets
package main;

const int FL_AF_INET = 2;
const int FL_SOCK_STREAM = 1;
const int FL_SOCK_DGRAM = 2;
const int FL_SOL_SOCKET = 1;
const int FL_SO_REUSEADDR = 2;
const int FL_F_GETFL = 3;
const int FL_F_SETFL = 4;
const int FL_O_NONBLOCK = 2048;
const int FL_POLLIN = 1;
const int FL_MSG_NOSIGNAL = 16384;

const int FL_NET_TCP_SRV = 1;
const int FL_NET_TCP_CLI = 2;
const int FL_NET_UDP_SRV = 3;
const int FL_NET_UDP_CLI = 4;
const int FL_NET_WS_SRV = 5;
const int FL_NET_WS_CLI = 6;

typedef struct FlNetConn {
    int fd;
    int64_t conn_id;
    char peer[64];
    bool ws_upgraded;
} FlNetConn;

typedef struct FlNetObj {
    FakeluaState *owner;
    int kind;
    int fd;
    int port;
    int64_t next_conn_id;
    FlNetConn conns[64];
    int conn_cnt;
    char last_data[4096];
    int last_data_len;
    int recv_count;
    int event_count;
    char cb_name[128];
    CVar cb_closure;
    fl_sockaddr_in udp_peer;
    bool has_udp_peer;
    bool closed;
} FlNetObj;

static FlNetObj *g_fl_nets[64];
static int g_fl_net_cnt = 0;

void fl_net_set_nonblock(int fd) {
    int fl = fcntl(fd, FL_F_GETFL, 0);
    if (fl >= 0) fcntl(fd, FL_F_SETFL, fl | FL_O_NONBLOCK);
}

static FlNetObj *fl_net_unwrap(FakeluaState *s, CVar self) {
    CVar p = fl_table_get_cstr(s, self, "__net_ptr");
    if (p.type_ != VAR_INT || cvar_i(p) == 0) FakeluaThrowError((State *) s, "net: object is closed");
    return (FlNetObj *) (uintptr_t) cvar_i(p);
}

static void fl_net_fire_cb(FlNetObj *o, const char *ev_type, int64_t conn_id, const char *data, int dlen) {
    o->event_count++;
    CVar fn = (o->cb_closure.type_ == VAR_CLOSURE) ? o->cb_closure : (o->cb_name[0] ? fl_event_resolve_cb(o->owner, o->cb_name) : flcc_nil());
    if (fn.type_ != VAR_CLOSURE) return;
    CVar ev = fl_table_new(o->owner);
    fl_table_set_cstr(o->owner, ev, "type", ev_type);
    fl_table_set_int(o->owner, ev, "connid", conn_id);
    if (data && dlen > 0) fl_table_set_str(o->owner, ev, "data", data, dlen);
    CVar argv[1];
    argv[0] = ev;
    FakeluaCallClosureHost((State *) o->owner, fn, 1, argv);
}

static void fl_net_dispatch_one(FlNetObj *o, int timeout_ms) {
    if (!o || o->closed || o->fd < 0) return;
    if (o->kind == FL_NET_TCP_SRV || o->kind == FL_NET_WS_SRV) {
        fl_pollfd pfd;
        pfd.fd = o->fd;
        pfd.events = FL_POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, timeout_ms) > 0 && (pfd.revents & FL_POLLIN)) {
            fl_sockaddr_in ca;
            fl_socklen_t clen = (fl_socklen_t) sizeof(ca);
            int cfd = accept(o->fd, &ca, &clen);
            if (cfd >= 0 && o->conn_cnt < 64) {
                fl_net_set_nonblock(cfd);
                FlNetConn *c = &o->conns[o->conn_cnt++];
                c->fd = cfd;
                c->conn_id = o->next_conn_id++;
                c->ws_upgraded = (o->kind != FL_NET_WS_SRV);
                char ip[32];
                inet_ntop(FL_AF_INET, &ca.sin_addr, ip, sizeof(ip));
                snprintf(c->peer, sizeof(c->peer), "%s:%u", ip, (unsigned int) ntohs(ca.sin_port));
                fl_net_fire_cb(o, "connect", c->conn_id, (const char *) 0, 0);
            }
        }
        for (int i = 0; i < o->conn_cnt; ++i) {
            FlNetConn *c = &o->conns[i];
            if (c->fd < 0) continue;
            char buf[4096];
            ssize_t n = recv(c->fd, buf, sizeof(buf), 0);
            if (n > 0) {
                o->recv_count++;
                int cp = (int) n < 4095 ? (int) n : 4095;
                memcpy(o->last_data, buf, (size_t) cp);
                o->last_data[cp] = 0;
                o->last_data_len = cp;
                fl_net_fire_cb(o, "data", c->conn_id, buf, (int) n);
            } else if (n == 0) {
                close(c->fd);
                c->fd = -1;
                fl_net_fire_cb(o, "close", c->conn_id, (const char *) 0, 0);
            }
        }
    } else if (o->kind == FL_NET_TCP_CLI || o->kind == FL_NET_WS_CLI) {
        fl_pollfd pfd;
        pfd.fd = o->fd;
        pfd.events = FL_POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, timeout_ms) > 0 && (pfd.revents & FL_POLLIN)) {
            char buf[4096];
            ssize_t n = recv(o->fd, buf, sizeof(buf), 0);
            if (n > 0) {
                o->recv_count++;
                int cp = (int) n < 4095 ? (int) n : 4095;
                memcpy(o->last_data, buf, (size_t) cp);
                o->last_data[cp] = 0;
                o->last_data_len = cp;
                fl_net_fire_cb(o, "data", 1, buf, (int) n);
            }
        }
    } else if (o->kind == FL_NET_UDP_SRV || o->kind == FL_NET_UDP_CLI) {
        fl_pollfd pfd;
        pfd.fd = o->fd;
        pfd.events = FL_POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, timeout_ms) > 0 && (pfd.revents & FL_POLLIN)) {
            char buf[4096];
            fl_sockaddr_in sa;
            fl_socklen_t slen = (fl_socklen_t) sizeof(sa);
            ssize_t n = recvfrom(o->fd, buf, sizeof(buf), 0, &sa, &slen);
            if (n > 0) {
                o->udp_peer = sa;
                o->has_udp_peer = true;
                o->recv_count++;
                int cp = (int) n < 4095 ? (int) n : 4095;
                memcpy(o->last_data, buf, (size_t) cp);
                o->last_data[cp] = 0;
                o->last_data_len = cp;
                fl_net_fire_cb(o, "data", 1, buf, (int) n);
            }
        }
    }
}

void fl_net_tick_all(FakeluaState *s) {
    for (int i = 0; i < g_fl_net_cnt; ++i) {
        if (g_fl_nets[i] && g_fl_nets[i]->owner == s && !g_fl_nets[i]->closed) {
            fl_net_dispatch_one(g_fl_nets[i], 0);
        }
    }
}

static CVar fl_net_m_dispatch(VarClosure *cl, CVar args) {
    (void) cl;
    FlNetObj *o = fl_net_unwrap(g_active_state, flcc_arg(args, 0));
    int ms = flcc_argc(args) >= 2 ? (int) flcc_as_int(flcc_arg(args, 1)) : 0;
    fl_net_dispatch_one(o, ms);
    return flcc_nil();
}

static CVar fl_net_m_send(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlNetObj *o = fl_net_unwrap(s, flcc_arg(args, 0));
    if (o->kind == FL_NET_TCP_SRV || o->kind == FL_NET_WS_SRV) {
        int64_t cid = flcc_as_int(flcc_arg(args, 1));
        int dlen = 0; const char *d = fl_check_str_arg(s, args, 2, "net:send", &dlen);
        for (int i = 0; i < o->conn_cnt; ++i) {
            if (o->conns[i].conn_id == cid && o->conns[i].fd >= 0) {
                send(o->conns[i].fd, d, (size_t) dlen, FL_MSG_NOSIGNAL);
                return flcc_bool(true);
            }
        }
        return flcc_bool(false);
    } else if (o->kind == FL_NET_UDP_SRV) {
        int dlen = 0; const char *d = fl_check_str_arg(s, args, flcc_argc(args) >= 3 ? 2 : 1, "net:send", &dlen);
        if (o->has_udp_peer) {
            sendto(o->fd, d, (size_t) dlen, 0, &o->udp_peer, (fl_socklen_t) sizeof(o->udp_peer));
            return flcc_bool(true);
        }
        return flcc_bool(false);
    } else {
        int dlen = 0; const char *d = fl_check_str_arg(s, args, 1, "net:send", &dlen);
        if (o->kind == FL_NET_UDP_CLI && o->has_udp_peer) {
            sendto(o->fd, d, (size_t) dlen, 0, &o->udp_peer, (fl_socklen_t) sizeof(o->udp_peer));
        } else {
            send(o->fd, d, (size_t) dlen, FL_MSG_NOSIGNAL);
        }
        return flcc_bool(true);
    }
}

static CVar fl_net_m_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    CVar p = fl_table_get_cstr(s, self, "__net_ptr");
    if (p.type_ == VAR_INT && cvar_i(p) != 0) {
        FlNetObj *o = (FlNetObj *) (uintptr_t) cvar_i(p);
        o->closed = true;
        if (o->fd >= 0) { close(o->fd); o->fd = -1; }
        for (int i = 0; i < o->conn_cnt; ++i) {
            if (o->conns[i].fd >= 0) { close(o->conns[i].fd); o->conns[i].fd = -1; }
        }
        fl_table_set_int(s, self, "__net_ptr", 0);
    }
    return flcc_nil();
}

static CVar fl_net_m_close_conn(VarClosure *cl, CVar args) {
    (void) cl;
    FlNetObj *o = fl_net_unwrap(g_active_state, flcc_arg(args, 0));
    int64_t cid = flcc_as_int(flcc_arg(args, 1));
    for (int i = 0; i < o->conn_cnt; ++i) {
        if (o->conns[i].conn_id == cid && o->conns[i].fd >= 0) {
            close(o->conns[i].fd);
            o->conns[i].fd = -1;
            return flcc_bool(true);
        }
    }
    return flcc_bool(false);
}

static CVar fl_net_m_get_port(VarClosure *cl, CVar args) { (void) cl; return flcc_int(fl_net_unwrap(g_active_state, flcc_arg(args, 0))->port); }
static CVar fl_net_m_get_last_data(VarClosure *cl, CVar args) { (void) cl; FlNetObj *o = fl_net_unwrap(g_active_state, flcc_arg(args, 0)); return flcc_string(g_active_state, o->last_data, o->last_data_len); }
static CVar fl_net_m_get_recv_count(VarClosure *cl, CVar args) { (void) cl; return flcc_int(fl_net_unwrap(g_active_state, flcc_arg(args, 0))->recv_count); }
static CVar fl_net_m_get_events(VarClosure *cl, CVar args) { (void) cl; return flcc_int(fl_net_unwrap(g_active_state, flcc_arg(args, 0))->event_count); }
static CVar fl_net_m_get_connid(VarClosure *cl, CVar args) { (void) cl; FlNetObj *o = fl_net_unwrap(g_active_state, flcc_arg(args, 0)); return flcc_int(o->conn_cnt > 0 ? o->conns[o->conn_cnt - 1].conn_id : 1); }
static CVar fl_net_m_get_conn_count(VarClosure *cl, CVar args) {
    (void) cl;
    FlNetObj *o = fl_net_unwrap(g_active_state, flcc_arg(args, 0));
    int active = 0;
    for (int i = 0; i < o->conn_cnt; ++i) if (o->conns[i].fd >= 0) active++;
    return flcc_int(active);
}
static CVar fl_net_m_get_peer(VarClosure *cl, CVar args) {
    (void) cl;
    FlNetObj *o = fl_net_unwrap(g_active_state, flcc_arg(args, 0));
    if (o->conn_cnt > 0) return fl_make_cstr(g_active_state, o->conns[0].peer);
    return fl_make_cstr(g_active_state, "127.0.0.1");
}

static CVar fl_net_wrap(FakeluaState *s, FlNetObj *o) {
    if (g_fl_net_cnt < 64) g_fl_nets[g_fl_net_cnt++] = o;
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__net_ptr", (int64_t) (uintptr_t) o);
    fl_table_set_fn(s, obj, "dispatch", fl_net_m_dispatch);
    fl_table_set_fn(s, obj, "send", fl_net_m_send);
    fl_table_set_fn(s, obj, "close", fl_net_m_close);
    fl_table_set_fn(s, obj, "close_connection", fl_net_m_close_conn);
    fl_table_set_fn(s, obj, "get_events", fl_net_m_get_events);
    fl_table_set_fn(s, obj, "get_last_data", fl_net_m_get_last_data);
    fl_table_set_fn(s, obj, "get_conn_count", fl_net_m_get_conn_count);
    fl_table_set_fn(s, obj, "get_recv_count", fl_net_m_get_recv_count);
    fl_table_set_fn(s, obj, "get_connid", fl_net_m_get_connid);
    fl_table_set_fn(s, obj, "get_port", fl_net_m_get_port);
    fl_table_set_fn(s, obj, "get_peer", fl_net_m_get_peer);
    return obj;
}

static CVar fl_net_create_srv(FakeluaState *s, CVar args, int kind) {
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
    int stype = (kind == FL_NET_UDP_SRV) ? FL_SOCK_DGRAM : FL_SOCK_STREAM;
    int fd = socket(FL_AF_INET, stype, 0);
    if (fd < 0) FakeluaThrowError((State *) s, "net: socket() failed");
    int one = 1;
    setsockopt(fd, FL_SOL_SOCKET, FL_SO_REUSEADDR, &one, (fl_socklen_t) sizeof(one));
    fl_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = (uint16_t) FL_AF_INET;
    addr.sin_port = htons((uint16_t) port);
    if (strcmp(host, "0.0.0.0") == 0 || host[0] == 0) addr.sin_addr = 0;
    else inet_pton(FL_AF_INET, host, &addr.sin_addr);
    if (bind(fd, &addr, (fl_socklen_t) sizeof(addr)) < 0) { close(fd); FakeluaThrowError((State *) s, "net: bind() failed"); }
    if (stype == FL_SOCK_STREAM && listen(fd, 32) < 0) { close(fd); FakeluaThrowError((State *) s, "net: listen() failed"); }
    fl_socklen_t alen = (fl_socklen_t) sizeof(addr);
    getsockname(fd, &addr, &alen);
    fl_net_set_nonblock(fd);

    FlNetObj *o = (FlNetObj *) calloc(1, sizeof(FlNetObj));
    o->owner = s;
    o->kind = kind;
    o->fd = fd;
    o->port = (int) ntohs(addr.sin_port);
    o->next_conn_id = 1;
    if (cb.type_ == VAR_CLOSURE) o->cb_closure = cb;
    else if (cb.type_ == VAR_STRING) snprintf(o->cb_name, sizeof(o->cb_name), "%s", fl_cvar_str_ptr(s, cb, (int *) 0));
    return fl_net_wrap(s, o);
}

static CVar fl_net_create_cli(FakeluaState *s, CVar args, int kind) {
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
    int stype = (kind == FL_NET_UDP_CLI) ? FL_SOCK_DGRAM : FL_SOCK_STREAM;
    int fd = socket(FL_AF_INET, stype, 0);
    if (fd < 0) FakeluaThrowError((State *) s, "net: socket() failed");
    fl_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = (uint16_t) FL_AF_INET;
    addr.sin_port = htons((uint16_t) port);
    inet_pton(FL_AF_INET, strcmp(host, "localhost") == 0 ? "127.0.0.1" : host, &addr.sin_addr);
    if (stype == FL_SOCK_STREAM) {
        if (connect(fd, &addr, (fl_socklen_t) sizeof(addr)) < 0) { close(fd); FakeluaThrowError((State *) s, "net: connect() failed"); }
    }
    fl_net_set_nonblock(fd);
    FlNetObj *o = (FlNetObj *) calloc(1, sizeof(FlNetObj));
    o->owner = s;
    o->kind = kind;
    o->fd = fd;
    o->port = port;
    o->udp_peer = addr;
    o->has_udp_peer = (kind == FL_NET_UDP_CLI);
    if (cb.type_ == VAR_CLOSURE) o->cb_closure = cb;
    else if (cb.type_ == VAR_STRING) snprintf(o->cb_name, sizeof(o->cb_name), "%s", fl_cvar_str_ptr(s, cb, (int *) 0));
    return fl_net_wrap(s, o);
}

static CVar fl_net_server(VarClosure *cl, CVar a) { (void) cl; return fl_net_create_srv(g_active_state, a, FL_NET_TCP_SRV); }
static CVar fl_net_client(VarClosure *cl, CVar a) { (void) cl; return fl_net_create_cli(g_active_state, a, FL_NET_TCP_CLI); }
static CVar fl_net_ws_server(VarClosure *cl, CVar a) { (void) cl; return fl_net_create_srv(g_active_state, a, FL_NET_WS_SRV); }
static CVar fl_net_ws_client(VarClosure *cl, CVar a) { (void) cl; return fl_net_create_cli(g_active_state, a, FL_NET_WS_CLI); }
static CVar fl_net_udp_server(VarClosure *cl, CVar a) { (void) cl; return fl_net_create_srv(g_active_state, a, FL_NET_UDP_SRV); }
static CVar fl_net_udp_client(VarClosure *cl, CVar a) { (void) cl; return fl_net_create_cli(g_active_state, a, FL_NET_UDP_CLI); }

void fl_register_lib_net(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "server", fl_net_server);
    fl_table_set_fn(s, t, "client", fl_net_client);
    fl_table_set_fn(s, t, "ws_server", fl_net_ws_server);
    fl_table_set_fn(s, t, "ws_client", fl_net_ws_client);
    fl_table_set_fn(s, t, "udp_server", fl_net_udp_server);
    fl_table_set_fn(s, t, "udp_client", fl_net_udp_client);
    flcc_set_global(s, "net", t);
}
