// redis module: redis.connect, conn:command, conn:close (native RESP2 over POSIX TCP)
package main;

static bool fl_redis_read_line(int fd, StrBuf *out) {
    out->len = 0;
    out->data[0] = 0;
    char c = 0;
    while (true) {
        ssize_t n = recv(fd, &c, 1, 0);
        if (n <= 0) return false;
        if (c == '\r') {
            recv(fd, &c, 1, 0); // '\n'
            return true;
        }
        out->push_char(c);
    }
}

static CVar fl_redis_read_reply(FakeluaState *s, int fd, int depth) {
    if (depth > 64) FakeluaThrowError((State *) s, "redis: nested reply too deep");
    StrBuf line;
    line.init();
    if (!fl_redis_read_line(fd, &line) || line.len == 0) {
        line.destroy();
        FakeluaThrowError((State *) s, "redis: connection closed");
    }
    char prefix = line.data[0];
    if (prefix == '+') {
        CVar res = flcc_string(s, line.data + 1, (int) line.len - 1);
        line.destroy();
        return res;
    }
    if (prefix == '-') {
        char msg[256];
        snprintf(msg, sizeof(msg), "redis error: %s", line.data + 1);
        line.destroy();
        FakeluaThrowError((State *) s, msg);
    }
    if (prefix == ':') {
        int64_t iv = (int64_t) strtoll(line.data + 1, (char **) 0, 10);
        line.destroy();
        return flcc_int(iv);
    }
    if (prefix == '$') {
        int64_t blen = (int64_t) strtoll(line.data + 1, (char **) 0, 10);
        line.destroy();
        if (blen < 0) return flcc_nil();
        char *buf = (char *) malloc((size_t) blen + 2);
        int64_t got = 0;
        while (got < blen) {
            ssize_t n = recv(fd, buf + got, (size_t) (blen - got), 0);
            if (n <= 0) { free(buf); FakeluaThrowError((State *) s, "redis: truncated bulk string"); }
            got += n;
        }
        char crlf[2];
        recv(fd, crlf, 2, 0);
        CVar res = flcc_string(s, buf, (int) blen);
        free(buf);
        return res;
    }
    if (prefix == '*') {
        int64_t cnt = (int64_t) strtoll(line.data + 1, (char **) 0, 10);
        line.destroy();
        if (cnt < 0) return flcc_nil();
        CVar arr = fl_table_new(s);
        for (int64_t i = 1; i <= cnt; ++i) {
            fl_table_rawset(s, cvar_t(arr), flcc_int(i), fl_redis_read_reply(s, fd, depth + 1));
        }
        return arr;
    }
    line.destroy();
    return flcc_nil();
}

static CVar fl_redis_command(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    int fd = (int) flcc_as_int(fl_table_get_cstr(s, self, "__redis_fd"));
    if (fd < 0) FakeluaThrowError((State *) s, "redis: connection is closed");
    int argc = flcc_argc(args);
    if (argc < 2) FakeluaThrowError((State *) s, "redis:command: command expected");

    StrBuf cmd;
    cmd.init();
    CVar a1 = flcc_arg(args, 1);
    if (a1.type_ == VAR_TABLE && cvar_t(a1)) {
        int64_t n = fl_table_rawlen(cvar_t(a1));
        cmd.push_char('*'); cmd.append_int(n); cmd.append("\r\n");
        for (int64_t i = 1; i <= n; ++i) {
            int l = 0; const char *cs = fl_cvar_str_ptr(s, fl_table_rawget(cvar_t(a1), flcc_int(i)), &l);
            cmd.push_char('$'); cmd.append_int(l); cmd.append("\r\n");
            cmd.append_n(cs, (size_t) l); cmd.append("\r\n");
        }
    } else {
        int n = argc - 1;
        cmd.push_char('*'); cmd.append_int(n); cmd.append("\r\n");
        for (int i = 1; i < argc; ++i) {
            int l = 0; const char *cs = fl_cvar_str_ptr(s, flcc_arg(args, i), &l);
            cmd.push_char('$'); cmd.append_int(l); cmd.append("\r\n");
            cmd.append_n(cs, (size_t) l); cmd.append("\r\n");
        }
    }
    send(fd, cmd.data, cmd.len, FL_MSG_NOSIGNAL);
    cmd.destroy();
    return fl_redis_read_reply(s, fd, 0);
}

static CVar fl_redis_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    int fd = (int) flcc_as_int(fl_table_get_cstr(s, self, "__redis_fd"));
    if (fd >= 0) {
        close(fd);
        fl_table_set_int(s, self, "__redis_fd", -1);
    }
    return flcc_nil();
}

static CVar fl_redis_connect(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    const char *host = "127.0.0.1";
    int port = 6379;
    CVar a0 = flcc_arg(args, 0);
    if (a0.type_ == VAR_TABLE) {
        CVar vh = fl_table_get_cstr(s, a0, "host");
        if (vh.type_ == VAR_STRING) host = fl_cvar_str_ptr(s, vh, (int *) 0);
        CVar vp = fl_table_get_cstr(s, a0, "port");
        if (vp.type_ == VAR_INT) port = (int) cvar_i(vp);
    } else if (a0.type_ == VAR_STRING) {
        host = fl_cvar_str_ptr(s, a0, (int *) 0);
        if (flcc_argc(args) >= 2) port = (int) flcc_as_int(flcc_arg(args, 1));
    }
    int fd = socket(FL_AF_INET, FL_SOCK_STREAM, 0);
    if (fd < 0) FakeluaThrowError((State *) s, "redis.connect: socket() failed");
    fl_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = (uint16_t) FL_AF_INET;
    addr.sin_port = htons((uint16_t) port);
    inet_pton(FL_AF_INET, strcmp(host, "localhost") == 0 ? "127.0.0.1" : host, &addr.sin_addr);
    if (connect(fd, &addr, (fl_socklen_t) sizeof(addr)) < 0) {
        close(fd);
        FakeluaThrowError((State *) s, "redis.connect: connect() failed");
    }
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__redis_fd", fd);
    fl_table_set_fn(s, obj, "command", fl_redis_command);
    fl_table_set_fn(s, obj, "close", fl_redis_close);
    return obj;
}

void fl_register_lib_redis(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "connect", fl_redis_connect);
    flcc_set_global(s, "redis", t);
}
