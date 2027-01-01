// csv module: csv.decode, csv.encode
package main;

static CVar fl_csv_decode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "csv.decode", &len);
    char sep = ',';
    if (flcc_argc(args_multi) >= 2 && flcc_arg(args_multi, 1).type_ != VAR_NIL) {
        int slen = 0;
        const char *ss = fl_cvar_str_ptr(s, flcc_arg(args_multi, 1), &slen);
        if (slen > 0) sep = ss[0];
    }
    CVar rows = fl_table_new(s);
    int64_t row_idx = 1;
    int pos = 0;
    if (len >= 3 && (unsigned char) str[0] == 0xEF && (unsigned char) str[1] == 0xBB && (unsigned char) str[2] == 0xBF) pos = 3;
    while (pos < len) {
        int scan = pos;
        while (scan < len && (str[scan] == ' ' || str[scan] == '\t' || str[scan] == '\r')) scan++;
        if (scan < len && str[scan] == '\n') { pos = scan + 1; continue; }
        break;
    }
    while (pos < len) {
        CVar row = fl_table_new(s);
        int64_t col_idx = 1;
        bool row_has_data = false;
        while (true) {
            StrBuf field;
            field.init();
            if (pos < len && str[pos] == '"') {
                pos++;
                row_has_data = true;
                bool closed = false;
                while (pos < len) {
                    if (str[pos] == '"') {
                        if (pos + 1 < len && str[pos + 1] == '"') {
                            field.push_char('"');
                            pos += 2;
                        } else {
                            pos++;
                            closed = true;
                            break;
                        }
                    } else {
                        field.push_char(str[pos++]);
                    }
                }
                if (!closed) { field.destroy(); FakeluaThrowError((State *) s, "CSV parse error: unterminated quoted field"); }
                while (pos < len && (str[pos] == ' ' || str[pos] == '\t')) pos++;
                if (pos < len && str[pos] != sep && str[pos] != '\n' && str[pos] != '\r') {
                    field.destroy();
                    FakeluaThrowError((State *) s, "CSV parse error: unexpected character after closing quote");
                }
            } else {
                while (pos < len && str[pos] != sep && str[pos] != '\n' && str[pos] != '\r') {
                    field.push_char(str[pos++]);
                    row_has_data = true;
                }
            }
            CVar val = flcc_string(s, field.data, (int) field.len);
            field.destroy();
            fl_table_rawset(s, cvar_t(row), flcc_int(col_idx++), val);
            if (pos < len && str[pos] == sep) {
                pos++;
                row_has_data = true;
                continue;
            }
            if (pos < len && str[pos] == '\r') pos++;
            if (pos < len && str[pos] == '\n') pos++;
            break;
        }
        if (row_has_data || col_idx > 2) {
            fl_table_rawset(s, cvar_t(rows), flcc_int(row_idx++), row);
        }
    }
    return rows;
}

static void fl_csv_append_field(StrBuf *sb, const char *s, int len, char sep) {
    bool need_quote = false;
    for (int i = 0; i < len; ++i) {
        if (s[i] == sep || s[i] == '"' || s[i] == '\n' || s[i] == '\r') {
            need_quote = true;
            break;
        }
    }
    if (!need_quote) {
        sb->append_n(s, (size_t) len);
        return;
    }
    sb->push_char('"');
    for (int i = 0; i < len; ++i) {
        if (s[i] == '"') sb->append("\"\"");
        else sb->push_char(s[i]);
    }
    sb->push_char('"');
}

static CVar fl_csv_encode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    if (a0.type_ != VAR_TABLE) FakeluaThrowError((State *) s, "bad argument #1 to 'csv.encode' (table expected)");
    char sep = ',';
    if (flcc_argc(args_multi) >= 2 && flcc_arg(args_multi, 1).type_ != VAR_NIL) {
        int slen = 0;
        const char *ss = fl_cvar_str_ptr(s, flcc_arg(args_multi, 1), &slen);
        if (slen > 0) sep = ss[0];
    }
    StrBuf sb;
    sb.init();
    int rn = 0;
    FlKV *rkvs = fl_collect_kvs(cvar_t(a0), &rn);
    int irn = 0;
    for (int i = 0; i < rn; ++i) {
        if (rkvs[i].key.type_ == VAR_INT) rkvs[irn++] = rkvs[i];
    }
    fl_sort_kvs_by_int(rkvs, irn);
    for (int i = 0; i < irn; ++i) {
        if (i > 0) sb.push_char('\n');
        CVar rv = rkvs[i].val;
        if (rv.type_ == VAR_TABLE && cvar_t(rv)) {
            int fn = 0;
            FlKV *fkvs = fl_collect_kvs(cvar_t(rv), &fn);
            int ifn = 0;
            for (int j = 0; j < fn; ++j) {
                if (fkvs[j].key.type_ == VAR_INT) fkvs[ifn++] = fkvs[j];
            }
            fl_sort_kvs_by_int(fkvs, ifn);
            for (int j = 0; j < ifn; ++j) {
                if (j > 0) sb.push_char(sep);
                CVar fv = fkvs[j].val;
                if (fv.type_ == VAR_NIL) continue;
                int flen = 0;
                const char *fs = fl_cvar_str_ptr(s, fv, &flen);
                fl_csv_append_field(&sb, fs, flen, sep);
            }
            free(fkvs);
        } else {
            int flen = 0;
            const char *fs = fl_cvar_str_ptr(s, rv, &flen);
            fl_csv_append_field(&sb, fs, flen, sep);
        }
    }
    free(rkvs);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

void fl_register_lib_csv(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "decode", fl_csv_decode);
    fl_table_set_fn(s, t, "encode", fl_csv_encode);
    flcc_set_global(s, "csv", t);
}
