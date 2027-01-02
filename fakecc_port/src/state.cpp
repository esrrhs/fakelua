// FakeluaState, arena allocator, table/metatable host ops, error stack,
// runtime_abi extern callbacks, and Phase 1 Lua 5.4 builtins.
package main;

typedef CVar (*FakeluaCFunc)(VarClosure *cl, CVar args_multi);

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t size;
    size_t used;
    char data[0];
} ArenaBlock;

typedef struct ErrorFrame {
    fl_jmp_buf jb;
    int saved_lua_depth;
    FlLuaLoc saved_loc;
} ErrorFrame;

enum {
    FL_ERR_STACK_MAX = 64,
    FL_META_ADD = 1,
    FL_META_SUB = 2,
    FL_META_MUL = 3,
    FL_META_DIV = 4,
    FL_META_IDIV = 5,
    FL_META_MOD = 6,
    FL_META_POW = 7,
    FL_META_BAND = 8,
    FL_META_BOR = 9,
    FL_META_BXOR = 10,
    FL_META_SHL = 11,
    FL_META_SHR = 12,
};

typedef struct FakeluaState {
    ArenaBlock *arena_head;
    FlHeapSlot temp_heap;
    FlHeapSlot const_heap;
    bool const_alloc;
    uint64_t vm_version;

    CVar globals; // _G table

    // Metatable registry: open-addressed VarTable* -> VarTable*
    VarTable **mt_keys;
    VarTable **mt_vals;
    int mt_cap;
    int mt_count;

    // Frame / location tracking
    FlLuaLoc active_loc;
    FlLuaFrame lua_frames[257];
    int lua_depth;
    int log_level;
    int jit_ctx;

    // _setjmp / longjmp error stack
    ErrorFrame err_stack[FL_ERR_STACK_MAX];
    int err_depth;
    char last_error[1024];
    CVar last_error_val;
    bool has_error_val;

    // Loaded JIT shared libraries
    void **so_handles;
    char **so_paths;
    int so_count;
    int so_cap;

    // Last compiled chunk entry points
    void *entry_fn;
    void *init_fn;
    void *update_fn;
    void *fini_fn;
    char current_package[128];
    int eval_load_counter;

    // Interpreter backend (JIT_INTERP = 2) state
    void **interp_protos;
    int interp_proto_count;
    int interp_proto_cap;
    CVar entry_interp_cl;
    void *tbc_head;
} FakeluaState;

// Forward declarations for interpreter backend (defined in src/interpreter.cpp)
int fl_interp_compile_string(FakeluaState *s, const char *code, const char *chunk_name);
CVar fl_interp_call_closure(FakeluaState *s, VarClosure *cl, int argc, const CVar *argv);
void fl_interp_unwind_tbc(FakeluaState *s, int target_err_depth);
void fl_interp_free_all(FakeluaState *s);

// Active state pointer for native callbacks (VarClosure doesn't carry State*)
FakeluaState *g_active_state = (FakeluaState *) 0;

void *FakeluaAlloc(State *s_raw, size_t size, bool is_const) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s) s = g_active_state;
    size_t aligned = (size + 15) & ~(size_t) 15;
    if (aligned < 16) aligned = 16;

    if (!s) {
        void *p = malloc(aligned);
        if (p) memset(p, 0, aligned);
        return p;
    }

    FlHeapSlot *slot = is_const ? &s->const_heap : &s->temp_heap;
    if (slot->curr && slot->end >= slot->curr && (size_t) (slot->end - slot->curr) >= aligned) {
        void *p = (void *) slot->curr;
        slot->curr += aligned;
        return p;
    }

    size_t blk_size = 1024 * 1024;
    if (aligned + 64 > blk_size) blk_size = aligned + 64;
    ArenaBlock *blk = (ArenaBlock *) malloc(sizeof(ArenaBlock) + blk_size);
    if (!blk) {
        fprintf(stderr, "fakelua_cc: out of memory\n");
        abort();
    }
    blk->next = s->arena_head;
    blk->size = blk_size;
    blk->used = aligned;
    s->arena_head = blk;

    slot->curr = blk->data + aligned;
    slot->end = blk->data + blk_size;
    return (void *) blk->data;
}

CVar flcc_string(FakeluaState *s, const char *str, int len) {
    if (!str) {
        str = "";
        len = 0;
    }
    if (len < 0) len = (int) strlen(str);
    VarString *vs = (VarString *) FakeluaAlloc((State *) s, sizeof(VarString) + (size_t) len + 1, false);
    vs->size_ = len;
    vs->hash_ = fl_hash_bytes(str, len);
    if (len > 0) memcpy(vs->data_, str, (size_t) len);
    vs->data_[len] = 0;
    return cvar_from_s(vs);
}

CVar fl_make_cstr(FakeluaState *s, const char *str) {
    return flcc_string(s, str, (int) strlen(str));
}

const char *fl_arena_cstr(FakeluaState *s, const char *p, int len) {
    if (!p || len <= 0) return "";
    char *buf = (char *) FakeluaAlloc((State *) s, (size_t) len + 1, false);
    memcpy(buf, p, (size_t) len);
    buf[len] = 0;
    return buf;
}

const char *fl_cvar_cstr(FakeluaState *s, CVar v, int *out_len) {
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        VarString *vs = cvar_s(v);
        if (out_len) *out_len = (int) vs->size_;
        return fl_arena_cstr(s, vs->data_, (int) vs->size_);
    }
    CVar sv = fl_value_to_string(s, v);
    if (sv.type_ == VAR_STRING && cvar_s(sv)) {
        VarString *vs = cvar_s(sv);
        if (out_len) *out_len = (int) vs->size_;
        return fl_arena_cstr(s, vs->data_, (int) vs->size_);
    }
    if (out_len) *out_len = 0;
    return "";
}

CVar fl_table_new(FakeluaState *s) {
    VarTable *t = (VarTable *) FakeluaAlloc((State *) s, sizeof(VarTable), false);
    memset(t, 0, sizeof(VarTable));
    return cvar_from_t(t);
}

static bool fl_double_fits_int64(double d, int64_t *out) {
    if (d != d) return false; // NaN
    double ip = 0.0;
    if (modf(d, &ip) != 0.0) return false;
    if (ip < -9223372036854775808.0 || ip >= 9223372036854775808.0) return false;
    *out = (int64_t) ip;
    return true;
}

static CVar fl_norm_key(CVar k) {
    if (k.type_ == VAR_FLOAT) {
        int64_t iv = 0;
        if (fl_double_fits_int64(cvar_f(k), &iv)) {
            k = flcc_int(iv);
        }
    }
    return k;
}

bool fl_cvar_equal(CVar a, CVar b) {
    if (a.type_ == b.type_) {
        if (a.type_ == VAR_NIL) return true;
        if (a.type_ == VAR_BOOL) return cvar_b(a) == cvar_b(b);
        if (a.type_ == VAR_INT) return cvar_i(a) == cvar_i(b);
        if (a.type_ == VAR_FLOAT) return cvar_f(a) == cvar_f(b);
        if (a.type_ == VAR_STRING) {
            VarString *sa = cvar_s(a);
            VarString *sb = cvar_s(b);
            if (sa == sb) return true;
            if (!sa || !sb) return false;
            if (sa->size_ != sb->size_) return false;
            if (sa->hash_ != 0 && sb->hash_ != 0 && sa->hash_ != sb->hash_) return false;
            return memcmp(sa->data_, sb->data_, (size_t) sa->size_) == 0;
        }
        if (a.type_ == VAR_TABLE) return cvar_t(a) == cvar_t(b);
        if (a.type_ == VAR_CLOSURE) return cvar_cl(a) == cvar_cl(b);
        return cvar_i(a) == cvar_i(b);
    }
    if (a.type_ == VAR_INT && b.type_ == VAR_FLOAT) {
        return (double) cvar_i(a) == cvar_f(b);
    }
    if (a.type_ == VAR_FLOAT && b.type_ == VAR_INT) {
        return cvar_f(a) == (double) cvar_i(b);
    }
    return false;
}

static uint32_t fl_hash_cvar(CVar k) {
    if (k.type_ == VAR_INT) {
        uint64_t x = (uint64_t) cvar_i(k);
        return (uint32_t) (x ^ (x >> 32));
    }
    if (k.type_ == VAR_STRING && cvar_s(k)) {
        VarString *vs = cvar_s(k);
        if (vs->hash_ == 0) vs->hash_ = fl_hash_bytes(vs->data_, vs->size_);
        return vs->hash_;
    }
    if (k.type_ == VAR_BOOL) {
        return cvar_b(k) ? 1u : 0u;
    }
    uint64_t x = (uint64_t) cvar_i(k);
    return (uint32_t) (x ^ (x >> 32)) ^ (uint32_t) (k.type_ * 2654435761u);
}

CVar fl_table_rawget(VarTable *t, CVar k) {
    if (!t || k.type_ == VAR_NIL) return flcc_nil();
    k = fl_norm_key(k);
    if (k.type_ == VAR_INT && (uint64_t) (cvar_i(k) - 1) < (uint64_t) t->arr_size_) {
        return t->arr_[cvar_i(k) - 1];
    }
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            if (fl_cvar_equal(((VarEntry *)&t->quick_data_[i])->key, k)) {
                return ((VarEntry *)&t->quick_data_[i])->val;
            }
        }
        return flcc_nil();
    }
    uint32_t h = fl_hash_cvar(k);
    uint32_t mask = t->bucket_count_ - 1;
    TableNode *curr = &t->nodes_[h & mask];
    while (1) {
        if (curr->entry.key.type_ != VAR_NIL && fl_cvar_equal(curr->entry.key, k)) {
            return curr->entry.val;
        }
        if (curr->next == 0xFFFFFFFFu) return flcc_nil();
        curr = &t->nodes_[curr->next];
    }
}

static bool fl_table_insert_raw(VarTable *tbl, CVar key, CVar val, uint32_t hash) {
    uint32_t mask = tbl->bucket_count_ - 1;
    uint32_t main_idx = hash & mask;
    TableNode *mp = &tbl->nodes_[main_idx];
    if (mp->entry.key.type_ == VAR_NIL) {
        mp->entry.key = key;
        mp->entry.val = val;
        mp->entry.hash = hash;
        mp->next = 0xFFFFFFFFu;
        mp->active_pos = tbl->count_;
        tbl->active_list_[tbl->count_++] = main_idx;
        return true;
    }
    uint32_t f_idx = tbl->free_list_idx_;
    while (f_idx > 0) {
        f_idx--;
        if (tbl->nodes_[f_idx].entry.key.type_ == VAR_NIL) {
            tbl->free_list_idx_ = f_idx;
            uint32_t mp_main = mp->entry.hash & mask;
            if (mp_main != main_idx) {
                TableNode *prev = &tbl->nodes_[mp_main];
                while (prev->next != main_idx) {
                    prev = &tbl->nodes_[prev->next];
                }
                prev->next = f_idx;
                tbl->nodes_[f_idx] = *mp;
                tbl->active_list_[mp->active_pos] = f_idx;
                mp->entry.key = key;
                mp->entry.val = val;
                mp->entry.hash = hash;
                mp->next = 0xFFFFFFFFu;
                mp->active_pos = tbl->count_;
                tbl->active_list_[tbl->count_++] = main_idx;
            } else {
                tbl->nodes_[f_idx].entry.key = key;
                tbl->nodes_[f_idx].entry.val = val;
                tbl->nodes_[f_idx].entry.hash = hash;
                tbl->nodes_[f_idx].next = mp->next;
                tbl->nodes_[f_idx].active_pos = tbl->count_;
                mp->next = f_idx;
                tbl->active_list_[tbl->count_++] = f_idx;
            }
            return true;
        }
    }
    return false;
}

static void fl_table_rehash(FakeluaState *s, VarTable *tbl) {
    uint32_t old_bc = tbl->bucket_count_;
    uint32_t new_bc = old_bc == 0 ? 16u : (old_bc * 2u);
    TableNode *new_nodes = (TableNode *) FakeluaAlloc((State *) s, sizeof(TableNode) * new_bc, false);
    memset(new_nodes, 0, sizeof(TableNode) * new_bc);
    for (uint32_t i = 0; i < new_bc; ++i) new_nodes[i].next = 0xFFFFFFFFu;
    uint32_t *new_active = (uint32_t *) FakeluaAlloc((State *) s, sizeof(uint32_t) * new_bc, false);

    TableNode *old_nodes = tbl->nodes_;
    uint32_t *old_active = tbl->active_list_;
    uint32_t old_count = tbl->count_;

    tbl->nodes_ = new_nodes;
    tbl->active_list_ = new_active;
    tbl->bucket_count_ = new_bc;
    tbl->free_list_idx_ = new_bc;
    tbl->count_ = 0;

    if (old_bc == 0) {
        for (uint32_t i = 0; i < old_count; ++i) {
            if (((VarEntry *)&tbl->quick_data_[i])->val.type_ != VAR_NIL) {
                fl_table_insert_raw(tbl, ((VarEntry *)&tbl->quick_data_[i])->key, ((VarEntry *)&tbl->quick_data_[i])->val, ((VarEntry *)&tbl->quick_data_[i])->hash);
            }
        }
    } else {
        for (uint32_t i = 0; i < old_count; ++i) {
            TableNode *n = &old_nodes[old_active[i]];
            if (n->entry.key.type_ != VAR_NIL && n->entry.val.type_ != VAR_NIL) {
                fl_table_insert_raw(tbl, n->entry.key, n->entry.val, n->entry.hash);
            }
        }
    }
}

void fl_table_rawset(FakeluaState *s, VarTable *t, CVar k, CVar v) {
    if (!t || k.type_ == VAR_NIL) return;
    if (k.type_ == VAR_FLOAT && cvar_f(k) != cvar_f(k)) FakeluaThrowError((State *) s, "table index is NaN");
    k = fl_norm_key(k);
    t->seq_len_valid_ = 0;

    if (k.type_ == VAR_INT && (uint64_t) (cvar_i(k) - 1) < (uint64_t) t->arr_size_) {
        t->arr_[cvar_i(k) - 1] = v;
        return;
    }

    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            if (fl_cvar_equal(((VarEntry *)&t->quick_data_[i])->key, k)) {
                ((VarEntry *)&t->quick_data_[i])->val = v;
                return;
            }
        }
        if (v.type_ == VAR_NIL) return;
        if (t->count_ < 8) {
            ((VarEntry *)&t->quick_data_[t->count_])->key = k;
            ((VarEntry *)&t->quick_data_[t->count_])->val = v;
            ((VarEntry *)&t->quick_data_[t->count_])->hash = fl_hash_cvar(k);
            t->count_++;
            return;
        }
        fl_table_rehash(s, t);
    }

    uint32_t h = fl_hash_cvar(k);
    uint32_t mask = t->bucket_count_ - 1;
    TableNode *curr = &t->nodes_[h & mask];
    while (1) {
        if (curr->entry.key.type_ != VAR_NIL && fl_cvar_equal(curr->entry.key, k)) {
            curr->entry.val = v;
            return;
        }
        if (curr->next == 0xFFFFFFFFu) break;
        curr = &t->nodes_[curr->next];
    }
    if (v.type_ == VAR_NIL) return;
    while (!fl_table_insert_raw(t, k, v, h)) {
        fl_table_rehash(s, t);
    }
}

int64_t fl_table_rawlen(VarTable *t) {
    if (!t) return 0;
    int64_t n = 0;
    while (1) {
        CVar v = fl_table_rawget(t, flcc_int(n + 1));
        if (v.type_ == VAR_NIL) break;
        n++;
    }
    return n;
}

// Metatable registry helpers
VarTable *fl_get_metatable(FakeluaState *s, VarTable *t) {
    if (!s || !t || s->mt_count == 0 || s->mt_cap == 0) return (VarTable *) 0;
    uint32_t mask = (uint32_t) (s->mt_cap - 1);
    uint32_t idx = (uint32_t) (((uintptr_t) t >> 4) ^ ((uintptr_t) t >> 16)) & mask;
    for (int probe = 0; probe < s->mt_cap; ++probe) {
        VarTable *k = s->mt_keys[idx];
        if (!k) return (VarTable *) 0;
        if (k == t) return s->mt_vals[idx];
        idx = (idx + 1) & mask;
    }
    return (VarTable *) 0;
}

void fl_set_metatable(FakeluaState *s, VarTable *t, VarTable *mt) {
    if (!s || !t) return;
    if (s->mt_cap == 0 || (s->mt_count + 1) * 2 >= s->mt_cap) {
        int new_cap = s->mt_cap == 0 ? 32 : s->mt_cap * 2;
        VarTable **nk = (VarTable **) calloc((size_t) new_cap, sizeof(VarTable *));
        VarTable **nv = (VarTable **) calloc((size_t) new_cap, sizeof(VarTable *));
        uint32_t nmask = (uint32_t) (new_cap - 1);
        for (int i = 0; i < s->mt_cap; ++i) {
            if (s->mt_keys[i] && s->mt_vals[i]) {
                uint32_t idx = (uint32_t) (((uintptr_t) s->mt_keys[i] >> 4) ^ ((uintptr_t) s->mt_keys[i] >> 16)) & nmask;
                while (nk[idx]) idx = (idx + 1) & nmask;
                nk[idx] = s->mt_keys[i];
                nv[idx] = s->mt_vals[i];
            }
        }
        if (s->mt_keys) free(s->mt_keys);
        if (s->mt_vals) free(s->mt_vals);
        s->mt_keys = nk;
        s->mt_vals = nv;
        s->mt_cap = new_cap;
    }
    uint32_t mask = (uint32_t) (s->mt_cap - 1);
    uint32_t idx = (uint32_t) (((uintptr_t) t >> 4) ^ ((uintptr_t) t >> 16)) & mask;
    while (s->mt_keys[idx]) {
        if (s->mt_keys[idx] == t) {
            if (s->mt_vals[idx] && !mt) s->mt_count--;
            else if (!s->mt_vals[idx] && mt) s->mt_count++;
            s->mt_vals[idx] = mt;
            return;
        }
        idx = (idx + 1) & mask;
    }
    if (!mt) return;
    s->mt_keys[idx] = t;
    s->mt_vals[idx] = mt;
    s->mt_count++;
}

// Error handling via _setjmp / longjmp
void fl_throw_val(FakeluaState *s, CVar val, const char *fallback_msg) {
    if (!s) s = g_active_state;
    if (!s) {
        fprintf(stderr, "fakelua_cc fatal error: %s\n", fallback_msg ? fallback_msg : "error");
        exit(1);
    }
    s->last_error_val = val;
    s->has_error_val = true;
    if (val.type_ == VAR_STRING && cvar_s(val)) {
        int n = cvar_s(val)->size_;
        if (n >= (int) sizeof(s->last_error)) n = (int) sizeof(s->last_error) - 1;
        memcpy(s->last_error, cvar_s(val)->data_, (size_t) n);
        s->last_error[n] = 0;
    } else if (fallback_msg) {
        snprintf(s->last_error, sizeof(s->last_error), "%s", fallback_msg);
    } else {
        snprintf(s->last_error, sizeof(s->last_error), "(error object)");
    }
    if (s->err_depth > 0) {
        if (s->tbc_head) {
            fl_interp_unwind_tbc(s, s->err_depth);
        }
        ErrorFrame *ef = &s->err_stack[s->err_depth - 1];
        s->lua_depth = ef->saved_lua_depth;
        s->active_loc = ef->saved_loc;
        longjmp(ef->jb, 1);
    }
    fprintf(stderr, "fakelua_cc error: %s\n", s->last_error);
    exit(1);
}

void FakeluaThrowError(State *s_raw, const char *msg) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s) s = g_active_state;
    CVar v = fl_make_cstr(s, msg ? msg : "runtime error");
    fl_throw_val(s, v, msg ? msg : "runtime error");
}

void FakeluaThrowSpec(State *s_raw, const char *msg, const char *spec_name, const char *spec_file, int spec_line) {
    (void) spec_name;
    (void) spec_file;
    (void) spec_line;
    FakeluaThrowError(s_raw, msg);
}

void FakeluaRegisterFnMap(State *s, const void *owner, const FlLuaFnMap *map, int count, const char *file) {
    (void) s; (void) owner; (void) map; (void) count; (void) file;
}

void FlEnsureNativeSpecSnapshot(VarTable *t) { (void) t; }

CVar FakeluaAllocMultiCVar(State *s, int count) {
    if (count < 0) count = 0;
    VarMulti *m = (VarMulti *) FakeluaAlloc(s, sizeof(VarMulti) + (size_t) count * sizeof(CVar), false);
    m->count = (uint32_t) count;
    for (int i = 0; i < count; ++i) m->vars[i] = flcc_nil();
    return cvar_from_m(m);
}

void FakeluaSetMultiCVarElement(CVar *multi, int idx, CVar val) {
    if (!multi || multi->type_ != VAR_MULTI || !cvar_m(*multi)) return;
    if (idx >= 0 && idx < (int) cvar_m(*multi)->count) {
        cvar_m(*multi)->vars[idx] = val;
    }
}

static bool fl_is_native_iter_closure(const VarClosure *cl) {
    return cl != (const VarClosure *) 0 && cl->func_ptr != (void *) 0 && cl->code_str == (const char *) 0 &&
           cl->upvalue_count >= 2 && cl->upvalues[1] != (CVar *) 0 && (cl->upvalues[1]->flag_ & 0x4) != 0;
}

static void fl_append_lua_escaped_str(StrBuf *sb, const char *data, int len) {
    sb->push_char('"');
    for (int i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char) data[i];
        if (ch == '\\') sb->append("\\\\");
        else if (ch == '"') sb->append("\\\"");
        else if (ch == '\n') sb->append("\\n");
        else if (ch == '\r') sb->append("\\r");
        else if (ch == '\0') sb->append("\\000");
        else if (ch < 32 || ch >= 127) {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\%03u", (unsigned int) ch);
            sb->append(esc);
        } else {
            sb->push_char((char) ch);
        }
    }
    sb->push_char('"');
}

CVar FlEvalLoadClosure(State *s_raw, VarClosure *cl, int arg_num, const CVar *args) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s) s = g_active_state;
    if (!s || !cl || cl->func_ptr != (void *) 0 || (uintptr_t) cl->code_str <= 5) {
        return flcc_nil();
    }
    const char *code = cl->code_str;
    if (strncmp(code, "\x1bLua", 4) == 0) {
        code = code[4] ? (code + 5) : (code + 4);
    }

    char eval_fn_name[64];
    snprintf(eval_fn_name, sizeof(eval_fn_name), "__flua_eval_ld_%d", ++s->eval_load_counter);

    StrBuf full_code;
    full_code.init_cap(512);
    for (int i = 0; i < cl->upvalue_count; ++i) {
        if (!cl->upvalues[i]) continue;
        char uv_name[32];
        if (i == 0) strcpy(uv_name, "x");
        else snprintf(uv_name, sizeof(uv_name), "__fl_uv_%d", i);
        CVar uv = *cl->upvalues[i];
        if (uv.type_ == VAR_INT) {
            char line[96];
            snprintf(line, sizeof(line), "local %s = %lld\n", uv_name, (long long) cvar_i(uv));
            full_code.append(line);
        } else if (uv.type_ == VAR_FLOAT) {
            double dv = cvar_f(uv);
            full_code.append("local "); full_code.append(uv_name); full_code.append(" = ");
            if (dv != dv) full_code.append("(0/0)\n");
            else if ((dv - dv) != 0.0) full_code.append(dv < 0 ? "(-1/0)\n" : "(1/0)\n");
            else {
                char num[64];
                snprintf(num, sizeof(num), "%.17g", dv);
                full_code.append(num);
                if (!strchr(num, '.') && !strchr(num, 'e') && !strchr(num, 'E')) full_code.append(".0");
                full_code.append("\n");
            }
        } else if (uv.type_ == VAR_BOOL) {
            full_code.append("local "); full_code.append(uv_name);
            full_code.append(cvar_b(uv) ? " = true\n" : " = false\n");
        } else if (uv.type_ == VAR_STRING && cvar_s(uv)) {
            full_code.append("local "); full_code.append(uv_name); full_code.append(" = ");
            fl_append_lua_escaped_str(&full_code, cvar_s(uv)->data_, cvar_s(uv)->size_);
            full_code.append("\n");
        }
    }

    full_code.append("function "); full_code.append(eval_fn_name); full_code.append("(...)\n");
    if (code[0] != 0 && !strstr(code, "function") && !strstr(code, "return")) {
        full_code.append("return ");
    }
    full_code.append(code);
    full_code.append("\nend\n");

    void *saved_entry = s->entry_fn;
    CVar saved_interp_cl = s->entry_interp_cl;
    int rc = flcc_compile_string(s, full_code.data, "=(load)", false);
    full_code.destroy();
    if (rc != 0 || (s->jit_ctx == 2 ? (s->entry_interp_cl.type_ != VAR_CLOSURE) : !s->entry_fn)) {
        s->entry_fn = saved_entry;
        s->entry_interp_cl = saved_interp_cl;
        return flcc_nil();
    }
    int rrc = flcc_run_chunk(s, (CVar *) 0);
    s->entry_fn = saved_entry;
    s->entry_interp_cl = saved_interp_cl;
    if (rrc != 0) {
        return flcc_nil();
    }

    CVar fn = FakeluaGetGlobal((State *) s, eval_fn_name);
    FakeluaSetGlobal((State *) s, eval_fn_name, flcc_nil());
    if (fn.type_ != VAR_CLOSURE || !cvar_cl(fn)) {
        return flcc_nil();
    }
    if (s->err_depth >= FL_ERR_STACK_MAX) {
        return flcc_nil();
    }

    ErrorFrame *ef = &s->err_stack[s->err_depth++];
    ef->saved_lua_depth = s->lua_depth;
    ef->saved_loc = s->active_loc;

    if (_setjmp(ef->jb) == 0) {
        CVar ret = FakeluaCallClosureHost((State *) s, fn, arg_num > 0 && args ? arg_num : 0, arg_num > 0 && args ? args : (const CVar *) 0);
        s->err_depth--;
        return ret;
    } else {
        s->err_depth--;
        return flcc_nil();
    }
}

CVar FakeluaInterpCall(State *s_raw, VarClosure *cl, int arg_num, const CVar *args) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s) s = g_active_state;
    if (!s || s->jit_ctx != 2 || !cl || cl->code_str != (const char *) (uintptr_t) 1) {
        FakeluaThrowError(s_raw, "cross-backend closure call is not allowed");
    }
    return fl_interp_call_closure(s, cl, arg_num, args);
}

static void fl_check_persist_val(FakeluaState *s, CVar val, void **visited, int *vcount, int vmax) {
    if (val.type_ == VAR_CLOSURE && cvar_cl(val)) {
        VarClosure *cl = cvar_cl(val);
        if (fl_is_native_iter_closure(cl)) {
            FakeluaThrowError((State *) s, "cannot persist native iterator closure across calls");
        }
        for (int i = 0; i < *vcount; ++i) {
            if (visited[i] == (void *) cl) return;
        }
        if (*vcount < vmax) visited[(*vcount)++] = (void *) cl;
        for (int i = 0; i < cl->upvalue_count; ++i) {
            if (cl->upvalues[i]) {
                fl_check_persist_val(s, *cl->upvalues[i], visited, vcount, vmax);
            }
        }
        return;
    }
    if (val.type_ == VAR_TABLE && cvar_t(val)) {
        VarTable *t = cvar_t(val);
        for (int i = 0; i < *vcount; ++i) {
            if (visited[i] == (void *) t) return;
        }
        if (*vcount < vmax) visited[(*vcount)++] = (void *) t;
        if (t->arr_ && t->arr_size_ > 0) {
            for (uint32_t i = 0; i < t->arr_size_; ++i) {
                if (t->arr_[i].type_ != VAR_NIL) {
                    fl_check_persist_val(s, t->arr_[i], visited, vcount, vmax);
                }
            }
        }
        if (t->bucket_count_ == 0) {
            uint32_t lim = t->count_ < 8 ? t->count_ : 8;
            for (uint32_t i = 0; i < lim; ++i) {
                if (t->quick_data_[i].val.type_ != VAR_NIL) {
                    fl_check_persist_val(s, t->quick_data_[i].key, visited, vcount, vmax);
                    fl_check_persist_val(s, t->quick_data_[i].val, visited, vcount, vmax);
                }
            }
        } else if (t->nodes_ && t->active_list_) {
            for (uint32_t i = 0; i < t->count_; ++i) {
                uint32_t idx = t->active_list_[i];
                if (t->nodes_[idx].entry.val.type_ != VAR_NIL) {
                    fl_check_persist_val(s, t->nodes_[idx].entry.key, visited, vcount, vmax);
                    fl_check_persist_val(s, t->nodes_[idx].entry.val, visited, vcount, vmax);
                }
            }
        }
        if (t->spec_count > 0 && t->spec_vals) {
            for (uint32_t i = 0; i < t->spec_count; ++i) {
                if (t->spec_vals[i].type_ != VAR_NIL) {
                    fl_check_persist_val(s, t->spec_vals[i], visited, vcount, vmax);
                }
            }
        }
    }
}

CVar FakeluaPromoteConstBoxValue(State *s_raw, CVar val) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s) s = g_active_state;
    void *visited[256];
    int vcount = 0;
    fl_check_persist_val(s, val, visited, &vcount, 256);
    val.flag_ &= ~0x2;
    return val;
}

int FakeluaJitContextPush(State *s_raw, int jit) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s) return 1;
    int prev = s->jit_ctx;
    s->jit_ctx = jit;
    return prev;
}

void FakeluaJitContextPop(State *s_raw, int prev) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (s) s->jit_ctx = prev;
}

void FakeluaRegisterLuaLoc(State *s_raw, int jit_type, FlLuaLoc *loc) {
    (void) s_raw; (void) jit_type; (void) loc;
}

int GetLogLevel(State *s_raw) {
    FakeluaState *s = (FakeluaState *) s_raw;
    return s ? s->log_level : 3;
}

void FakeluaLogLua(State *s, int level, CVar msg, const char *file, int line, const char *func) {
    (void) s; (void) level; (void) msg; (void) file; (void) line; (void) func;
}

// Forward declaration for calling closures from host
CVar FakeluaCallClosureHost(State *s_raw, CVar cl_var, int argc, const CVar *argv);

CVar FakeluaCallByName(State *s_raw, int jit_type, const char *name, int arg_num, ...) {
    (void) jit_type;
    (void) arg_num;
    FakeluaThrowError(s_raw, name ? name : "FakeluaCallByName varargs not used in fakecc_port");
    return flcc_nil();
}

CVar FakeluaCallByNameCached(State *s_raw, int jit_type, const char *name, FlCallCache *cache, int arg_num, ...) {
    (void) jit_type;
    (void) cache;
    (void) arg_num;
    FakeluaThrowError(s_raw, name ? name : "FakeluaCallByNameCached varargs not used in fakecc_port");
    return flcc_nil();
}

CVar FakeluaCallNativeCached(State *s_raw, const void *native_entry_ptr, int arg_num, CVar *args) {
    (void) s_raw; (void) native_entry_ptr; (void) arg_num; (void) args;
    return flcc_nil();
}

// Global variable access exported for GCC JIT .so
CVar FakeluaGetGlobal(State *s_raw, const char *name) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s || !name) return flcc_nil();
    CVar k = fl_make_cstr(s, name);
    return fl_table_rawget(cvar_t(s->globals), k);
}

void FakeluaSetGlobal(State *s_raw, const char *name, CVar val) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s || !name) return;
    CVar k = fl_make_cstr(s, name);
    fl_table_rawset(s, cvar_t(s->globals), k, fl_unwrap_single(val));
}



// Package tables live under a hidden key so that a user global with the same name as the
// package (e.g. a function named main in package "main") never collides with the package table.
static CVar fl_pkg_table_key(FakeluaState *s, const char *pkg) {
    char buf[160];
    buf[0] = '\x01';
    snprintf(buf + 1, sizeof(buf) - 1, "pkg:%s", pkg);
    return flcc_string(s, buf, (int) strlen(buf));
}

void FakeluaSetPkgFunc(State *s_raw, const char *pkg, const char *name, CVar val) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s || !name) return;
    val = fl_unwrap_single(val);
    if (!pkg || pkg[0] == 0) {
        FakeluaSetGlobal(s_raw, name, val);
        return;
    }
    CVar pk = fl_pkg_table_key(s, pkg);
    CVar ptbl = fl_table_rawget(cvar_t(s->globals), pk);
    if (ptbl.type_ != VAR_TABLE) {
        ptbl = fl_table_new(s);
        fl_table_rawset(s, cvar_t(s->globals), pk, ptbl);
    }
    fl_table_rawset(s, cvar_t(ptbl), fl_make_cstr(s, name), val);
    // Other packages are reached as the global named after the package (MyMath.add_off).
    // Publish the package table there unless a user global already occupies that name.
    if (strcmp(pkg, "main") != 0) {
        CVar vis = fl_table_rawget(cvar_t(s->globals), fl_make_cstr(s, pkg));
        if (vis.type_ == VAR_NIL || (vis.type_ == VAR_TABLE && cvar_t(vis) == cvar_t(ptbl))) {
            fl_table_rawset(s, cvar_t(s->globals), fl_make_cstr(s, pkg), ptbl);
        }
    }
    if (strcmp(pkg, "main") == 0) {
        fl_table_rawset(s, cvar_t(s->globals), fl_make_cstr(s, name), val);
    }
}

CVar FakeluaGetPkgOrGlobal(State *s_raw, const char *pkg, const char *name) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s || !name) return flcc_nil();
    if (pkg && pkg[0] != 0) {
        CVar ptbl = fl_table_rawget(cvar_t(s->globals), fl_pkg_table_key(s, pkg));
        if (ptbl.type_ == VAR_TABLE && cvar_t(ptbl)) {
            CVar v = fl_table_rawget(cvar_t(ptbl), fl_make_cstr(s, name));
            if (v.type_ != VAR_NIL) return v;
        }
    }
    return FakeluaGetGlobal(s_raw, name);
}

void FakeluaCallClose(State *s_raw, CVar v) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s || v.type_ == VAR_NIL || (v.type_ == VAR_BOOL && !cvar_b(v))) return;
    CVar mm = fl_get_mm(s, v, "__close");
    if (mm.type_ == VAR_NIL) {
        FakeluaThrowError(s_raw, "variable got a non-closable value");
    }
    CVar args[2];
    args[0] = v;
    args[1] = flcc_nil();
    FakeluaCallClosureHost(s_raw, mm, 2, args);
}

// Host closure invoker (handles both Lua GCC-compiled closures and native C closures, plus __call metamethod!)
CVar FakeluaCallClosureHost(State *s_raw, CVar cl_var, int argc, const CVar *argv) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (!s) s = g_active_state;
    FakeluaState *prev_state = g_active_state;
    g_active_state = s;

    if (cl_var.type_ == VAR_TABLE && cvar_t(cl_var)) {
        VarTable *mt = fl_get_metatable(s, cvar_t(cl_var));
        if (mt) {
            CVar mm = fl_table_rawget(mt, fl_make_cstr(s, "__call"));
            if (mm.type_ != VAR_NIL) {
                CVar nargv[32];
                int nargc = 0;
                nargv[nargc++] = cl_var;
                for (int i = 0; i < argc && nargc < kMaxFunctionInputParams; ++i) {
                    nargv[nargc++] = argv[i];
                }
                CVar r = FakeluaCallClosureHost((State *) s, mm, nargc, nargv);
                g_active_state = prev_state;
                return r;
            }
        }
    }

    if (cl_var.type_ == VAR_CLOSURE && cvar_cl(cl_var) && !cvar_cl(cl_var)->func_ptr && (uintptr_t) cvar_cl(cl_var)->code_str > 5) {
        CVar r = FlEvalLoadClosure((State *) s, cvar_cl(cl_var), argc, argv);
        g_active_state = prev_state;
        return r;
    }

    if (cl_var.type_ != VAR_CLOSURE || !cvar_cl(cl_var) || !cvar_cl(cl_var)->func_ptr) {
        g_active_state = prev_state;
        FakeluaThrowError((State *) s, cl_var.type_ == VAR_NIL ? "attempt to call a nil value (function not found)" : "attempt to call a non-function value");
    }
    if (!cvar_cl(cl_var)->is_vararg && argc > 32) {
        g_active_state = prev_state;
        FakeluaThrowError((State *) s, "too many arguments in function call");
    }

    VarClosure *cl = cvar_cl(cl_var);
    const char *tag = cl->code_str;
    bool is_native = (tag == (const char *) 0);
    bool is_interp = (tag == (const char *) (uintptr_t) 1);
    bool is_gcc = (tag == (const char *) (uintptr_t) 2);
    if (!is_native) {
        if (s->jit_ctx == 1 && !is_gcc) {
            g_active_state = prev_state;
            FakeluaThrowError((State *) s, "cross-backend closure call is not allowed");
        }
        if (s->jit_ctx == 2 && !is_interp) {
            g_active_state = prev_state;
            FakeluaThrowError((State *) s, "cross-backend closure call is not allowed");
        }
    }
    if (is_interp) {
        CVar r = fl_interp_call_closure(s, cl, argc, argv);
        g_active_state = prev_state;
        return r;
    }
    void *addr = cl->func_ptr;

    // Flatten VAR_MULTI in last arg
    CVar flat[32];
    int flat_n = 0;
    for (int i = 0; i < argc; ++i) {
        if (i == argc - 1 && argv[i].type_ == VAR_MULTI) {
            VarMulti *m = cvar_m(argv[i]);
            if (m) {
                for (uint32_t j = 0; j < m->count && flat_n < kMaxFunctionInputParams; ++j) {
                    flat[flat_n++] = m->vars[j];
                }
            }
        } else if (argv[i].type_ == VAR_MULTI) {
            if (flat_n < kMaxFunctionInputParams) flat[flat_n++] = fl_unwrap_single(argv[i]);
        } else {
            if (flat_n < kMaxFunctionInputParams) flat[flat_n++] = argv[i];
        }
    }

    CVar call_args[32];
    int expected = cl->expected_arg_count;
    if (cl->is_vararg) {
        int fixed = expected > 0 ? expected - 1 : 0;
        for (int i = 0; i < fixed; ++i) {
            call_args[i] = i < flat_n ? flat[i] : flcc_nil();
        }
        int vn = flat_n - fixed;
        if (vn < 0) vn = 0;
        CVar vm = FakeluaAllocMultiCVar((State *) s, vn);
        for (int i = 0; i < vn; ++i) cvar_m(vm)->vars[i] = flat[fixed + i];
        call_args[fixed] = vm;
    } else {
        for (int i = 0; i < expected; ++i) {
            call_args[i] = i < flat_n ? flat[i] : flcc_nil();
        }
    }

    CVar ret = flcc_nil();
    typedef CVar (*Fn0)(VarClosure *);
    typedef CVar (*Fn1)(VarClosure *, CVar);
    typedef CVar (*Fn2)(VarClosure *, CVar, CVar);
    typedef CVar (*Fn3)(VarClosure *, CVar, CVar, CVar);
    typedef CVar (*Fn4)(VarClosure *, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn5)(VarClosure *, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn6)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn7)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn8)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn9)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn10)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn11)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn12)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn13)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn14)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn15)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn16)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn17)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn18)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn19)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn20)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn21)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn22)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn23)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);
    typedef CVar (*Fn24)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar);

    if (expected == 0) ret = ((Fn0) addr)(cl);
    else if (expected == 1) ret = ((Fn1) addr)(cl, call_args[0]);
    else if (expected == 2) ret = ((Fn2) addr)(cl, call_args[0], call_args[1]);
    else if (expected == 3) ret = ((Fn3) addr)(cl, call_args[0], call_args[1], call_args[2]);
    else if (expected == 4) ret = ((Fn4) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3]);
    else if (expected == 5) ret = ((Fn5) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4]);
    else if (expected == 6) ret = ((Fn6) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5]);
    else if (expected == 7) ret = ((Fn7) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6]);
    else if (expected == 8) ret = ((Fn8) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7]);
    else if (expected == 9) ret = ((Fn9) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8]);
    else if (expected == 10) ret = ((Fn10) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9]);
    else if (expected == 11) ret = ((Fn11) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10]);
    else if (expected == 12) ret = ((Fn12) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11]);
    else if (expected == 13) ret = ((Fn13) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12]);
    else if (expected == 14) ret = ((Fn14) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13]);
    else if (expected == 15) ret = ((Fn15) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14]);
    else if (expected == 16) ret = ((Fn16) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15]);
    else if (expected == 17) ret = ((Fn17) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16]);
    else if (expected == 18) ret = ((Fn18) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16], call_args[17]);
    else if (expected == 19) ret = ((Fn19) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16], call_args[17], call_args[18]);
    else if (expected == 20) ret = ((Fn20) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16], call_args[17], call_args[18], call_args[19]);
    else if (expected == 21) ret = ((Fn21) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16], call_args[17], call_args[18], call_args[19], call_args[20]);
    else if (expected == 22) ret = ((Fn22) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16], call_args[17], call_args[18], call_args[19], call_args[20], call_args[21]);
    else if (expected == 23) ret = ((Fn23) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16], call_args[17], call_args[18], call_args[19], call_args[20], call_args[21], call_args[22]);
    else if (expected == 24) ret = ((Fn24) addr)(cl, call_args[0], call_args[1], call_args[2], call_args[3], call_args[4], call_args[5], call_args[6], call_args[7], call_args[8], call_args[9], call_args[10], call_args[11], call_args[12], call_args[13], call_args[14], call_args[15], call_args[16], call_args[17], call_args[18], call_args[19], call_args[20], call_args[21], call_args[22], call_args[23]);
    else {
        g_active_state = prev_state;
        FakeluaThrowError((State *) s, "host call > 24 fixed args not yet wired");
    }

    g_active_state = prev_state;
    return ret;
}

// Metatable-aware host helpers exported for GCC JIT .so
bool FakeluaHasMetatable(State *s_raw, VarTable *t) {
    return fl_get_metatable((FakeluaState *) s_raw, t) != (VarTable *) 0;
}

static CVar fl_get_mm(FakeluaState *s, CVar v, const char *mm_name) {
    if (v.type_ != VAR_TABLE || !cvar_t(v)) return flcc_nil();
    VarTable *mt = fl_get_metatable(s, cvar_t(v));
    if (!mt) return flcc_nil();
    return fl_table_rawget(mt, fl_make_cstr(s, mm_name));
}

CVar FakeluaMetaGetTable(State *s_raw, CVar t, CVar k) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (t.type_ == VAR_STRING) {
        CVar str_lib = flcc_get_global(s, "string");
        if (str_lib.type_ == VAR_TABLE && cvar_t(str_lib)) {
            return fl_table_rawget(cvar_t(str_lib), k);
        }
        return flcc_nil();
    }
    for (int depth = 0; depth < 64; ++depth) {
        if (t.type_ != VAR_TABLE || !cvar_t(t)) {
            FakeluaThrowError(s_raw, "attempt to index a non-table value");
        }
        CVar v = fl_table_rawget(cvar_t(t), k);
        if (v.type_ != VAR_NIL) return v;
        CVar mm = fl_get_mm(s, t, "__index");
        if (mm.type_ == VAR_NIL) return flcc_nil();
        if (mm.type_ == VAR_CLOSURE) {
            CVar args[2];
            args[0] = t;
            args[1] = k;
            return fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args));
        }
        t = mm;
    }
    FakeluaThrowError(s_raw, "__index chain too long");
    return flcc_nil();
}

void FakeluaMetaSetTable(State *s_raw, CVar t, CVar k, CVar v) {
    FakeluaState *s = (FakeluaState *) s_raw;
    for (int depth = 0; depth < 64; ++depth) {
        if (t.type_ != VAR_TABLE || !cvar_t(t)) {
            FakeluaThrowError(s_raw, "attempt to index a non-table value");
        }
        CVar existing = fl_table_rawget(cvar_t(t), k);
        if (existing.type_ != VAR_NIL) {
            fl_table_rawset(s, cvar_t(t), k, v);
            return;
        }
        CVar mm = fl_get_mm(s, t, "__newindex");
        if (mm.type_ == VAR_NIL) {
            fl_table_rawset(s, cvar_t(t), k, v);
            return;
        }
        if (mm.type_ == VAR_CLOSURE) {
            CVar args[3];
            args[0] = t;
            args[1] = k;
            args[2] = v;
            FakeluaCallClosureHost(s_raw, mm, 3, args);
            return;
        }
        t = mm;
    }
    FakeluaThrowError(s_raw, "__newindex chain too long");
}

static const char *fl_meta_arith_name(int op) {
    if (op == FL_META_ADD) return "__add";
    if (op == FL_META_SUB) return "__sub";
    if (op == FL_META_MUL) return "__mul";
    if (op == FL_META_DIV) return "__div";
    if (op == FL_META_IDIV) return "__idiv";
    if (op == FL_META_MOD) return "__mod";
    if (op == FL_META_POW) return "__pow";
    if (op == FL_META_BAND) return "__band";
    if (op == FL_META_BOR) return "__bor";
    if (op == FL_META_BXOR) return "__bxor";
    if (op == FL_META_SHL) return "__shl";
    if (op == FL_META_SHR) return "__shr";
    return "__add";
}

CVar FakeluaMetaArith(State *s_raw, int op, CVar a, CVar b) {
    FakeluaState *s = (FakeluaState *) s_raw;
    const char *mm_name = fl_meta_arith_name(op);
    CVar mm = fl_get_mm(s, a, mm_name);
    if (mm.type_ == VAR_NIL) mm = fl_get_mm(s, b, mm_name);
    if (mm.type_ == VAR_NIL) {
        FakeluaThrowError(s_raw, "attempt to perform arithmetic on a non-number value");
    }
    CVar args[2];
    args[0] = a;
    args[1] = b;
    return fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args));
}

CVar FakeluaMetaUnm(State *s_raw, CVar a) {
    FakeluaState *s = (FakeluaState *) s_raw;
    CVar mm = fl_get_mm(s, a, "__unm");
    if (mm.type_ == VAR_NIL) FakeluaThrowError(s_raw, "attempt to perform arithmetic on a non-number value");
    CVar args[2];
    args[0] = a;
    args[1] = a;
    return fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args));
}

CVar FakeluaMetaConcat(State *s_raw, CVar a, CVar b) {
    FakeluaState *s = (FakeluaState *) s_raw;
    CVar mm = fl_get_mm(s, a, "__concat");
    if (mm.type_ == VAR_NIL) mm = fl_get_mm(s, b, "__concat");
    if (mm.type_ == VAR_NIL) FakeluaThrowError(s_raw, "attempt to concatenate a non-string value");
    CVar args[2];
    args[0] = a;
    args[1] = b;
    return fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args));
}

CVar FakeluaMetaLen(State *s_raw, CVar a) {
    FakeluaState *s = (FakeluaState *) s_raw;
    CVar mm = fl_get_mm(s, a, "__len");
    if (mm.type_ != VAR_NIL) {
        CVar args[2];
        args[0] = a;
        args[1] = a;
        return fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args));
    }
    return flcc_int(fl_table_rawlen(cvar_t(a)));
}

CVar FakeluaMetaEq(State *s_raw, CVar a, CVar b) {
    FakeluaState *s = (FakeluaState *) s_raw;
    if (a.type_ == VAR_TABLE && b.type_ == VAR_TABLE && cvar_t(a) == cvar_t(b)) {
        return flcc_bool(true);
    }
    CVar mm = fl_get_mm(s, a, "__eq");
    if (mm.type_ == VAR_NIL) mm = fl_get_mm(s, b, "__eq");
    if (mm.type_ != VAR_NIL) {
        CVar args[2];
        args[0] = a;
        args[1] = b;
        return flcc_bool(fl_is_truthy(fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args))));
    }
    return flcc_bool(false);
}

CVar FakeluaMetaLt(State *s_raw, CVar a, CVar b) {
    FakeluaState *s = (FakeluaState *) s_raw;
    CVar mm = fl_get_mm(s, a, "__lt");
    if (mm.type_ == VAR_NIL) mm = fl_get_mm(s, b, "__lt");
    if (mm.type_ == VAR_NIL) FakeluaThrowError(s_raw, "attempt to compare tables");
    CVar args[2];
    args[0] = a;
    args[1] = b;
    return flcc_bool(fl_is_truthy(fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args))));
}

CVar FakeluaMetaLe(State *s_raw, CVar a, CVar b) {
    FakeluaState *s = (FakeluaState *) s_raw;
    CVar mm = fl_get_mm(s, a, "__le");
    if (mm.type_ == VAR_NIL) mm = fl_get_mm(s, b, "__le");
    if (mm.type_ != VAR_NIL) {
        CVar args[2];
        args[0] = a;
        args[1] = b;
        return flcc_bool(fl_is_truthy(fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args))));
    }
    mm = fl_get_mm(s, a, "__lt");
    if (mm.type_ == VAR_NIL) mm = fl_get_mm(s, b, "__lt");
    if (mm.type_ == VAR_NIL) FakeluaThrowError(s_raw, "attempt to compare tables");
    CVar args[2];
    args[0] = b;
    args[1] = a;
    return flcc_bool(!fl_is_truthy(fl_unwrap_single(FakeluaCallClosureHost(s_raw, mm, 2, args))));
}

// Format a float matching Lua 5.4 / C++ fakelua tostring()
static void fl_format_float(double d, char *buf, size_t cap) {
    snprintf(buf, cap, "%.14g", d);
    bool has_dot_or_exp = false;
    bool has_alpha = false;
    for (int i = 0; buf[i]; ++i) {
        char c = buf[i];
        if (c == '.' || c == 'e' || c == 'E') has_dot_or_exp = true;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) has_alpha = true;
    }
    if (!has_dot_or_exp && !has_alpha) {
        size_t len = strlen(buf);
        if (len + 2 < cap) {
            buf[len] = '.';
            buf[len + 1] = '0';
            buf[len + 2] = 0;
        }
    }
}

CVar fl_value_to_string(FakeluaState *s, CVar v) {
    if (v.type_ == VAR_TABLE && cvar_t(v)) {
        CVar mm = fl_get_mm(s, v, "__tostring");
        if (mm.type_ != VAR_NIL) {
            CVar args[1];
            args[0] = v;
            return fl_unwrap_single(FakeluaCallClosureHost((State *) s, mm, 1, args));
        }
    }
    char buf[128];
    if (v.type_ == VAR_NIL) return fl_make_cstr(s, "nil");
    if (v.type_ == VAR_BOOL) return fl_make_cstr(s, cvar_b(v) ? "true" : "false");
    if (v.type_ == VAR_INT) {
        int n = snprintf(buf, sizeof(buf), "%lld", (long long) cvar_i(v));
        return flcc_string(s, buf, n);
    }
    if (v.type_ == VAR_FLOAT) {
        fl_format_float(cvar_f(v), buf, sizeof(buf));
        return fl_make_cstr(s, buf);
    }
    if (v.type_ == VAR_STRING) return v;
    if (v.type_ == VAR_TABLE) {
        int n = snprintf(buf, sizeof(buf), "table: %p", (void *) cvar_t(v));
        return flcc_string(s, buf, n);
    }
    if (v.type_ == VAR_CLOSURE) {
        int n = snprintf(buf, sizeof(buf), "function: %p", (void *) cvar_cl(v));
        return flcc_string(s, buf, n);
    }
    return fl_make_cstr(s, "userdata");
}

// ===== Builtin Lua 5.4 Functions =====

static CVar fl_bi_print(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    int n = m ? (int) m->count : 0;
    for (int i = 0; i < n; ++i) {
        if (i > 0) fputc('\t', stdout);
        CVar sv = fl_value_to_string(s, m->vars[i]);
        if (sv.type_ == VAR_STRING && cvar_s(sv)) {
            // C++ fakelua prints via printf("%s"), which stops at the first NUL byte.
            const char *pd = cvar_s(sv)->data_;
            int pn = cvar_s(sv)->size_;
            int pl = 0;
            while (pl < pn && pd[pl] != 0) pl++;
            fwrite(pd, 1, (size_t) pl, stdout);
        }
    }
    fputc('\n', stdout);
    fflush(stdout);
    return flcc_nil();
}

static CVar fl_bi_type(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0) FakeluaThrowError((State *) s, "bad argument #1 to 'type' (value expected)");
    CVar v = m->vars[0];
    if (v.type_ == VAR_NIL) return fl_make_cstr(s, "nil");
    if (v.type_ == VAR_BOOL) return fl_make_cstr(s, "boolean");
    if (v.type_ == VAR_INT || v.type_ == VAR_FLOAT) return fl_make_cstr(s, "number");
    if (v.type_ == VAR_STRING) return fl_make_cstr(s, "string");
    if (v.type_ == VAR_TABLE) return fl_make_cstr(s, "table");
    if (v.type_ == VAR_CLOSURE) return fl_make_cstr(s, "function");
    return fl_make_cstr(s, "userdata");
}

static CVar fl_bi_tostring(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0) FakeluaThrowError((State *) s, "bad argument #1 to 'tostring' (value expected)");
    return fl_value_to_string(s, m->vars[0]);
}

static CVar fl_bi_tonumber(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0) FakeluaThrowError((State *) s, "bad argument #1 to 'tonumber' (value expected)");
    CVar v = m->vars[0];
    if (m->count >= 2 && m->vars[1].type_ != VAR_NIL) {
        if (v.type_ != VAR_STRING || !cvar_s(v)) {
            char msg[128];
            const char *tn = "value";
            if (v.type_ == VAR_INT || v.type_ == VAR_FLOAT) tn = "number";
            else if (v.type_ == VAR_BOOL) tn = "boolean";
            else if (v.type_ == VAR_TABLE) tn = "table";
            else if (v.type_ == VAR_CLOSURE) tn = "function";
            else if (v.type_ == VAR_NIL) tn = "nil";
            snprintf(msg, sizeof(msg), "bad argument #1 to 'tonumber' (string expected, got %s)", tn);
            FakeluaThrowError((State *) s, msg);
        }
        int64_t base64 = -1;
        if (m->vars[1].type_ == VAR_INT) base64 = cvar_i(m->vars[1]);
        else if (m->vars[1].type_ == VAR_FLOAT) {
            int64_t bi = 0;
            if (fl_double_fits_int64(cvar_f(m->vars[1]), &bi)) base64 = bi;
        } else if (m->vars[1].type_ == VAR_STRING && cvar_s(m->vars[1])) {
            const char *bs = fl_arena_cstr(s, cvar_s(m->vars[1])->data_, cvar_s(m->vars[1])->size_);
            char *be = (char *) 0;
            long long bv = strtoll(bs, &be, 10);
            if (be && be != bs && *be == 0) base64 = (int64_t) bv;
            else {
                char *bef = (char *) 0;
                double bdv = strtod(bs, &bef);
                if (bef && bef != bs && *bef == 0) {
                    int64_t bi = 0;
                    if (fl_double_fits_int64(bdv, &bi)) base64 = bi;
                    else return flcc_nil();
                } else {
                    FakeluaThrowError((State *) s, "bad argument #2 to 'tonumber' (number expected)");
                }
            }
        } else {
            FakeluaThrowError((State *) s, "bad argument #2 to 'tonumber' (number expected)");
        }
        if (base64 < 2 || base64 > 36) return flcc_nil();
        int base = (int) base64;
        const char *cstr = fl_arena_cstr(s, cvar_s(v)->data_, cvar_s(v)->size_);
        while (*cstr == ' ' || *cstr == '\t' || *cstr == '\n' || *cstr == '\r' || *cstr == '\f' || *cstr == '\v') cstr++;
        if (*cstr == 0) return flcc_nil();
        bool neg = false;
        if (*cstr == '-') { neg = true; cstr++; }
        else if (*cstr == '+') { cstr++; }
        uint64_t acc = 0;
        int digits = 0;
        while (*cstr) {
            int d = -1;
            unsigned char ch = (unsigned char) *cstr;
            if (ch >= '0' && ch <= '9') d = ch - '0';
            else if (ch >= 'a' && ch <= 'z') d = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'Z') d = ch - 'A' + 10;
            else break;
            if (d >= base) break;
            uint64_t limit = neg ? 9223372036854775808ULL : 9223372036854775807ULL;
            if (acc > (limit - (uint64_t) d) / (uint64_t) base) return flcc_nil();
            acc = acc * (uint64_t) base + (uint64_t) d;
            digits++;
            cstr++;
        }
        if (digits == 0) return flcc_nil();
        while (*cstr == ' ' || *cstr == '\t' || *cstr == '\n' || *cstr == '\r' || *cstr == '\f' || *cstr == '\v') cstr++;
        if (*cstr != 0) return flcc_nil();
        int64_t iv = neg ? (int64_t) (0ULL - acc) : (int64_t) acc;
        return flcc_int(iv);
    }
    if (v.type_ == VAR_INT || v.type_ == VAR_FLOAT) return v;
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        const char *str = fl_arena_cstr(s, cvar_s(v)->data_, cvar_s(v)->size_);
        while (*str == ' ' || *str == '\t' || *str == '\n' || *str == '\r' || *str == '\f' || *str == '\v') str++;
        if (*str == 0) return flcc_nil();
        const char *check = str;
        bool neg = false;
        if (*check == '-') { neg = true; check++; }
        else if (*check == '+') { check++; }
        // Reject inf/nan/infinity: first char after sign must be a digit or '.'
        if (!((*check >= '0' && *check <= '9') || *check == '.')) return flcc_nil();
        bool is_hex = (check[0] == '0' && (check[1] == 'x' || check[1] == 'X'));
        if (is_hex) {
            const char *hp = check + 2;
            bool has_fp = false;
            bool has_dig = false;
            uint64_t acc = 0;
            bool overflow = false;
            while (*hp) {
                unsigned char ch = (unsigned char) *hp;
                int d = -1;
                if (ch >= '0' && ch <= '9') d = ch - '0';
                else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
                else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
                else {
                    if (ch == '.' || ch == 'p' || ch == 'P') has_fp = true;
                    break;
                }
                has_dig = true;
                if (!overflow) {
                    uint64_t limit = neg ? 9223372036854775808ULL : 9223372036854775807ULL;
                    if (acc > (limit - (uint64_t) d) / 16ULL) overflow = true;
                    else acc = acc * 16ULL + (uint64_t) d;
                }
                hp++;
            }
            if (has_dig && !has_fp) {
                const char *tp = hp;
                while (*tp == ' ' || *tp == '\t' || *tp == '\n' || *tp == '\r' || *tp == '\f' || *tp == '\v') tp++;
                if (*tp == 0 && !overflow) {
                    return flcc_int(neg ? (int64_t) (0ULL - acc) : (int64_t) acc);
                }
            }
            // Fall through to strtod for hex floats or >63-bit hex integers
            char *end_f = (char *) 0;
            double fv = strtod(str, &end_f);
            if (end_f && end_f != str) {
                const char *p = end_f;
                while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f' || *p == '\v') p++;
                if (*p == 0) return flcc_float(fv);
            }
            return flcc_nil();
        }
        // Decimal integer check (no octal!)
        {
            const char *dp = check;
            uint64_t acc = 0;
            int digits = 0;
            bool overflow = false;
            while (*dp >= '0' && *dp <= '9') {
                int d = *dp - '0';
                digits++;
                if (!overflow) {
                    uint64_t limit = neg ? 9223372036854775808ULL : 9223372036854775807ULL;
                    if (acc > (limit - (uint64_t) d) / 10ULL) overflow = true;
                    else acc = acc * 10ULL + (uint64_t) d;
                }
                dp++;
            }
            if (digits > 0 && !overflow) {
                const char *tp = dp;
                while (*tp == ' ' || *tp == '\t' || *tp == '\n' || *tp == '\r' || *tp == '\f' || *tp == '\v') tp++;
                if (*tp == 0) return flcc_int(neg ? (int64_t) (0ULL - acc) : (int64_t) acc);
            }
        }
        char *end_f = (char *) 0;
        double fv = strtod(str, &end_f);
        if (end_f && end_f != str) {
            const char *p = end_f;
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f' || *p == '\v') p++;
            if (*p == 0) return flcc_float(fv);
        }
    }
    return flcc_nil();
}

static CVar fl_bi_next(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0 || m->vars[0].type_ != VAR_TABLE || !cvar_t(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'next' (table expected)");
    }
    VarTable *t = cvar_t(m->vars[0]);
    CVar key = (m->count >= 2) ? m->vars[1] : flcc_nil();
    key = fl_norm_key(key);

    // Traverse arr_ first, then quick_data_ or active_list_
    bool found_prev = (key.type_ == VAR_NIL);
    for (uint32_t i = 0; i < t->arr_size_; ++i) {
        CVar v = t->arr_[i];
        CVar k = flcc_int((int64_t) i + 1);
        // A key deleted during traversal (value now nil) is still a valid cursor.
        if (!found_prev && fl_cvar_equal(k, key)) { found_prev = true; continue; }
        if (v.type_ == VAR_NIL) continue;
        if (found_prev) {
            CVar res = FakeluaAllocMultiCVar((State *) s, 2);
            cvar_m(res)->vars[0] = k;
            cvar_m(res)->vars[1] = v;
            return res;
        }
    }
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            CVar k = ((VarEntry *)&t->quick_data_[i])->key;
            CVar v = ((VarEntry *)&t->quick_data_[i])->val;
            if (k.type_ == VAR_NIL) continue;
            if (!found_prev && fl_cvar_equal(k, key)) { found_prev = true; continue; }
            if (v.type_ == VAR_NIL) continue;
            if (found_prev) {
                CVar res = FakeluaAllocMultiCVar((State *) s, 2);
                cvar_m(res)->vars[0] = k;
                cvar_m(res)->vars[1] = v;
                return res;
            }
        }
    } else {
        for (uint32_t i = 0; i < t->count_; ++i) {
            TableNode *node = &t->nodes_[t->active_list_[i]];
            CVar k = node->entry.key;
            CVar v = node->entry.val;
            if (k.type_ == VAR_NIL) continue;
            if (!found_prev && fl_cvar_equal(k, key)) { found_prev = true; continue; }
            if (v.type_ == VAR_NIL) continue;
            if (found_prev) {
                CVar res = FakeluaAllocMultiCVar((State *) s, 2);
                cvar_m(res)->vars[0] = k;
                cvar_m(res)->vars[1] = v;
                return res;
            }
        }
    }
    if (!found_prev) FakeluaThrowError((State *) s, "invalid key to 'next'");
    return flcc_nil();
}

CVar fl_make_native_closure(FakeluaState *s, FakeluaCFunc fn) {
    VarClosure *cl = (VarClosure *) FakeluaAlloc((State *) s, sizeof(VarClosure), true);
    cl->func_ptr = (void *) fn;
    cl->upvalue_count = 0;
    cl->expected_arg_count = 1;
    cl->is_vararg = true;
    cl->code_str = (const char *) 0;
    return cvar_from_cl(cl);
}

CVar fl_make_native_iter_closure(FakeluaState *s, FakeluaCFunc fn) {
    VarClosure *cl = (VarClosure *) FakeluaAlloc((State *) s, sizeof(VarClosure) + 2 * sizeof(CVar *), false);
    cl->func_ptr = (void *) fn;
    cl->upvalue_count = 2;
    cl->expected_arg_count = 1;
    cl->is_vararg = true;
    cl->code_str = (const char *) 0;
    cl->upvalues[0] = (CVar *) 0;
    CVar *tag = (CVar *) FakeluaAlloc((State *) s, sizeof(CVar), false);
    *tag = flcc_nil();
    tag->flag_ = 0x4;
    cl->upvalues[1] = tag;
    return cvar_from_cl(cl);
}

static CVar fl_bi_collectgarbage(VarClosure *cl, CVar args_multi) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args_multi);
    const char *opt = "count";
    if (m && m->count >= 1 && m->vars[0].type_ != VAR_NIL) {
        if (m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
            return flcc_nil();
        }
        opt = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    }
    if (strcmp(opt, "collect") == 0 || strcmp(opt, "stop") == 0 || strcmp(opt, "restart") == 0) return flcc_int(0);
    if (strcmp(opt, "count") == 0) return flcc_float(1024.0);
    if (strcmp(opt, "step") == 0) return flcc_bool(true);
    if (strcmp(opt, "isrunning") == 0) return flcc_bool(true);
    if (strcmp(opt, "incremental") == 0 || strcmp(opt, "generational") == 0) return fl_make_cstr(s, "incremental");
    if (strcmp(opt, "setpause") == 0 || strcmp(opt, "setstepmul") == 0) return flcc_int(200);
    return flcc_nil();
}

static CVar fl_bi_pairs(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0) FakeluaThrowError((State *) s, "bad argument #1 to 'pairs' (value expected)");
    CVar t = m->vars[0];
    CVar mm = fl_get_mm(s, t, "__pairs");
    if (mm.type_ != VAR_NIL) {
        CVar args[1];
        args[0] = t;
        return FakeluaCallClosureHost((State *) s, mm, 1, args);
    }
    if (t.type_ != VAR_TABLE || !cvar_t(t)) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'pairs' (table expected)");
    }
    CVar res = FakeluaAllocMultiCVar((State *) s, 3);
    cvar_m(res)->vars[0] = fl_make_native_iter_closure(s, fl_bi_next);
    cvar_m(res)->vars[1] = t;
    cvar_m(res)->vars[2] = flcc_nil();
    return res;
}

static CVar fl_bi_ipairs_aux(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 2) return flcc_nil();
    CVar t = m->vars[0];
    int64_t idx = (m->vars[1].type_ == VAR_INT ? cvar_i(m->vars[1]) : (int64_t) cvar_f(m->vars[1])) + 1;
    CVar val = FakeluaMetaGetTable((State *) s, t, flcc_int(idx));
    if (val.type_ == VAR_NIL) return flcc_nil();
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_int(idx);
    cvar_m(res)->vars[1] = val;
    return res;
}

static CVar fl_bi_ipairs(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0 || m->vars[0].type_ != VAR_TABLE || !cvar_t(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'ipairs' (table expected)");
    }
    CVar res = FakeluaAllocMultiCVar((State *) s, 3);
    cvar_m(res)->vars[0] = fl_make_native_iter_closure(s, fl_bi_ipairs_aux);
    cvar_m(res)->vars[1] = m->vars[0];
    cvar_m(res)->vars[2] = flcc_int(0);
    return res;
}

static CVar fl_bi_select(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0) FakeluaThrowError((State *) s, "bad argument #1 to 'select'");
    int total = (int) m->count - 1;
    CVar idx = m->vars[0];
    if (idx.type_ == VAR_STRING && cvar_s(idx) && cvar_s(idx)->size_ > 0 && cvar_s(idx)->data_[0] == '#') {
        return flcc_int((int64_t) total);
    }
    int64_t i = 0;
    if (idx.type_ == VAR_INT) i = cvar_i(idx);
    else if (idx.type_ == VAR_FLOAT && fl_double_fits_int64(cvar_f(idx), &i)) {}
    else FakeluaThrowError((State *) s, "bad argument #1 to 'select' (number has no integer representation)");
    if (i < 0) {
        if (i < -(int64_t) total) i = 0;
        else i = total + i + 1;
    }
    if (i < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'select' (index out of range)");
    if (i > total) return FakeluaAllocMultiCVar((State *) s, 0);
    int out_n = total - (int) i + 1;
    CVar res = FakeluaAllocMultiCVar((State *) s, out_n);
    for (int j = 0; j < out_n; ++j) {
        cvar_m(res)->vars[j] = m->vars[(int) i + j];
    }
    return res;
}

static CVar fl_bi_rawget(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 2 || m->vars[0].type_ != VAR_TABLE) FakeluaThrowError((State *) s, "bad argument #1 to 'rawget' (table expected)");
    return fl_table_rawget(cvar_t(m->vars[0]), m->vars[1]);
}

static CVar fl_bi_rawset(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 3 || m->vars[0].type_ != VAR_TABLE) FakeluaThrowError((State *) s, "bad argument #1 to 'rawset' (table expected)");
    fl_table_rawset(s, cvar_t(m->vars[0]), m->vars[1], m->vars[2]);
    return m->vars[0];
}

static CVar fl_bi_rawequal(VarClosure *cl, CVar args_multi) {
    (void) cl;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 2) return flcc_bool(false);
    return flcc_bool(fl_cvar_equal(m->vars[0], m->vars[1]));
}

static CVar fl_bi_rawlen(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'rawlen'");
    if (m->vars[0].type_ == VAR_STRING && cvar_s(m->vars[0])) {
        return flcc_int((int64_t) cvar_s(m->vars[0])->size_);
    }
    if (m->vars[0].type_ == VAR_TABLE && cvar_t(m->vars[0])) {
        return flcc_int(fl_table_rawlen(cvar_t(m->vars[0])));
    }
    FakeluaThrowError((State *) s, "bad argument #1 to 'rawlen' (table or string expected)");
    return flcc_nil();
}

static CVar fl_bi_setmetatable(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 2 || m->vars[0].type_ != VAR_TABLE) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'setmetatable' (table expected)");
    }
    VarTable *mt = (VarTable *) 0;
    if (m->vars[1].type_ == VAR_TABLE) mt = cvar_t(m->vars[1]);
    else if (m->vars[1].type_ != VAR_NIL) {
        FakeluaThrowError((State *) s, "bad argument #2 to 'setmetatable' (nil or table expected)");
    }
    fl_set_metatable(s, cvar_t(m->vars[0]), mt);
    return m->vars[0];
}

static CVar fl_bi_getmetatable(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE) return flcc_nil();
    VarTable *mt = fl_get_metatable(s, cvar_t(m->vars[0]));
    if (!mt) return flcc_nil();
    return cvar_from_t(mt);
}

static CVar fl_bi_error(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    CVar msg = (m && m->count > 0) ? m->vars[0] : flcc_nil();
    fl_throw_val(s, msg, "error");
    return flcc_nil();
}

static CVar fl_bi_assert(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0 || !fl_is_truthy(m->vars[0])) {
        CVar msg = (m && m->count >= 2) ? m->vars[1] : fl_make_cstr(s, "assertion failed!");
        fl_throw_val(s, msg, "assertion failed!");
    }
    return args_multi;
}

static CVar fl_bi_pcall(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count == 0) FakeluaThrowError((State *) s, "bad argument #1 to 'pcall' (value expected)");
    if (s->err_depth >= FL_ERR_STACK_MAX) FakeluaThrowError((State *) s, "pcall nesting overflow");

    ErrorFrame *ef = &s->err_stack[s->err_depth++];
    ef->saved_lua_depth = s->lua_depth;
    ef->saved_loc = s->active_loc;

    if (_setjmp(ef->jb) == 0) {
        CVar fn = m->vars[0];
        int n = (int) m->count - 1;
        CVar ret = FakeluaCallClosureHost((State *) s, fn, n, n > 0 ? &m->vars[1] : (const CVar *) 0);
        s->err_depth--;
        if (ret.type_ == VAR_MULTI && cvar_m(ret)) {
            int rc = (int) cvar_m(ret)->count;
            CVar out = FakeluaAllocMultiCVar((State *) s, rc + 1);
            cvar_m(out)->vars[0] = flcc_bool(true);
            for (int i = 0; i < rc; ++i) cvar_m(out)->vars[i + 1] = cvar_m(ret)->vars[i];
            return out;
        }
        CVar out = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(out)->vars[0] = flcc_bool(true);
        cvar_m(out)->vars[1] = ret;
        return out;
    } else {
        s->err_depth--;
        CVar out = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(out)->vars[0] = flcc_bool(false);
        cvar_m(out)->vars[1] = s->has_error_val ? s->last_error_val : fl_make_cstr(s, s->last_error);
        return out;
    }
}

static CVar fl_bi_xpcall(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument #2 to 'xpcall' (value expected)");
    if (s->err_depth >= FL_ERR_STACK_MAX) FakeluaThrowError((State *) s, "xpcall nesting overflow");

    CVar fn = m->vars[0];
    CVar msgh = m->vars[1];
    ErrorFrame *ef = &s->err_stack[s->err_depth++];
    ef->saved_lua_depth = s->lua_depth;
    ef->saved_loc = s->active_loc;

    if (_setjmp(ef->jb) == 0) {
        int n = (int) m->count - 2;
        CVar ret = FakeluaCallClosureHost((State *) s, fn, n, n > 0 ? &m->vars[2] : (const CVar *) 0);
        s->err_depth--;
        if (ret.type_ == VAR_MULTI && cvar_m(ret)) {
            int rc = (int) cvar_m(ret)->count;
            CVar out = FakeluaAllocMultiCVar((State *) s, rc + 1);
            cvar_m(out)->vars[0] = flcc_bool(true);
            for (int i = 0; i < rc; ++i) cvar_m(out)->vars[i + 1] = cvar_m(ret)->vars[i];
            return out;
        }
        CVar out = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(out)->vars[0] = flcc_bool(true);
        cvar_m(out)->vars[1] = ret;
        return out;
    } else {
        s->err_depth--;
        CVar errv = s->has_error_val ? s->last_error_val : fl_make_cstr(s, s->last_error);
        CVar handled = fl_unwrap_single(FakeluaCallClosureHost((State *) s, msgh, 1, &errv));
        CVar out = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(out)->vars[0] = flcc_bool(false);
        cvar_m(out)->vars[1] = handled;
        return out;
    }
}

// Basic math / string / table helpers for Phase 1 parity scripts
static double fl_to_double(FakeluaState *s, CVar v) {
    if (v.type_ == VAR_INT) return (double) cvar_i(v);
    if (v.type_ == VAR_FLOAT) return cvar_f(v);
    FakeluaThrowError((State *) s, "number expected");
    return 0.0;
}

static CVar fl_math_floor(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'floor'");
    if (m->vars[0].type_ == VAR_INT) return m->vars[0];
    double d = floor(fl_to_double(s, m->vars[0]));
    int64_t iv = 0;
    if (fl_double_fits_int64(d, &iv)) return flcc_int(iv);
    return flcc_float(d);
}

static CVar fl_math_ceil(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'ceil'");
    if (m->vars[0].type_ == VAR_INT) return m->vars[0];
    double d = ceil(fl_to_double(s, m->vars[0]));
    int64_t iv = 0;
    if (fl_double_fits_int64(d, &iv)) return flcc_int(iv);
    return flcc_float(d);
}

static CVar fl_math_abs(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'abs'");
    if (m->vars[0].type_ == VAR_INT) {
        int64_t x = cvar_i(m->vars[0]);
        return flcc_int(x < 0 ? -x : x);
    }
    return flcc_float(fabs(fl_to_double(s, m->vars[0])));
}

static CVar fl_math_sqrt(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'sqrt'");
    return flcc_float(sqrt(fl_to_double(s, m->vars[0])));
}

static CVar fl_table_insert(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE || !cvar_t(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'table.insert' (table expected)");
    }
    if (m->count < 2 || m->count > 3) {
        FakeluaThrowError((State *) s, "wrong number of arguments to 'insert'");
    }
    VarTable *t = cvar_t(m->vars[0]);
    int64_t len = fl_table_rawlen(t);
    if (m->count == 2) {
        fl_table_rawset(s, t, flcc_int(len + 1), m->vars[1]);
    } else {
        int64_t pos = 0;
        if (m->vars[1].type_ == VAR_INT) pos = cvar_i(m->vars[1]);
        else if (m->vars[1].type_ == VAR_FLOAT && fl_double_fits_int64(cvar_f(m->vars[1]), &pos)) {}
        else FakeluaThrowError((State *) s, "bad argument #2 to 'table.insert' (number has no integer representation)");
        if (pos < 1 || pos > len + 1) {
            FakeluaThrowError((State *) s, "bad argument #2 to 'table.insert' (position out of bounds)");
        }
        for (int64_t i = len; i >= pos; --i) {
            fl_table_rawset(s, t, flcc_int(i + 1), fl_table_rawget(t, flcc_int(i)));
        }
        fl_table_rawset(s, t, flcc_int(pos), m->vars[2]);
    }
    return flcc_nil();
}

static CVar fl_table_concat(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE || !cvar_t(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'table.concat' (table expected)");
    }
    VarTable *t = cvar_t(m->vars[0]);
    const char *sep = "";
    int sep_len = 0;
    if (m->count >= 2 && m->vars[1].type_ != VAR_NIL) {
        if (m->vars[1].type_ == VAR_STRING && cvar_s(m->vars[1])) {
            sep = cvar_s(m->vars[1])->data_;
            sep_len = cvar_s(m->vars[1])->size_;
        } else if (m->vars[1].type_ == VAR_INT || m->vars[1].type_ == VAR_FLOAT) {
            CVar sv = fl_value_to_string(s, m->vars[1]);
            sep = cvar_s(sv)->data_;
            sep_len = cvar_s(sv)->size_;
        } else {
            FakeluaThrowError((State *) s, "bad argument #2 to 'table.concat' (string expected)");
        }
    }
    int64_t start_i = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_m_int(s, m->vars[2], "table.concat") : 1;
    int64_t end_j = (m->count >= 4 && m->vars[3].type_ != VAR_NIL) ? fl_m_int(s, m->vars[3], "table.concat") : fl_table_rawlen(t);
    if (start_i > end_j) return flcc_string(s, "", 0);
    if ((uint64_t) end_j - (uint64_t) start_i > 1000000ULL) {
        FakeluaThrowError((State *) s, "too many elements for 'table.concat'");
    }
    StrBuf sb;
    sb.init();
    for (int64_t i = start_i; i <= end_j; ++i) {
        if (i > start_i && sep_len > 0) sb.append_n(sep, (size_t) sep_len);
        CVar elem = fl_table_rawget(t, flcc_int(i));
        if (elem.type_ != VAR_STRING && elem.type_ != VAR_INT && elem.type_ != VAR_FLOAT) {
            sb.destroy();
            FakeluaThrowError((State *) s, "invalid value in table for 'concat'");
        }
        CVar sv = fl_value_to_string(s, elem);
        if (sv.type_ == VAR_STRING && cvar_s(sv)) {
            sb.append_n(cvar_s(sv)->data_, (size_t) cvar_s(sv)->size_);
        }
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_table_unpack(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE) FakeluaThrowError((State *) s, "bad argument #1 to 'table.unpack'");
    VarTable *t = cvar_t(m->vars[0]);
    int64_t i = (m->count >= 2 && m->vars[1].type_ != VAR_NIL) ? fl_m_int(s, m->vars[1], "table.unpack") : 1;
    int64_t j = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_m_int(s, m->vars[2], "table.unpack") : fl_table_rawlen(t);
    if (j >= i && ((uint64_t) j - (uint64_t) i) > 1000000ULL) FakeluaThrowError((State *) s, "too many results to unpack");
    int64_t cnt = j >= i ? (j - i + 1) : 0;
    CVar res = FakeluaAllocMultiCVar((State *) s, (int) cnt);
    for (int64_t k = 0; k < cnt; ++k) {
        cvar_m(res)->vars[k] = fl_table_rawget(t, flcc_int(i + k));
    }
    return res;
}

static CVar fl_string_sub(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    VarMulti *m = cvar_m(args_multi);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument #1 to 'string.sub'");
    CVar s0 = m->vars[0];
    if (s0.type_ == VAR_INT || s0.type_ == VAR_FLOAT) s0 = fl_value_to_string(s, s0);
    if (s0.type_ != VAR_STRING || !cvar_s(s0)) FakeluaThrowError((State *) s, "bad argument #1 to 'string.sub'");
    VarString *vs = cvar_s(s0);
    int64_t len = vs->size_;
    int64_t i = 0;
    if (m->vars[1].type_ == VAR_INT) i = cvar_i(m->vars[1]);
    else if (m->vars[1].type_ == VAR_FLOAT && fl_double_fits_int64(cvar_f(m->vars[1]), &i)) {}
    else FakeluaThrowError((State *) s, "bad argument #2 to 'string.sub' (number has no integer representation)");
    int64_t j = len;
    if (m->count >= 3 && m->vars[2].type_ != VAR_NIL) {
        if (m->vars[2].type_ == VAR_INT) j = cvar_i(m->vars[2]);
        else if (m->vars[2].type_ == VAR_FLOAT && fl_double_fits_int64(cvar_f(m->vars[2]), &j)) {}
        else FakeluaThrowError((State *) s, "bad argument #3 to 'string.sub' (number has no integer representation)");
    }
    if (i < 0) i = len + i + 1;
    if (j < 0) j = len + j + 1;
    if (i < 1) i = 1;
    if (j > len) j = len;
    if (i > j) return flcc_string(s, "", 0);
    return flcc_string(s, vs->data_ + (i - 1), (int) (j - i + 1));
}

// ===== Public C Embedding API =====

void flcc_register_cfunc(FakeluaState *s, const char *name, FakeluaCFunc fn) {
    if (!s || !name || !fn) return;
    fl_table_rawset(s, cvar_t(s->globals), fl_make_cstr(s, name), fl_make_native_closure(s, fn));
}

void flcc_set_global(FakeluaState *s, const char *name, CVar val) {
    if (!s || !name) return;
    fl_table_rawset(s, cvar_t(s->globals), fl_make_cstr(s, name), val);
}

CVar flcc_get_global(FakeluaState *s, const char *name) {
    if (!s || !name) return flcc_nil();
    return fl_table_rawget(cvar_t(s->globals), fl_make_cstr(s, name));
}

const char *flcc_last_error(FakeluaState *s) {
    return s ? s->last_error : "";
}

void flcc_set_jit_type(FakeluaState *s, int jit_type) {
    if (!s) return;
    if (jit_type == 1 || jit_type == 2) s->jit_ctx = jit_type;
}

int flcc_get_jit_type(FakeluaState *s) {
    return s ? s->jit_ctx : 1;
}

FakeluaState *flcc_new_state(void) {
    FakeluaState *s = (FakeluaState *) calloc(1, sizeof(FakeluaState));
    s->vm_version = 1;
    s->log_level = 3;
    s->jit_ctx = 1; // JIT_GCC
    s->globals = fl_table_new(s);
    g_active_state = s;

    flcc_set_global(s, "_G", s->globals);
    flcc_set_global(s, "_VERSION", fl_make_cstr(s, "Lua 5.4"));

    flcc_register_cfunc(s, "print", fl_bi_print);
    flcc_register_cfunc(s, "type", fl_bi_type);
    flcc_register_cfunc(s, "tostring", fl_bi_tostring);
    flcc_register_cfunc(s, "tonumber", fl_bi_tonumber);
    flcc_register_cfunc(s, "next", fl_bi_next);
    flcc_register_cfunc(s, "pairs", fl_bi_pairs);
    flcc_set_global(s, "_VERSION", fl_make_cstr(s, "Fakelua 5.4"));
    flcc_register_cfunc(s, "collectgarbage", fl_bi_collectgarbage);
    flcc_register_cfunc(s, "ipairs", fl_bi_ipairs);
    flcc_register_cfunc(s, "select", fl_bi_select);
    flcc_register_cfunc(s, "rawget", fl_bi_rawget);
    flcc_register_cfunc(s, "rawset", fl_bi_rawset);
    flcc_register_cfunc(s, "rawequal", fl_bi_rawequal);
    flcc_register_cfunc(s, "rawlen", fl_bi_rawlen);
    flcc_register_cfunc(s, "setmetatable", fl_bi_setmetatable);
    flcc_register_cfunc(s, "getmetatable", fl_bi_getmetatable);
    flcc_register_cfunc(s, "pcall", fl_bi_pcall);
    flcc_register_cfunc(s, "xpcall", fl_bi_xpcall);
    flcc_register_cfunc(s, "error", fl_bi_error);
    flcc_register_cfunc(s, "assert", fl_bi_assert);

    // math table
    CVar math_t = fl_table_new(s);
    fl_table_rawset(s, cvar_t(math_t), fl_make_cstr(s, "floor"), fl_make_native_closure(s, fl_math_floor));
    fl_table_rawset(s, cvar_t(math_t), fl_make_cstr(s, "ceil"), fl_make_native_closure(s, fl_math_ceil));
    fl_table_rawset(s, cvar_t(math_t), fl_make_cstr(s, "abs"), fl_make_native_closure(s, fl_math_abs));
    fl_table_rawset(s, cvar_t(math_t), fl_make_cstr(s, "sqrt"), fl_make_native_closure(s, fl_math_sqrt));
    fl_table_rawset(s, cvar_t(math_t), fl_make_cstr(s, "pi"), flcc_float(3.14159265358979323846));
    fl_table_rawset(s, cvar_t(math_t), fl_make_cstr(s, "maxinteger"), flcc_int(9223372036854775807LL));
    fl_table_rawset(s, cvar_t(math_t), fl_make_cstr(s, "mininteger"), flcc_int(-9223372036854775807LL - 1LL));
    flcc_set_global(s, "math", math_t);

    // table lib
    CVar table_t = fl_table_new(s);
    fl_table_rawset(s, cvar_t(table_t), fl_make_cstr(s, "insert"), fl_make_native_closure(s, fl_table_insert));
    fl_table_rawset(s, cvar_t(table_t), fl_make_cstr(s, "concat"), fl_make_native_closure(s, fl_table_concat));
    fl_table_rawset(s, cvar_t(table_t), fl_make_cstr(s, "unpack"), fl_make_native_closure(s, fl_table_unpack));
    flcc_set_global(s, "table", table_t);

    // string lib
    CVar string_t = fl_table_new(s);
    fl_table_rawset(s, cvar_t(string_t), fl_make_cstr(s, "sub"), fl_make_native_closure(s, fl_string_sub));
    flcc_set_global(s, "string", string_t);

    fl_register_lib_math(s);
    fl_register_lib_table(s);
    fl_register_lib_string(s);
    fl_register_lib_utf8(s);
    fl_register_lib_os(s);
    fl_register_lib_io(s);
    fl_register_lib_package(s);
    fl_register_all_libs(s);

    return s;
}

void flcc_close_state(FakeluaState *s) {
    if (!s) return;
    fl_interp_free_all(s);
    for (int i = 0; i < s->so_count; ++i) {
        if (s->so_handles[i]) dlclose(s->so_handles[i]);
        if (s->so_paths[i]) {
            unlink(s->so_paths[i]);
            free(s->so_paths[i]);
        }
    }
    if (s->so_handles) free(s->so_handles);
    if (s->so_paths) free(s->so_paths);
    if (s->mt_keys) free(s->mt_keys);
    if (s->mt_vals) free(s->mt_vals);

    ArenaBlock *b = s->arena_head;
    while (b) {
        ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    if (g_active_state == s) g_active_state = (FakeluaState *) 0;
    free(s);
}

int flcc_type(CVar v) { return v.type_; }
bool flcc_as_bool(CVar v) { return cvar_b(v); }
int64_t flcc_as_int(CVar v) { return v.type_ == VAR_INT ? cvar_i(v) : (v.type_ == VAR_FLOAT ? (int64_t) cvar_f(v) : 0); }
double flcc_as_float(CVar v) { return v.type_ == VAR_FLOAT ? cvar_f(v) : (v.type_ == VAR_INT ? (double) cvar_i(v) : 0.0); }
const char *flcc_as_cstr(CVar v) { return (v.type_ == VAR_STRING && cvar_s(v)) ? cvar_s(v)->data_ : ""; }

int flcc_argc(CVar args_multi) {
    if (args_multi.type_ == VAR_MULTI) return cvar_m(args_multi) ? (int) cvar_m(args_multi)->count : 0;
    return args_multi.type_ == VAR_NIL ? 0 : 1;
}
CVar flcc_arg(CVar args_multi, int idx) {
    if (args_multi.type_ == VAR_MULTI) {
        VarMulti *m = cvar_m(args_multi);
        if (!m || idx < 0 || idx >= (int) m->count) return flcc_nil();
        return m->vars[idx];
    }
    return idx == 0 ? args_multi : flcc_nil();
}
