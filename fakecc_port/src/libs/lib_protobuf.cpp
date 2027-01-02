// protobuf module: protobuf.load, protobuf.encode, protobuf.decode, protobuf.types, protobuf.fields
package main;

const int FL_PB_INT32 = 1;
const int FL_PB_INT64 = 2;
const int FL_PB_UINT32 = 3;
const int FL_PB_UINT64 = 4;
const int FL_PB_SINT32 = 5;
const int FL_PB_SINT64 = 6;
const int FL_PB_BOOL = 7;
const int FL_PB_FLOAT = 8;
const int FL_PB_DOUBLE = 9;
const int FL_PB_STRING = 10;
const int FL_PB_BYTES = 11;
const int FL_PB_FIXED32 = 12;
const int FL_PB_FIXED64 = 13;
const int FL_PB_SFIXED32 = 14;
const int FL_PB_SFIXED64 = 15;
const int FL_PB_MESSAGE = 16;
const int FL_PB_ENUM = 17;

typedef struct FlPbField {
    char name[64];
    char type_name[64];
    int kind;
    int number;
    bool repeated;
    bool is_map;
    int map_key_kind;
    int map_value_kind;
    char map_value_type[64];
} FlPbField;

typedef struct FlPbMessage {
    FakeluaState *owner;
    char name[128];
    FlPbField *fields;
    int field_cnt;
    int field_cap;
} FlPbMessage;

static FlPbMessage *g_fl_pb_msgs = (FlPbMessage *) 0;
static int g_fl_pb_msg_cnt = 0;
static int g_fl_pb_msg_cap = 0;

static FlPbMessage *fl_pb_find_msg(FakeluaState *s, const char *name) {
    for (int i = g_fl_pb_msg_cnt - 1; i >= 0; --i) {
        if (g_fl_pb_msgs[i].owner == s && strcmp(g_fl_pb_msgs[i].name, name) == 0) return &g_fl_pb_msgs[i];
    }
    return (FlPbMessage *) 0;
}

static FlPbMessage *fl_pb_add_msg(FakeluaState *s, const char *name) {
    if (g_fl_pb_msg_cnt >= g_fl_pb_msg_cap) {
        g_fl_pb_msg_cap = g_fl_pb_msg_cap ? g_fl_pb_msg_cap * 2 : 16;
        g_fl_pb_msgs = (FlPbMessage *) realloc(g_fl_pb_msgs, (size_t) g_fl_pb_msg_cap * sizeof(FlPbMessage));
    }
    FlPbMessage *m = &g_fl_pb_msgs[g_fl_pb_msg_cnt++];
    memset(m, 0, sizeof(FlPbMessage));
    m->owner = s;
    snprintf(m->name, sizeof(m->name), "%s", name);
    return m;
}


static char g_fl_pb_enums[64][64];
static FakeluaState *g_fl_pb_enum_owner[64];
static int g_fl_pb_enum_cnt = 0;

static void fl_pb_add_enum(FakeluaState *s, const char *name) {
    if (!name || !name[0] || g_fl_pb_enum_cnt >= 64) return;
    for (int i = 0; i < g_fl_pb_enum_cnt; ++i) {
        if (g_fl_pb_enum_owner[i] == s && strcmp(g_fl_pb_enums[i], name) == 0) return;
    }
    g_fl_pb_enum_owner[g_fl_pb_enum_cnt] = s;
    snprintf(g_fl_pb_enums[g_fl_pb_enum_cnt], 64, "%s", name);
    g_fl_pb_enum_cnt++;
}

static bool fl_pb_is_enum(FakeluaState *s, const char *name) {
    for (int i = 0; i < g_fl_pb_enum_cnt; ++i) {
        if (g_fl_pb_enum_owner[i] == s && strcmp(g_fl_pb_enums[i], name) == 0) return true;
    }
    return false;
}

static int fl_pb_type_kind(const char *t) {
    if (strcmp(t, "int32") == 0) return FL_PB_INT32;
    if (strcmp(t, "int64") == 0) return FL_PB_INT64;
    if (strcmp(t, "uint32") == 0) return FL_PB_UINT32;
    if (strcmp(t, "uint64") == 0) return FL_PB_UINT64;
    if (strcmp(t, "sint32") == 0) return FL_PB_SINT32;
    if (strcmp(t, "sint64") == 0) return FL_PB_SINT64;
    if (strcmp(t, "bool") == 0) return FL_PB_BOOL;
    if (strcmp(t, "float") == 0) return FL_PB_FLOAT;
    if (strcmp(t, "double") == 0) return FL_PB_DOUBLE;
    if (strcmp(t, "string") == 0) return FL_PB_STRING;
    if (strcmp(t, "bytes") == 0) return FL_PB_BYTES;
    if (strcmp(t, "fixed32") == 0) return FL_PB_FIXED32;
    if (strcmp(t, "fixed64") == 0) return FL_PB_FIXED64;
    if (strcmp(t, "sfixed32") == 0) return FL_PB_SFIXED32;
    if (strcmp(t, "sfixed64") == 0) return FL_PB_SFIXED64;
    return FL_PB_MESSAGE;
}

static void fl_pb_skip_ws(const char *src, int len, int *pos) {
    while (*pos < len) {
        char c = src[*pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { (*pos)++; continue; }
        if (c == '/' && *pos + 1 < len && src[*pos + 1] == '/') {
            while (*pos < len && src[*pos] != '\n') (*pos)++;
            continue;
        }
        if (c == '/' && *pos + 1 < len && src[*pos + 1] == '*') {
            *pos += 2;
            while (*pos + 1 < len && !(src[*pos] == '*' && src[*pos + 1] == '/')) (*pos)++;
            if (*pos + 1 < len) *pos += 2;
            continue;
        }
        break;
    }
}

static bool fl_pb_read_ident(const char *src, int len, int *pos, char *out, int cap) {
    fl_pb_skip_ws(src, len, pos);
    int st = *pos;
    while (*pos < len) {
        char c = src[*pos];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.') (*pos)++;
        else break;
    }
    int n = *pos - st;
    if (n <= 0) return false;
    if (n >= cap) n = cap - 1;
    memcpy(out, src + st, (size_t) n);
    out[n] = 0;
    return true;
}

static void fl_pb_parse_message_body(FakeluaState *s, const char *src, int len, int *pos, FlPbMessage *msg, const char *prefix) {
    fl_pb_skip_ws(src, len, pos);
    if (*pos < len && src[*pos] == '{') (*pos)++;
    while (*pos < len) {
        fl_pb_skip_ws(src, len, pos);
        if (*pos >= len) break;
        if (src[*pos] == '}') { (*pos)++; break; }
        char tok[64];
        if (!fl_pb_read_ident(src, len, pos, tok, sizeof(tok))) { (*pos)++; continue; }
        if (strcmp(tok, "message") == 0) {
            char subname[64];
            if (fl_pb_read_ident(src, len, pos, subname, sizeof(subname))) {
                char fq[128];
                if (prefix && prefix[0]) snprintf(fq, sizeof(fq), "%s.%s", prefix, subname);
                else snprintf(fq, sizeof(fq), "%s", subname);
                FlPbMessage *sub = fl_pb_add_msg(s, fq);
                fl_pb_parse_message_body(s, src, len, pos, sub, fq);
            }
            continue;
        }
        if (strcmp(tok, "enum") == 0 || strcmp(tok, "oneof") == 0) {
            char ign[64];
            fl_pb_read_ident(src, len, pos, ign, sizeof(ign));
            if (strcmp(tok, "enum") == 0) fl_pb_add_enum(s, ign);
            fl_pb_skip_ws(src, len, pos);
            if (*pos < len && src[*pos] == '{') {
                int d = 1; (*pos)++;
                while (*pos < len && d > 0) {
                    if (src[*pos] == '{') d++;
                    else if (src[*pos] == '}') d--;
                    (*pos)++;
                }
            }
            continue;
        }
        if (strcmp(tok, "reserved") == 0 || strcmp(tok, "option") == 0) {
            while (*pos < len && src[*pos] != ';') (*pos)++;
            if (*pos < len) (*pos)++;
            continue;
        }
        bool is_map = false;
        int map_key_kind = 0;
        int map_value_kind = 0;
        char map_value_type[64];
        map_value_type[0] = 0;
        bool rep = false;
        char tname[64];
        if (strcmp(tok, "map") == 0) {
            is_map = true;
            rep = true;
            fl_pb_skip_ws(src, len, pos);
            if (*pos < len && src[*pos] == '<') (*pos)++;
            char ktype[64];
            fl_pb_read_ident(src, len, pos, ktype, sizeof(ktype));
            fl_pb_skip_ws(src, len, pos);
            if (*pos < len && src[*pos] == ',') (*pos)++;
            fl_pb_read_ident(src, len, pos, map_value_type, sizeof(map_value_type));
            fl_pb_skip_ws(src, len, pos);
            if (*pos < len && src[*pos] == '>') (*pos)++;
            map_key_kind = fl_pb_type_kind(ktype);
            map_value_kind = fl_pb_type_kind(map_value_type);
            strcpy(tname, "map");
        } else if (strcmp(tok, "repeated") == 0) {
            rep = true;
            fl_pb_read_ident(src, len, pos, tname, sizeof(tname));
        } else if (strcmp(tok, "optional") == 0 || strcmp(tok, "required") == 0) {
            fl_pb_read_ident(src, len, pos, tname, sizeof(tname));
        } else {
            strcpy(tname, tok);
        }
        char fname[64];
        if (!fl_pb_read_ident(src, len, pos, fname, sizeof(fname))) continue;
        fl_pb_skip_ws(src, len, pos);
        if (*pos < len && src[*pos] == '=') (*pos)++;
        char num_s[32];
        int fnum = 0;
        if (fl_pb_read_ident(src, len, pos, num_s, sizeof(num_s))) fnum = (int) strtoll(num_s, (char **) 0, 10);
        while (*pos < len && src[*pos] != ';' && src[*pos] != '}') (*pos)++;
        if (*pos < len && src[*pos] == ';') (*pos)++;
        if (fnum > 0) {
            if (msg->field_cnt >= msg->field_cap) {
                msg->field_cap = msg->field_cap ? msg->field_cap * 2 : 8;
                msg->fields = (FlPbField *) realloc(msg->fields, (size_t) msg->field_cap * sizeof(FlPbField));
            }
            FlPbField *f = &msg->fields[msg->field_cnt++];
            snprintf(f->name, sizeof(f->name), "%s", fname);
            snprintf(f->type_name, sizeof(f->type_name), "%s", tname);
            f->kind = fl_pb_type_kind(tname);
            if (!is_map && f->kind == FL_PB_MESSAGE && fl_pb_is_enum(s, tname)) f->kind = FL_PB_ENUM;
            if (is_map && map_value_kind == FL_PB_MESSAGE && fl_pb_is_enum(s, map_value_type)) map_value_kind = FL_PB_ENUM;
            f->number = fnum;
            f->repeated = rep;
            f->is_map = is_map;
            f->map_key_kind = map_key_kind;
            f->map_value_kind = map_value_kind;
            snprintf(f->map_value_type, sizeof(f->map_value_type), "%s", map_value_type);
        }
    }
}

static CVar fl_pb_load(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *src = fl_check_str_arg(s, args, 0, "protobuf.load", &len);
    int pos = 0;
    char pkg[64];
    pkg[0] = 0;
    while (pos < len) {
        fl_pb_skip_ws(src, len, &pos);
        if (pos >= len) break;
        char tok[64];
        if (!fl_pb_read_ident(src, len, &pos, tok, sizeof(tok))) { pos++; continue; }
        if (strcmp(tok, "syntax") == 0 || strcmp(tok, "import") == 0 || strcmp(tok, "option") == 0) {
            while (pos < len && src[pos] != ';') pos++;
            if (pos < len) pos++;
            continue;
        }
        if (strcmp(tok, "package") == 0) {
            fl_pb_read_ident(src, len, &pos, pkg, sizeof(pkg));
            while (pos < len && src[pos] != ';') pos++;
            if (pos < len) pos++;
            continue;
        }
        if (strcmp(tok, "message") == 0) {
            char mname[64];
            if (fl_pb_read_ident(src, len, &pos, mname, sizeof(mname))) {
                char fq[128];
                if (pkg[0]) snprintf(fq, sizeof(fq), "%s.%s", pkg, mname);
                else snprintf(fq, sizeof(fq), "%s", mname);
                FlPbMessage *m = fl_pb_add_msg(s, fq);
                fl_pb_parse_message_body(s, src, len, &pos, m, fq);
            }
            continue;
        }
        if (strcmp(tok, "enum") == 0) {
            char ign[64];
            fl_pb_read_ident(src, len, &pos, ign, sizeof(ign));
            fl_pb_add_enum(s, ign);
            fl_pb_skip_ws(src, len, &pos);
            if (pos < len && src[pos] == '{') {
                int d = 1; pos++;
                while (pos < len && d > 0) { if (src[pos] == '{') d++; else if (src[pos] == '}') d--; pos++; }
            }
            continue;
        }
    }
    return fl_make_cstr(s, "ok");
}

static void fl_pb_encode_msg_buf(FakeluaState *s, FlPbMessage *msg, CVar tbl, StrBuf *sb, int depth);

static bool fl_pb_is_array(VarTable *t, int64_t *out_len) {
    if (!t) { *out_len = 0; return false; }
    int64_t seq = fl_table_rawlen(t);
    if (seq <= 0) { *out_len = 0; return false; }
    int64_t kv = 0;
    bool ok = true;
    for (uint32_t i = 0; i < t->arr_size_; ++i) {
        if (t->arr_[i].type_ == VAR_NIL) continue;
        kv++;
        if ((int64_t) i + 1 > seq) ok = false;
    }
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            CVar k = ((VarEntry *)&t->quick_data_[i])->key;
            CVar v = ((VarEntry *)&t->quick_data_[i])->val;
            if (k.type_ == VAR_NIL || v.type_ == VAR_NIL) continue;
            kv++;
            if (k.type_ != VAR_INT || cvar_i(k) < 1 || cvar_i(k) > seq) ok = false;
        }
    } else {
        for (uint32_t i = 0; i < t->count_; ++i) {
            TableNode *node = &t->nodes_[t->active_list_[i]];
            CVar k = node->entry.key;
            CVar v = node->entry.val;
            if (k.type_ == VAR_NIL || v.type_ == VAR_NIL) continue;
            kv++;
            if (k.type_ != VAR_INT || cvar_i(k) < 1 || cvar_i(k) > seq) ok = false;
        }
    }
    if (!ok || kv != seq) { *out_len = 0; return false; }
    *out_len = seq;
    return true;
}

static bool fl_pb_table_empty(VarTable *t) {
    int64_t n = 0;
    if (!t) return true;
    for (uint32_t i = 0; i < t->arr_size_; ++i) if (t->arr_[i].type_ != VAR_NIL) n++;
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            CVar k = ((VarEntry *)&t->quick_data_[i])->key;
            CVar v = ((VarEntry *)&t->quick_data_[i])->val;
            if (k.type_ != VAR_NIL && v.type_ != VAR_NIL) n++;
        }
    } else {
        for (uint32_t i = 0; i < t->count_; ++i) {
            TableNode *node = &t->nodes_[t->active_list_[i]];
            if (node->entry.key.type_ != VAR_NIL && node->entry.val.type_ != VAR_NIL) n++;
        }
    }
    return n == 0;
}

static void fl_pb_encode_scalar_payload(FakeluaState *s, int k, CVar v, StrBuf *sb) {
    if (k == FL_PB_INT32 || k == FL_PB_INT64 || k == FL_PB_UINT32 || k == FL_PB_UINT64 || k == FL_PB_ENUM) {
        fl_ser_write_varint(sb, (uint64_t) flcc_as_int(v));
    } else if (k == FL_PB_SINT32 || k == FL_PB_SINT64) {
        fl_ser_write_varint(sb, fl_ser_zigzag_enc(flcc_as_int(v)));
    } else if (k == FL_PB_BOOL) {
        fl_ser_write_varint(sb, fl_is_truthy(v) ? 1ULL : 0ULL);
    } else if (k == FL_PB_FIXED64 || k == FL_PB_SFIXED64) {
        uint64_t u = (uint64_t) flcc_as_int(v);
        char b[8]; memcpy(b, &u, 8); sb->append_n(b, 8);
    } else if (k == FL_PB_DOUBLE) {
        double d = flcc_as_float(v);
        char b[8]; memcpy(b, &d, 8); sb->append_n(b, 8);
    } else if (k == FL_PB_FIXED32 || k == FL_PB_SFIXED32) {
        uint32_t u = (uint32_t) flcc_as_int(v);
        char b[4]; memcpy(b, &u, 4); sb->append_n(b, 4);
    } else if (k == FL_PB_FLOAT) {
        float fv = (float) flcc_as_float(v);
        char b[4]; memcpy(b, &fv, 4); sb->append_n(b, 4);
    } else if (k == FL_PB_STRING || k == FL_PB_BYTES) {
        int sl = 0; const char *sp = fl_cvar_str_ptr(s, v, &sl);
        fl_ser_write_varint(sb, (uint64_t) sl);
        sb->append_n(sp, (size_t) sl);
    }
}

static int fl_pb_wire_of(int k) {
    if (k == FL_PB_FIXED64 || k == FL_PB_SFIXED64 || k == FL_PB_DOUBLE) return 1;
    if (k == FL_PB_FIXED32 || k == FL_PB_SFIXED32 || k == FL_PB_FLOAT) return 5;
    if (k == FL_PB_STRING || k == FL_PB_BYTES || k == FL_PB_MESSAGE) return 2;
    return 0;
}

static void fl_pb_encode_field_val(FakeluaState *s, FlPbField *f, CVar v, StrBuf *sb, int depth) {
    if (v.type_ == VAR_NIL) return;
    int k = f->kind;
    if (k == FL_PB_MESSAGE && v.type_ == VAR_TABLE && cvar_t(v)) {
        FlPbMessage *sub = fl_pb_find_msg(s, f->type_name);
        if (!sub) return;
        StrBuf sub_sb;
        sub_sb.init();
        fl_pb_encode_msg_buf(s, sub, v, &sub_sb, depth + 1);
        fl_ser_write_varint(sb, (uint64_t) ((f->number << 3) | 2));
        fl_ser_write_varint(sb, (uint64_t) sub_sb.len);
        sb->append_n(sub_sb.data, sub_sb.len);
        sub_sb.destroy();
        return;
    }
    fl_ser_write_varint(sb, (uint64_t) ((f->number << 3) | fl_pb_wire_of(k)));
    fl_pb_encode_scalar_payload(s, k, v, sb);
}

static void fl_pb_encode_map(FakeluaState *s, FlPbField *f, CVar val, StrBuf *sb, int depth) {
    if (val.type_ != VAR_TABLE || !cvar_t(val)) return;
    VarTable *t = cvar_t(val);
    for (uint32_t i = 0; i < t->arr_size_; ++i) {
        if (t->arr_[i].type_ == VAR_NIL) continue;
        CVar key = flcc_int((int64_t) i + 1);
        CVar mv = t->arr_[i];
        StrBuf entry;
        entry.init();
        fl_ser_write_varint(&entry, (uint64_t) ((1 << 3) | fl_pb_wire_of(f->map_key_kind)));
        fl_pb_encode_scalar_payload(s, f->map_key_kind, key, &entry);
        if (f->map_value_kind == FL_PB_MESSAGE) {
            FlPbMessage *sub = fl_pb_find_msg(s, f->map_value_type);
            StrBuf sub_sb;
            sub_sb.init();
            if (sub) fl_pb_encode_msg_buf(s, sub, mv, &sub_sb, depth + 1);
            fl_ser_write_varint(&entry, (uint64_t) ((2 << 3) | 2));
            fl_ser_write_varint(&entry, (uint64_t) sub_sb.len);
            entry.append_n(sub_sb.data, sub_sb.len);
            sub_sb.destroy();
        } else {
            fl_ser_write_varint(&entry, (uint64_t) ((2 << 3) | fl_pb_wire_of(f->map_value_kind)));
            fl_pb_encode_scalar_payload(s, f->map_value_kind, mv, &entry);
        }
        fl_ser_write_varint(sb, (uint64_t) ((f->number << 3) | 2));
        fl_ser_write_varint(sb, (uint64_t) entry.len);
        sb->append_n(entry.data, entry.len);
        entry.destroy();
    }
    uint32_t hc = t->count_;
    for (uint32_t i = 0; i < hc; ++i) {
        CVar key;
        CVar mv;
        if (t->bucket_count_ == 0) {
            key = ((VarEntry *)&t->quick_data_[i])->key;
            mv = ((VarEntry *)&t->quick_data_[i])->val;
        } else {
            TableNode *node = &t->nodes_[t->active_list_[i]];
            key = node->entry.key;
            mv = node->entry.val;
        }
        if (key.type_ == VAR_NIL || mv.type_ == VAR_NIL) continue;
        StrBuf entry;
        entry.init();
        fl_ser_write_varint(&entry, (uint64_t) ((1 << 3) | fl_pb_wire_of(f->map_key_kind)));
        fl_pb_encode_scalar_payload(s, f->map_key_kind, key, &entry);
        if (f->map_value_kind == FL_PB_MESSAGE) {
            FlPbMessage *sub = fl_pb_find_msg(s, f->map_value_type);
            StrBuf sub_sb;
            sub_sb.init();
            if (sub) fl_pb_encode_msg_buf(s, sub, mv, &sub_sb, depth + 1);
            fl_ser_write_varint(&entry, (uint64_t) ((2 << 3) | 2));
            fl_ser_write_varint(&entry, (uint64_t) sub_sb.len);
            entry.append_n(sub_sb.data, sub_sb.len);
            sub_sb.destroy();
        } else {
            fl_ser_write_varint(&entry, (uint64_t) ((2 << 3) | fl_pb_wire_of(f->map_value_kind)));
            fl_pb_encode_scalar_payload(s, f->map_value_kind, mv, &entry);
        }
        fl_ser_write_varint(sb, (uint64_t) ((f->number << 3) | 2));
        fl_ser_write_varint(sb, (uint64_t) entry.len);
        sb->append_n(entry.data, entry.len);
        entry.destroy();
    }
}

static void fl_pb_encode_msg_buf(FakeluaState *s, FlPbMessage *msg, CVar tbl, StrBuf *sb, int depth) {
    if (depth > 64) FakeluaThrowError((State *) s, "protobuf.encode: nesting too deep");
    if (tbl.type_ != VAR_TABLE || !cvar_t(tbl)) return;
    for (int i = 0; i < msg->field_cnt; ++i) {
        FlPbField *f = &msg->fields[i];
        CVar val = fl_table_get_cstr(s, tbl, f->name);
        if (val.type_ == VAR_NIL) continue;
        if (f->is_map) {
            if (val.type_ == VAR_TABLE && fl_pb_table_empty(cvar_t(val))) continue;
            fl_pb_encode_map(s, f, val, sb, depth);
            continue;
        }
        if (f->repeated && val.type_ == VAR_TABLE && cvar_t(val)) {
            int64_t alen = 0;
            if (fl_pb_is_array(cvar_t(val), &alen)) {
                for (int64_t j = 1; j <= alen; ++j) {
                    fl_pb_encode_field_val(s, f, fl_table_rawget(cvar_t(val), flcc_int(j)), sb, depth);
                }
            } else if (!fl_pb_table_empty(cvar_t(val))) {
                fl_pb_encode_field_val(s, f, val, sb, depth);
            }
        } else if (f->repeated) {
            fl_pb_encode_field_val(s, f, val, sb, depth);
        } else {
            fl_pb_encode_field_val(s, f, val, sb, depth);
        }
    }
}

static CVar fl_pb_decode_msg_buf(FakeluaState *s, FlPbMessage *msg, const uint8_t *buf, int len, int depth);

static CVar fl_pb_decode_scalar_at(FakeluaState *s, int kind, const uint8_t *buf, int len, int *pos, int wtype) {
    if (wtype == 0) {
        uint64_t u = fl_ser_read_varint(s, buf, len, pos);
        if (kind == FL_PB_BOOL) return flcc_bool(u != 0);
        if (kind == FL_PB_SINT32 || kind == FL_PB_SINT64) return flcc_int(fl_ser_zigzag_dec(u));
        return flcc_int((int64_t) u);
    }
    if (wtype == 1) {
        if (*pos + 8 > len) FakeluaThrowError((State *) s, "protobuf.decode: truncated 64-bit");
        CVar val = flcc_nil();
        if (kind == FL_PB_DOUBLE) { double d = 0.0; memcpy(&d, buf + *pos, 8); val = flcc_float(d); }
        else { int64_t iv = 0; memcpy(&iv, buf + *pos, 8); val = flcc_int(iv); }
        *pos += 8;
        return val;
    }
    if (wtype == 5) {
        if (*pos + 4 > len) FakeluaThrowError((State *) s, "protobuf.decode: truncated 32-bit");
        CVar val = flcc_nil();
        if (kind == FL_PB_FLOAT) { float fv = 0.0f; memcpy(&fv, buf + *pos, 4); val = flcc_float((double) fv); }
        else { int32_t iv = 0; memcpy(&iv, buf + *pos, 4); val = flcc_int((int64_t) iv); }
        *pos += 4;
        return val;
    }
    if (wtype == 2) {
        uint64_t blen = fl_ser_read_varint(s, buf, len, pos);
        if (blen > (uint64_t) (len - *pos)) FakeluaThrowError((State *) s, "protobuf.decode: truncated length-delimited");
        CVar val = flcc_string(s, (const char *) (buf + *pos), (int) blen);
        *pos += (int) blen;
        return val;
    }
    FakeluaThrowError((State *) s, "protobuf.decode: unsupported wire type");
    return flcc_nil();
}

static void fl_pb_skip_value(FakeluaState *s, const uint8_t *buf, int len, int *pos, int wtype) {
    if (wtype == 0) { fl_ser_read_varint(s, buf, len, pos); return; }
    if (wtype == 1) { *pos += 8; return; }
    if (wtype == 5) { *pos += 4; return; }
    if (wtype == 2) {
        uint64_t blen = fl_ser_read_varint(s, buf, len, pos);
        *pos += (int) blen;
        return;
    }
    FakeluaThrowError((State *) s, "protobuf.decode: unsupported wire type");
}

static CVar fl_pb_decode_msg_buf(FakeluaState *s, FlPbMessage *msg, const uint8_t *buf, int len, int depth) {
    if (depth > 64) FakeluaThrowError((State *) s, "protobuf.decode: nesting too deep");
    CVar tbl = fl_table_new(s);
    int pos = 0;
    while (pos < len) {
        uint64_t tag = fl_ser_read_varint(s, buf, len, &pos);
        int fnum = (int) (tag >> 3);
        int wtype = (int) (tag & 7);
        FlPbField *f = (FlPbField *) 0;
        for (int i = 0; i < msg->field_cnt; ++i) {
            if (msg->fields[i].number == fnum) { f = &msg->fields[i]; break; }
        }
        if (!f) { fl_pb_skip_value(s, buf, len, &pos, wtype); continue; }
        if (f->is_map) {
            if (wtype != 2) { fl_pb_skip_value(s, buf, len, &pos, wtype); continue; }
            uint64_t blen = fl_ser_read_varint(s, buf, len, &pos);
            if (blen > (uint64_t) (len - pos)) FakeluaThrowError((State *) s, "protobuf.decode: truncated length-delimited");
            const uint8_t *eb = buf + pos;
            int elen = (int) blen;
            pos += elen;
            CVar map_tbl = fl_table_get_cstr(s, tbl, f->name);
            if (map_tbl.type_ != VAR_TABLE) {
                map_tbl = fl_table_new(s);
                fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, f->name), map_tbl);
            }
            int epos = 0;
            CVar key = flcc_nil();
            CVar mv = flcc_nil();
            bool has_key = false, has_val = false;
            while (epos < elen) {
                uint64_t etag = fl_ser_read_varint(s, eb, elen, &epos);
                int ef = (int) (etag >> 3);
                int ew = (int) (etag & 7);
                if (ef == 1) {
                    if (ew != fl_pb_wire_of(f->map_key_kind)) { fl_pb_skip_value(s, eb, elen, &epos, ew); continue; }
                    key = fl_pb_decode_scalar_at(s, f->map_key_kind, eb, elen, &epos, ew);
                    has_key = true;
                } else if (ef == 2) {
                    int expected = f->map_value_kind == FL_PB_MESSAGE ? 2 : fl_pb_wire_of(f->map_value_kind);
                    if (ew != expected) { fl_pb_skip_value(s, eb, elen, &epos, ew); continue; }
                    if (f->map_value_kind == FL_PB_MESSAGE) {
                        uint64_t sl = fl_ser_read_varint(s, eb, elen, &epos);
                        FlPbMessage *sub = fl_pb_find_msg(s, f->map_value_type);
                        if (sub) mv = fl_pb_decode_msg_buf(s, sub, eb + epos, (int) sl, depth + 1);
                        else mv = flcc_string(s, (const char *) (eb + epos), (int) sl);
                        epos += (int) sl;
                    } else {
                        mv = fl_pb_decode_scalar_at(s, f->map_value_kind, eb, elen, &epos, ew);
                    }
                    has_val = true;
                } else {
                    fl_pb_skip_value(s, eb, elen, &epos, ew);
                }
            }
            if (has_key && has_val) fl_table_rawset(s, cvar_t(map_tbl), key, mv);
            continue;
        }
        CVar val = flcc_nil();
        if (wtype == 2 && f->kind == FL_PB_MESSAGE) {
            uint64_t blen = fl_ser_read_varint(s, buf, len, &pos);
            if (blen > (uint64_t) (len - pos)) FakeluaThrowError((State *) s, "protobuf.decode: truncated length-delimited");
            FlPbMessage *sub = fl_pb_find_msg(s, f->type_name);
            if (sub) val = fl_pb_decode_msg_buf(s, sub, buf + pos, (int) blen, depth + 1);
            else val = flcc_string(s, (const char *) (buf + pos), (int) blen);
            pos += (int) blen;
        } else if (wtype == 2 && f->repeated && f->kind != FL_PB_STRING && f->kind != FL_PB_BYTES && f->kind != FL_PB_MESSAGE) {
            uint64_t blen = fl_ser_read_varint(s, buf, len, &pos);
            if (blen > (uint64_t) (len - pos)) FakeluaThrowError((State *) s, "protobuf.decode: truncated length-delimited");
            int pend = pos + (int) blen;
            CVar arr = fl_table_get_cstr(s, tbl, f->name);
            if (arr.type_ != VAR_TABLE) {
                arr = fl_table_new(s);
                fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, f->name), arr);
            }
            while (pos < pend) {
                int pw = fl_pb_wire_of(f->kind);
                CVar elem = fl_pb_decode_scalar_at(s, f->kind, buf, pend, &pos, pw);
                int64_t alen = fl_table_rawlen(cvar_t(arr));
                fl_table_rawset(s, cvar_t(arr), flcc_int(alen + 1), elem);
            }
            continue;
        } else {
            val = fl_pb_decode_scalar_at(s, f->kind, buf, len, &pos, wtype);
        }
        if (f->repeated) {
            CVar arr = fl_table_get_cstr(s, tbl, f->name);
            if (arr.type_ != VAR_TABLE) {
                arr = fl_table_new(s);
                fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, f->name), arr);
            }
            int64_t alen = fl_table_rawlen(cvar_t(arr));
            fl_table_rawset(s, cvar_t(arr), flcc_int(alen + 1), val);
        } else {
            fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, f->name), val);
        }
    }
    return tbl;
}

static CVar fl_pb_encode(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int ml = 0; const char *mname = fl_check_str_arg(s, args, 0, "protobuf.encode", &ml);
    FlPbMessage *msg = fl_pb_find_msg(s, mname);
    if (!msg) FakeluaThrowError((State *) s, "protobuf.encode: unknown message type");
    StrBuf sb;
    sb.init();
    fl_pb_encode_msg_buf(s, msg, flcc_arg(args, 1), &sb, 0);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_pb_decode(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int ml = 0; const char *mname = fl_check_str_arg(s, args, 0, "protobuf.decode", &ml);
    int bl = 0; const char *bin = fl_check_str_arg(s, args, 1, "protobuf.decode", &bl);
    FlPbMessage *msg = fl_pb_find_msg(s, mname);
    if (!msg) FakeluaThrowError((State *) s, "protobuf.decode: unknown message type");
    return fl_pb_decode_msg_buf(s, msg, (const uint8_t *) bin, bl, 0);
}

static CVar fl_pb_types(VarClosure *cl, CVar args) {
    (void) cl; (void) args;
    FakeluaState *s = g_active_state;
    CVar tbl = fl_table_new(s);
    int64_t idx = 1;
    for (int i = 0; i < g_fl_pb_msg_cnt; ++i) {
        if (g_fl_pb_msgs[i].owner == s) {
            fl_table_rawset(s, cvar_t(tbl), flcc_int(idx++), fl_make_cstr(s, g_fl_pb_msgs[i].name));
        }
    }
    return tbl;
}

static CVar fl_pb_fields(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int ml = 0; const char *mname = fl_check_str_arg(s, args, 0, "protobuf.fields", &ml);
    FlPbMessage *msg = fl_pb_find_msg(s, mname);
    if (!msg) FakeluaThrowError((State *) s, "protobuf.fields: unknown message type");
    CVar tbl = fl_table_new(s);
    for (int i = 0; i < msg->field_cnt; ++i) {
        CVar ft = fl_table_new(s);
        fl_table_set_cstr(s, ft, "name", msg->fields[i].name);
        if (msg->fields[i].is_map) {
            fl_table_set_cstr(s, ft, "type", "map");
        } else if (msg->fields[i].kind == FL_PB_ENUM) {
            fl_table_set_cstr(s, ft, "type", "enum");
            fl_table_set_cstr(s, ft, "type_name", msg->fields[i].type_name);
        } else if (msg->fields[i].kind == FL_PB_MESSAGE) {
            fl_table_set_cstr(s, ft, "type", "message");
            fl_table_set_cstr(s, ft, "type_name", msg->fields[i].type_name);
        } else {
            fl_table_set_cstr(s, ft, "type", msg->fields[i].type_name);
        }
        fl_table_set_int(s, ft, "number", msg->fields[i].number);
        fl_table_rawset(s, cvar_t(ft), fl_make_cstr(s, "repeated"), flcc_bool(msg->fields[i].repeated));
        fl_table_rawset(s, cvar_t(tbl), flcc_int(i + 1), ft);
    }
    return tbl;
}

void fl_register_lib_protobuf(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "load", fl_pb_load);
    fl_table_set_fn(s, t, "encode", fl_pb_encode);
    fl_table_set_fn(s, t, "decode", fl_pb_decode);
    fl_table_set_fn(s, t, "types", fl_pb_types);
    fl_table_set_fn(s, t, "fields", fl_pb_fields);
    flcc_set_global(s, "protobuf", t);
}
