// Lua 5.4 register bytecode compiler & interpreter backend (JIT_INTERP = 2)
// in FakeCC .cpp dialect. Shares FakeluaState, CVar ABI, stdlib, and libs/
// with the GCC JIT backend, while strictly enforcing cross-backend closure isolation.
package main;

// Bytecode opcodes
const int IOP_LOADNIL = 1;
const int IOP_LOADBOOL = 2;
const int IOP_LOADK = 3;
const int IOP_MOVE = 4;
const int IOP_UNWRAP = 5;

const int IOP_BOX_NEW = 6;
const int IOP_GETBOX = 7;
const int IOP_SETBOX = 8;
const int IOP_GETUPVAL = 9;
const int IOP_SETUPVAL = 10;

const int IOP_GETGLOBAL = 11;
const int IOP_SETGLOBAL = 12;
const int IOP_SETPKGFUNC = 13;

const int IOP_NEWTABLE = 14;
const int IOP_GETTABLE = 15;
const int IOP_SETTABLE = 16;
const int IOP_TABLE_APPEND = 17;
const int IOP_TABLE_APPEND_VAR = 18;

const int IOP_ADD = 19;
const int IOP_SUB = 20;
const int IOP_MUL = 21;
const int IOP_DIV = 22;
const int IOP_IDIV = 23;
const int IOP_MOD = 24;
const int IOP_POW = 25;
const int IOP_BAND = 26;
const int IOP_BOR = 27;
const int IOP_BXOR = 28;
const int IOP_SHL = 29;
const int IOP_SHR = 30;
const int IOP_CONCAT = 31;
const int IOP_UNM = 32;
const int IOP_NOT = 33;
const int IOP_LEN = 34;
const int IOP_BNOT = 35;

const int IOP_EQ = 36;
const int IOP_NE = 37;
const int IOP_LT = 38;
const int IOP_LE = 39;

const int IOP_JMP = 40;
const int IOP_JMP_FALSE = 41;
const int IOP_JMP_TRUE = 42;

const int IOP_CLOSURE = 43;
const int IOP_CALL = 44;
const int IOP_CALL_VAR = 45;
const int IOP_VARARG = 46;
const int IOP_PACK_MULTI = 47;
const int IOP_PACK_MULTI_VAR = 48;
const int IOP_UNPACK = 49;

const int IOP_TBC_MARK = 50;
const int IOP_TBC_CLOSE = 51;

const int IOP_FORPREP = 52;
const int IOP_FORLOOP = 53;

const int IOP_RETURN = 54;

typedef struct InterpInstr {
    int op;
    int a;
    int b;
    int c;
    int line;
} InterpInstr;

typedef struct InterpUpvalDesc {
    bool in_stack;
    int idx;
    bool is_const;
} InterpUpvalDesc;

typedef struct InterpProto {
    InterpInstr *code;
    int code_count;
    int code_cap;
    CVar *consts;
    int const_count;
    int const_cap;
    struct InterpProto **protos;
    int proto_count;
    int proto_cap;
    InterpUpvalDesc *upvals;
    int upval_count;
    int upval_cap;
    int param_count;
    bool is_vararg;
    int max_regs;
    int max_boxes;
    char *name;
    char *pkg_name;
} InterpProto;

typedef struct InterpTbcEntry {
    int slot;
    bool is_box;
    int scope_id;
} InterpTbcEntry;

typedef struct InterpTbcFrame {
    struct InterpTbcFrame *prev;
    int err_depth;
    CVar *regs;
    CVar **boxes;
    InterpTbcEntry entries[64];
    int count;
} InterpTbcFrame;

static InterpProto *fl_interp_proto_new(FakeluaState *s, const char *name, const char *pkg_name) {
    InterpProto *p = (InterpProto *) calloc(1, sizeof(InterpProto));
    if (name && name[0]) {
        size_t nlen = strlen(name);
        p->name = (char *) malloc(nlen + 1);
        memcpy(p->name, name, nlen + 1);
    }
    if (pkg_name && pkg_name[0]) {
        size_t plen = strlen(pkg_name);
        p->pkg_name = (char *) malloc(plen + 1);
        memcpy(p->pkg_name, pkg_name, plen + 1);
    }
    if (s->interp_proto_count >= s->interp_proto_cap) {
        int ncap = s->interp_proto_cap == 0 ? 32 : s->interp_proto_cap * 2;
        s->interp_protos = (void **) realloc(s->interp_protos, (size_t) ncap * sizeof(void *));
        s->interp_proto_cap = ncap;
    }
    s->interp_protos[s->interp_proto_count++] = (void *) p;
    return p;
}

void fl_interp_free_all(FakeluaState *s) {
    if (!s || !s->interp_protos) return;
    for (int i = 0; i < s->interp_proto_count; ++i) {
        InterpProto *p = (InterpProto *) s->interp_protos[i];
        if (!p) continue;
        if (p->code) free(p->code);
        if (p->consts) free(p->consts);
        if (p->protos) free(p->protos);
        if (p->upvals) free(p->upvals);
        if (p->name) free(p->name);
        if (p->pkg_name) free(p->pkg_name);
        free(p);
    }
    free(s->interp_protos);
    s->interp_protos = (void **) 0;
    s->interp_proto_count = 0;
    s->interp_proto_cap = 0;
}

static int fl_proto_emit(InterpProto *p, int op, int a, int b, int c, int line) {
    if (p->code_count >= p->code_cap) {
        int ncap = p->code_cap == 0 ? 64 : p->code_cap * 2;
        p->code = (InterpInstr *) realloc(p->code, (size_t) ncap * sizeof(InterpInstr));
        p->code_cap = ncap;
    }
    int idx = p->code_count++;
    p->code[idx].op = op;
    p->code[idx].a = a;
    p->code[idx].b = b;
    p->code[idx].c = c;
    p->code[idx].line = line;
    return idx;
}

static int fl_proto_add_const(InterpProto *p, CVar v) {
    for (int i = 0; i < p->const_count; ++i) {
        if (p->consts[i].type_ == v.type_) {
            if (v.type_ == VAR_INT && cvar_i(p->consts[i]) == cvar_i(v)) return i;
            if (v.type_ == VAR_STRING && cvar_s(p->consts[i]) && cvar_s(v) &&
                cvar_s(p->consts[i])->size_ == cvar_s(v)->size_ &&
                memcmp(cvar_s(p->consts[i])->data_, cvar_s(v)->data_, (size_t) cvar_s(v)->size_) == 0) {
                return i;
            }
        }
    }
    if (p->const_count >= p->const_cap) {
        int ncap = p->const_cap == 0 ? 32 : p->const_cap * 2;
        p->consts = (CVar *) realloc(p->consts, (size_t) ncap * sizeof(CVar));
        p->const_cap = ncap;
    }
    int idx = p->const_count++;
    p->consts[idx] = v;
    return idx;
}

static int fl_proto_add_child(InterpProto *p, InterpProto *child) {
    if (p->proto_count >= p->proto_cap) {
        int ncap = p->proto_cap == 0 ? 8 : p->proto_cap * 2;
        p->protos = (InterpProto **) realloc(p->protos, (size_t) ncap * sizeof(InterpProto *));
        p->proto_cap = ncap;
    }
    int idx = p->proto_count++;
    p->protos[idx] = child;
    return idx;
}

static int fl_proto_add_upval(InterpProto *p, bool in_stack, int idx, bool is_const) {
    for (int i = 0; i < p->upval_count; ++i) {
        if (p->upvals[i].in_stack == in_stack && p->upvals[i].idx == idx) return i;
    }
    if (p->upval_count >= p->upval_cap) {
        int ncap = p->upval_cap == 0 ? 8 : p->upval_cap * 2;
        p->upvals = (InterpUpvalDesc *) realloc(p->upvals, (size_t) ncap * sizeof(InterpUpvalDesc));
        p->upval_cap = ncap;
    }
    int u = p->upval_count++;
    p->upvals[u].in_stack = in_stack;
    p->upvals[u].idx = idx;
    p->upvals[u].is_const = is_const;
    return u;
}

// ============================================================
// Bytecode Compiler
// ============================================================

typedef struct IcLocal {
    const char *name;
    int reg;
    int box_slot; // -1 if not boxed
    int scope_depth;
    bool is_const;
    bool is_close;
    bool is_top_const;
} IcLocal;

typedef struct IcLabel {
    char name[64];
    int pc;
    int scope_depth;
    int tbc_depth;
} IcLabel;

typedef struct IcGoto {
    char name[64];
    int jmp_pc;
    int tbc_pc;
    int scope_depth;
    int tbc_depth;
} IcGoto;

typedef struct IcLoop {
    int break_jmps[64];
    int break_count;
    int cont_jmps[64];
    int cont_count;
    int scope_depth;
    int tbc_depth;
} IcLoop;

typedef struct IcFuncCtx {
    struct IcFuncCtx *parent;
    InterpProto *proto;
    IcLocal locals[512];
    int local_count;
    const char *upval_names[256];
    int reg_top;
    int box_count;
    int scope_depth;
    int tbc_depth;
    bool is_top_level;

    IcLabel labels[128];
    int label_count;
    IcGoto gotos[128];
    int goto_count;

    IcLoop loops[32];
    int loop_depth;
} IcFuncCtx;

class InterpCompiler {
public:
    FakeluaState *s;
    IcFuncCtx *cur;
    char pkg_name[128];
    bool has_err;
    char err_msg[256];

    void init(FakeluaState *st) {
        this->s = st;
        this->cur = (IcFuncCtx *) 0;
        this->pkg_name[0] = 0;
        this->has_err = false;
        this->err_msg[0] = 0;
    }

    void fail(const char *msg) {
        if (!this->has_err) {
            this->has_err = true;
            snprintf(this->err_msg, sizeof(this->err_msg), "%s", msg);
        }
    }

    int alloc_reg() {
        int r = this->cur->reg_top++;
        if (this->cur->reg_top > this->cur->proto->max_regs) {
            this->cur->proto->max_regs = this->cur->reg_top;
        }
        return r;
    }

    int alloc_regs(int n) {
        int base = this->cur->reg_top;
        this->cur->reg_top += n;
        if (this->cur->reg_top > this->cur->proto->max_regs) {
            this->cur->proto->max_regs = this->cur->reg_top;
        }
        return base;
    }

    int alloc_box() {
        int b = this->cur->box_count++;
        if (this->cur->box_count > this->cur->proto->max_boxes) {
            this->cur->proto->max_boxes = this->cur->box_count;
        }
        return b;
    }

    int str_const(const char *str, int len) {
        if (len < 0) len = (int) strlen(str);
        VarString *vs = (VarString *) FakeluaAlloc((State *) this->s, sizeof(VarString) + (size_t) len + 1, true);
        vs->size_ = len;
        vs->hash_ = fl_hash_bytes(str, len);
        if (len > 0) memcpy(vs->data_, str, (size_t) len);
        vs->data_[len] = 0;
        return fl_proto_add_const(this->cur->proto, cvar_from_s(vs));
    }

    // AST capture analysis (mirrors CGen)
    bool name_in_expr_list(AstExpr **list, int n, const char *name) {
        for (int i = 0; i < n; ++i) {
            if (this->name_in_nested_func_expr(list[i], name, true)) return true;
        }
        return false;
    }

    bool name_in_nested_func_expr(AstExpr *e, const char *name, bool in_nested) {
        if (!e) return false;
        if (e->kind == EXPR_IDENT) return in_nested && e->sval && strcmp(e->sval, name) == 0;
        if (e->kind == EXPR_UNARY) return this->name_in_nested_func_expr(e->left, name, in_nested);
        if (e->kind == EXPR_BINARY) {
            return this->name_in_nested_func_expr(e->left, name, in_nested) ||
                   this->name_in_nested_func_expr(e->right, name, in_nested);
        }
        if (e->kind == EXPR_INDEX) {
            return this->name_in_nested_func_expr(e->left, name, in_nested) ||
                   this->name_in_nested_func_expr(e->right, name, in_nested);
        }
        if (e->kind == EXPR_FIELD) return this->name_in_nested_func_expr(e->left, name, in_nested);
        if (e->kind == EXPR_CALL || e->kind == EXPR_METHOD) {
            if (this->name_in_nested_func_expr(e->left, name, in_nested)) return true;
            for (int i = 0; i < e->arg_count; ++i) {
                if (this->name_in_nested_func_expr(e->args[i], name, in_nested)) return true;
            }
            return false;
        }
        if (e->kind == EXPR_TABLE) {
            for (int i = 0; i < e->field_count; ++i) {
                if (this->name_in_nested_func_expr(e->fields[i].key, name, in_nested)) return true;
                if (this->name_in_nested_func_expr(e->fields[i].val, name, in_nested)) return true;
            }
            return false;
        }
        if (e->kind == EXPR_FUNC) {
            for (int i = 0; i < e->param_count; ++i) {
                if (strcmp(e->params[i], name) == 0) return false;
            }
            return this->name_in_nested_func_block(e->body, name, true);
        }
        return false;
    }

    bool name_in_nested_func_block(AstBlock *blk, const char *name, bool in_nested) {
        if (!blk) return false;
        for (int i = 0; i < blk->count; ++i) {
            AstStmt *st = blk->stmts[i];
            if (st->kind == STMT_LOCAL) {
                for (int j = 0; j < st->rhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->rhs[j], name, in_nested)) return true;
                }
                for (int j = 0; j < st->name_count; ++j) {
                    if (strcmp(st->names[j], name) == 0) return false;
                }
            } else if (st->kind == STMT_ASSIGN) {
                for (int j = 0; j < st->lhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->lhs[j], name, in_nested)) return true;
                }
                for (int j = 0; j < st->rhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->rhs[j], name, in_nested)) return true;
                }
            } else if (st->kind == STMT_EXPR) {
                if (this->name_in_nested_func_expr(st->expr, name, in_nested)) return true;
            } else if (st->kind == STMT_RETURN) {
                for (int j = 0; j < st->rhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->rhs[j], name, in_nested)) return true;
                }
            } else if (st->kind == STMT_IF) {
                for (int j = 0; j < st->branch_count; ++j) {
                    if (this->name_in_nested_func_expr(st->branches[j].cond, name, in_nested)) return true;
                    if (this->name_in_nested_func_block(st->branches[j].body, name, in_nested)) return true;
                }
            } else if (st->kind == STMT_WHILE || st->kind == STMT_REPEAT) {
                if (this->name_in_nested_func_expr(st->expr, name, in_nested)) return true;
                if (this->name_in_nested_func_block(st->body, name, in_nested)) return true;
            } else if (st->kind == STMT_DO) {
                if (this->name_in_nested_func_block(st->body, name, in_nested)) return true;
            } else if (st->kind == STMT_FOR_NUM) {
                if (this->name_in_nested_func_expr(st->start_expr, name, in_nested)) return true;
                if (this->name_in_nested_func_expr(st->stop_expr, name, in_nested)) return true;
                if (this->name_in_nested_func_expr(st->step_expr, name, in_nested)) return true;
                if (strcmp(st->str, name) != 0) {
                    if (this->name_in_nested_func_block(st->body, name, in_nested)) return true;
                }
            } else if (st->kind == STMT_FOR_GEN) {
                for (int j = 0; j < st->rhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->rhs[j], name, in_nested)) return true;
                }
                bool shadowed = false;
                for (int j = 0; j < st->name_count; ++j) {
                    if (strcmp(st->names[j], name) == 0) shadowed = true;
                }
                if (!shadowed && this->name_in_nested_func_block(st->body, name, in_nested)) return true;
            } else if (st->kind == STMT_FUNC) {
                if (st->is_local) {
                    if (strcmp(st->str, name) == 0) {
                        if (this->name_in_nested_func_expr(st->func_expr, name, in_nested)) return true;
                        return false;
                    }
                    if (this->name_in_nested_func_expr(st->func_expr, name, in_nested)) return true;
                } else {
                    if (this->name_in_nested_func_expr(st->func_target, name, in_nested)) return true;
                    if (this->name_in_nested_func_expr(st->func_expr, name, in_nested)) return true;
                }
            }
        }
        return false;
    }

    bool top_stmt_defines_local(AstStmt *st, const char *name) {
        if (!st || !name) return false;
        if (st->kind == STMT_LOCAL) {
            for (int i = 0; i < st->name_count; ++i) {
                if (st->names[i] && strcmp(st->names[i], name) == 0) return true;
            }
        } else if (st->kind == STMT_FUNC && st->is_local && st->str) {
            if (strcmp(st->str, name) == 0) return true;
        }
        return false;
    }

    int find_local(IcFuncCtx *ctx, const char *name) {
        for (int i = ctx->local_count - 1; i >= 0; --i) {
            if (strcmp(ctx->locals[i].name, name) == 0) return i;
        }
        return -1;
    }

    int resolve_upval(IcFuncCtx *ctx, const char *name, bool *out_const) {
        if (!ctx->parent) return -1;
        int li = this->find_local(ctx->parent, name);
        if (li >= 0) {
            IcLocal *loc = &ctx->parent->locals[li];
            if (loc->box_slot < 0) {
                // Should have been boxed by pre-pass
                loc->box_slot = ctx->parent->box_count++;
                if (ctx->parent->box_count > ctx->parent->proto->max_boxes) {
                    ctx->parent->proto->max_boxes = ctx->parent->box_count;
                }
            }
            int u = fl_proto_add_upval(ctx->proto, true, loc->box_slot, loc->is_const || loc->is_close);
            ctx->upval_names[u] = name;
            if (out_const) *out_const = loc->is_const || loc->is_close;
            return u;
        }
        bool p_const = false;
        int pu = this->resolve_upval(ctx->parent, name, &p_const);
        if (pu >= 0) {
            int u = fl_proto_add_upval(ctx->proto, false, pu, p_const);
            ctx->upval_names[u] = name;
            if (out_const) *out_const = p_const;
            return u;
        }
        return -1;
    }

    int add_local(const char *name, bool boxed, bool is_const, bool is_close) {
        if (this->cur->local_count >= 512) {
            this->fail("too many local variables");
            return 0;
        }
        int idx = this->cur->local_count++;
        IcLocal *loc = &this->cur->locals[idx];
        loc->name = name;
        loc->scope_depth = this->cur->scope_depth;
        loc->is_const = is_const;
        loc->is_close = is_close;
        loc->is_top_const = this->cur->is_top_level;
        if (boxed) {
            loc->reg = -1;
            loc->box_slot = this->alloc_box();
            fl_proto_emit(this->cur->proto, IOP_BOX_NEW, loc->box_slot, loc->is_top_const ? 1 : 0, 0, 0);
        } else {
            loc->reg = this->alloc_reg();
            loc->box_slot = -1;
        }
        return idx;
    }

    bool is_multi_expr(AstExpr *e) {
        if (!e) return false;
        return e->kind == EXPR_CALL || e->kind == EXPR_METHOD || e->kind == EXPR_VARARG;
    }

    // Emit expression into target register dst (single value if !keep_multi)
    void emit_expr_to(AstExpr *e, int dst, bool keep_multi) {
        if (this->has_err || !e) {
            fl_proto_emit(this->cur->proto, IOP_LOADNIL, dst, 0, 0, 0);
            return;
        }
        InterpProto *p = this->cur->proto;
        int ln = e->line;
        int saved_top = this->cur->reg_top;

        if (e->kind == EXPR_NIL) {
            fl_proto_emit(p, IOP_LOADNIL, dst, 0, 0, ln);
            return;
        }
        if (e->kind == EXPR_BOOL) {
            fl_proto_emit(p, IOP_LOADBOOL, dst, e->bval ? 1 : 0, 0, ln);
            return;
        }
        if (e->kind == EXPR_INT) {
            int k = fl_proto_add_const(p, flcc_int(e->ival));
            fl_proto_emit(p, IOP_LOADK, dst, k, 0, ln);
            return;
        }
        if (e->kind == EXPR_FLOAT) {
            int k = fl_proto_add_const(p, flcc_float(e->fval));
            fl_proto_emit(p, IOP_LOADK, dst, k, 0, ln);
            return;
        }
        if (e->kind == EXPR_STRING) {
            int k = this->str_const(e->sval ? e->sval : "", e->slen);
            fl_proto_emit(p, IOP_LOADK, dst, k, 0, ln);
            return;
        }
        if (e->kind == EXPR_VARARG) {
            fl_proto_emit(p, IOP_VARARG, dst, 0, 0, ln);
            if (!keep_multi) fl_proto_emit(p, IOP_UNWRAP, dst, 0, 0, ln);
            return;
        }
        if (e->kind == EXPR_IDENT) {
            int li = this->find_local(this->cur, e->sval);
            if (li >= 0) {
                IcLocal *loc = &this->cur->locals[li];
                if (loc->box_slot >= 0) {
                    fl_proto_emit(p, IOP_GETBOX, dst, loc->box_slot, 0, ln);
                } else {
                    if (loc->reg != dst) fl_proto_emit(p, IOP_MOVE, dst, loc->reg, 0, ln);
                }
                return;
            }
            int u = this->resolve_upval(this->cur, e->sval, (bool *) 0);
            if (u >= 0) {
                fl_proto_emit(p, IOP_GETUPVAL, dst, u, 0, ln);
                return;
            }
            int k = this->str_const(e->sval, e->slen);
            fl_proto_emit(p, IOP_GETGLOBAL, dst, k, 0, ln);
            return;
        }
        if (e->kind == EXPR_UNARY) {
            int r1 = this->alloc_reg();
            this->emit_expr_to(e->left, r1, false);
            int iop = IOP_UNM;
            if (e->op == OP_NOT) iop = IOP_NOT;
            else if (e->op == OP_LEN) iop = IOP_LEN;
            else if (e->op == OP_BNOT) iop = IOP_BNOT;
            fl_proto_emit(p, iop, dst, r1, 0, ln);
            this->cur->reg_top = saved_top;
            return;
        }
        if (e->kind == EXPR_BINARY) {
            if (e->op == OP_AND) {
                this->emit_expr_to(e->left, dst, false);
                int jpc = fl_proto_emit(p, IOP_JMP_FALSE, dst, 0, 0, ln);
                this->emit_expr_to(e->right, dst, false);
                p->code[jpc].b = p->code_count;
                this->cur->reg_top = saved_top;
                return;
            }
            if (e->op == OP_OR) {
                this->emit_expr_to(e->left, dst, false);
                int jpc = fl_proto_emit(p, IOP_JMP_TRUE, dst, 0, 0, ln);
                this->emit_expr_to(e->right, dst, false);
                p->code[jpc].b = p->code_count;
                this->cur->reg_top = saved_top;
                return;
            }
            int r1 = this->alloc_reg();
            int r2 = this->alloc_reg();
            this->emit_expr_to(e->left, r1, false);
            this->emit_expr_to(e->right, r2, false);
            int iop = IOP_ADD;
            if (e->op == OP_SUB) iop = IOP_SUB;
            else if (e->op == OP_MUL) iop = IOP_MUL;
            else if (e->op == OP_DIV) iop = IOP_DIV;
            else if (e->op == OP_IDIV) iop = IOP_IDIV;
            else if (e->op == OP_MOD) iop = IOP_MOD;
            else if (e->op == OP_POW) iop = IOP_POW;
            else if (e->op == OP_BAND) iop = IOP_BAND;
            else if (e->op == OP_BOR) iop = IOP_BOR;
            else if (e->op == OP_BXOR) iop = IOP_BXOR;
            else if (e->op == OP_SHL) iop = IOP_SHL;
            else if (e->op == OP_SHR) iop = IOP_SHR;
            else if (e->op == OP_CONCAT) iop = IOP_CONCAT;
            else if (e->op == OP_EQ) iop = IOP_EQ;
            else if (e->op == OP_NE) iop = IOP_NE;
            else if (e->op == OP_LT) iop = IOP_LT;
            else if (e->op == OP_LE) iop = IOP_LE;
            else if (e->op == OP_GT) {
                fl_proto_emit(p, IOP_LT, dst, r2, r1, ln);
                this->cur->reg_top = saved_top;
                return;
            } else if (e->op == OP_GE) {
                fl_proto_emit(p, IOP_LE, dst, r2, r1, ln);
                this->cur->reg_top = saved_top;
                return;
            }
            fl_proto_emit(p, iop, dst, r1, r2, ln);
            this->cur->reg_top = saved_top;
            return;
        }
        if (e->kind == EXPR_INDEX) {
            int rt = this->alloc_reg();
            int rk = this->alloc_reg();
            this->emit_expr_to(e->left, rt, false);
            this->emit_expr_to(e->right, rk, false);
            fl_proto_emit(p, IOP_GETTABLE, dst, rt, rk, ln);
            this->cur->reg_top = saved_top;
            return;
        }
        if (e->kind == EXPR_FIELD) {
            int rt = this->alloc_reg();
            int rk = this->alloc_reg();
            this->emit_expr_to(e->left, rt, false);
            int k = this->str_const(e->sval, e->slen);
            fl_proto_emit(p, IOP_LOADK, rk, k, 0, ln);
            fl_proto_emit(p, IOP_GETTABLE, dst, rt, rk, ln);
            this->cur->reg_top = saved_top;
            return;
        }
        if (e->kind == EXPR_CALL) {
            int base = this->alloc_regs(1 + e->arg_count);
            this->emit_expr_to(e->left, base, false);
            bool last_multi = false;
            for (int i = 0; i < e->arg_count; ++i) {
                bool km = (i == e->arg_count - 1 && this->is_multi_expr(e->args[i]));
                if (km) last_multi = true;
                this->emit_expr_to(e->args[i], base + 1 + i, km);
            }
            fl_proto_emit(p, last_multi ? IOP_CALL_VAR : IOP_CALL, dst, base, e->arg_count, ln);
            if (!keep_multi) fl_proto_emit(p, IOP_UNWRAP, dst, 0, 0, ln);
            this->cur->reg_top = saved_top;
            return;
        }
        if (e->kind == EXPR_METHOD) {
            int base = this->alloc_regs(2 + e->arg_count);
            this->emit_expr_to(e->left, base + 1, false);
            int rk = this->alloc_reg();
            int k = this->str_const(e->sval, e->slen);
            fl_proto_emit(p, IOP_LOADK, rk, k, 0, ln);
            fl_proto_emit(p, IOP_GETTABLE, base, base + 1, rk, ln);
            bool last_multi = false;
            for (int i = 0; i < e->arg_count; ++i) {
                bool km = (i == e->arg_count - 1 && this->is_multi_expr(e->args[i]));
                if (km) last_multi = true;
                this->emit_expr_to(e->args[i], base + 2 + i, km);
            }
            fl_proto_emit(p, last_multi ? IOP_CALL_VAR : IOP_CALL, dst, base, e->arg_count + 1, ln);
            if (!keep_multi) fl_proto_emit(p, IOP_UNWRAP, dst, 0, 0, ln);
            this->cur->reg_top = saved_top;
            return;
        }
        if (e->kind == EXPR_TABLE) {
            int rt = this->alloc_reg();
            int ridx = this->alloc_reg();
            fl_proto_emit(p, IOP_NEWTABLE, rt, 0, 0, ln);
            int k1 = fl_proto_add_const(p, flcc_int(1));
            fl_proto_emit(p, IOP_LOADK, ridx, k1, 0, ln);
            for (int i = 0; i < e->field_count; ++i) {
                int ftop = this->cur->reg_top;
                if (e->fields[i].key) {
                    int rk = this->alloc_reg();
                    int rv = this->alloc_reg();
                    this->emit_expr_to(e->fields[i].key, rk, false);
                    this->emit_expr_to(e->fields[i].val, rv, false);
                    fl_proto_emit(p, IOP_SETTABLE, rt, rk, rv, ln);
                } else {
                    bool is_last = (i == e->field_count - 1);
                    bool km = is_last && this->is_multi_expr(e->fields[i].val);
                    int rv = this->alloc_reg();
                    this->emit_expr_to(e->fields[i].val, rv, km);
                    fl_proto_emit(p, km ? IOP_TABLE_APPEND_VAR : IOP_TABLE_APPEND, rt, ridx, rv, ln);
                }
                this->cur->reg_top = ftop;
            }
            if (rt != dst) fl_proto_emit(p, IOP_MOVE, dst, rt, 0, ln);
            this->cur->reg_top = saved_top;
            return;
        }
        if (e->kind == EXPR_FUNC) {
            InterpProto *child = this->compile_func_expr(e, "anonymous");
            if (child) {
                int pidx = fl_proto_add_child(p, child);
                fl_proto_emit(p, IOP_CLOSURE, dst, pidx, 0, ln);
            }
            this->cur->reg_top = saved_top;
            return;
        }
    }

    // Evaluate rhs_count expressions into want consecutive registers starting at base.
    void emit_rhs_expand(AstExpr **rhs, int rhs_count, int want, int base) {
        InterpProto *p = this->cur->proto;
        if (want <= 0) return;
        if (rhs_count <= 0) {
            fl_proto_emit(p, IOP_LOADNIL, base, want - 1, 0, 0);
            return;
        }
        for (int i = 0; i < rhs_count; ++i) {
            if (i == rhs_count - 1) {
                int rem = want - i;
                if (rem <= 0) {
                    int tmp = this->alloc_reg();
                    this->emit_expr_to(rhs[i], tmp, false);
                } else if (rem == 1) {
                    this->emit_expr_to(rhs[i], base + i, false);
                } else if (this->is_multi_expr(rhs[i])) {
                    int tmp = this->alloc_reg();
                    this->emit_expr_to(rhs[i], tmp, true);
                    fl_proto_emit(p, IOP_UNPACK, base + i, tmp, rem, rhs[i]->line);
                } else {
                    this->emit_expr_to(rhs[i], base + i, false);
                    if (rem > 1) {
                        fl_proto_emit(p, IOP_LOADNIL, base + i + 1, rem - 2, 0, 0);
                    }
                }
            } else if (i < want) {
                this->emit_expr_to(rhs[i], base + i, false);
            } else {
                // Extra RHS expression beyond want (must still evaluate for side effects)
                int tmp = this->alloc_reg();
                this->emit_expr_to(rhs[i], tmp, false);
            }
        }
        if (rhs_count < want && !this->is_multi_expr(rhs[rhs_count - 1])) {
            // Already nil-filled above
        }
    }

    void resolve_gotos(int min_goto_idx, int min_label_idx) {
        InterpProto *p = this->cur->proto;
        for (int g = min_goto_idx; g < this->cur->goto_count; ++g) {
            IcGoto *gt = &this->cur->gotos[g];
            int found = -1;
            for (int l = this->cur->label_count - 1; l >= min_label_idx; --l) {
                if (strcmp(this->cur->labels[l].name, gt->name) == 0 &&
                    this->cur->labels[l].scope_depth <= gt->scope_depth) {
                    found = l;
                    break;
                }
            }
            if (found < 0) {
                char msg[128];
                snprintf(msg, sizeof(msg), "no visible label '%s' for <goto>", gt->name);
                this->fail(msg);
                return;
            }
            IcLabel *lb = &this->cur->labels[found];
            p->code[gt->jmp_pc].a = lb->pc;
            if (gt->tbc_pc >= 0) {
                p->code[gt->tbc_pc].a = lb->tbc_depth;
            }
        }
    }

    void emit_stmt(AstStmt *st, AstBlock *parent_blk, int stmt_idx) {
        if (this->has_err || !st) return;
        InterpProto *p = this->cur->proto;
        int ln = st->line;

        if (st->kind == STMT_PACKAGE) {
            if (st->str) snprintf(this->pkg_name, sizeof(this->pkg_name), "%s", st->str);
            return;
        }
        if (st->kind == STMT_LOCAL) {
            int saved_top = this->cur->reg_top;
            int rhs_base = this->alloc_regs(st->name_count);
            this->emit_rhs_expand(st->rhs, st->rhs_count, st->name_count, rhs_base);

            AstBlock tail;
            tail.stmts = parent_blk ? (parent_blk->stmts + stmt_idx + 1) : (AstStmt **) 0;
            tail.count = parent_blk ? (parent_blk->count - (stmt_idx + 1)) : 0;
            tail.cap = tail.count;

            for (int i = 0; i < st->name_count; ++i) {
                bool is_c = (st->name_attrs && st->name_attrs[i] == 1);
                bool is_cl = (st->name_attrs && st->name_attrs[i] == 2);
                bool boxed = this->name_in_nested_func_block(&tail, st->names[i], false);
                int li = this->add_local(st->names[i], boxed, is_c, is_cl);
                IcLocal *loc = &this->cur->locals[li];
                if (boxed) {
                    fl_proto_emit(p, IOP_SETBOX, loc->box_slot, rhs_base + i, loc->is_top_const ? 1 : 0, ln);
                } else {
                    if (loc->reg != rhs_base + i) {
                        fl_proto_emit(p, IOP_MOVE, loc->reg, rhs_base + i, 0, ln);
                    }
                }
                if (is_cl) {
                    this->cur->tbc_depth++;
                    fl_proto_emit(p, IOP_TBC_MARK, boxed ? loc->box_slot : loc->reg, boxed ? 1 : 0, this->cur->tbc_depth, ln);
                }
            }
            // Keep allocated local registers alive (reg_top is now >= saved_top + non-boxed locals)
            // Note: rhs_base regs might sit below newly allocated local regs; that's fine, reg_top grows cleanly
            (void) saved_top;
            return;
        }
        if (st->kind == STMT_ASSIGN) {
            int saved_top = this->cur->reg_top;
            int n = st->lhs_count;
            int *lhs_kind = (int *) calloc((size_t) (n > 0 ? n : 1), sizeof(int));
            int *lhs_a = (int *) calloc((size_t) (n > 0 ? n : 1), sizeof(int));
            int *lhs_b = (int *) calloc((size_t) (n > 0 ? n : 1), sizeof(int));

            // 1. Evaluate LHS targets left-to-right BEFORE RHS
            for (int i = 0; i < n; ++i) {
                AstExpr *lh = st->lhs[i];
                if (lh->kind == EXPR_IDENT) {
                    int li = this->find_local(this->cur, lh->sval);
                    if (li >= 0) {
                        if (this->cur->locals[li].is_const || this->cur->locals[li].is_close) {
                            this->fail("attempt to assign to const variable");
                            break;
                        }
                        if (this->cur->locals[li].box_slot >= 0) {
                            lhs_kind[i] = 2; // box
                            lhs_a[i] = this->cur->locals[li].box_slot;
                            lhs_b[i] = this->cur->locals[li].is_top_const ? 1 : 0;
                        } else {
                            lhs_kind[i] = 1; // local reg
                            lhs_a[i] = this->cur->locals[li].reg;
                        }
                    } else {
                        bool u_const = false;
                        int u = this->resolve_upval(this->cur, lh->sval, &u_const);
                        if (u >= 0) {
                            if (u_const) {
                                this->fail("attempt to assign to const variable");
                                break;
                            }
                            lhs_kind[i] = 3; // upval
                            lhs_a[i] = u;
                        } else {
                            lhs_kind[i] = 4; // global
                            lhs_a[i] = this->str_const(lh->sval, lh->slen);
                        }
                    }
                } else if (lh->kind == EXPR_INDEX) {
                    int rt = this->alloc_reg();
                    int rk = this->alloc_reg();
                    this->emit_expr_to(lh->left, rt, false);
                    this->emit_expr_to(lh->right, rk, false);
                    lhs_kind[i] = 5;
                    lhs_a[i] = rt;
                    lhs_b[i] = rk;
                } else if (lh->kind == EXPR_FIELD) {
                    int rt = this->alloc_reg();
                    int rk = this->alloc_reg();
                    this->emit_expr_to(lh->left, rt, false);
                    int k = this->str_const(lh->sval, lh->slen);
                    fl_proto_emit(p, IOP_LOADK, rk, k, 0, ln);
                    lhs_kind[i] = 5;
                    lhs_a[i] = rt;
                    lhs_b[i] = rk;
                } else {
                    this->fail("invalid assignment target");
                    break;
                }
            }

            if (!this->has_err) {
                int rhs_base = this->alloc_regs(n);
                this->emit_rhs_expand(st->rhs, st->rhs_count, n, rhs_base);
                // Assign right-to-left (Lua 5.4 order for overlapping targets)
                for (int i = n - 1; i >= 0; --i) {
                    int rv = rhs_base + i;
                    if (lhs_kind[i] == 1) {
                        fl_proto_emit(p, IOP_MOVE, lhs_a[i], rv, 0, ln);
                    } else if (lhs_kind[i] == 2) {
                        fl_proto_emit(p, IOP_SETBOX, lhs_a[i], rv, lhs_b[i], ln);
                    } else if (lhs_kind[i] == 3) {
                        fl_proto_emit(p, IOP_SETUPVAL, lhs_a[i], rv, 0, ln);
                    } else if (lhs_kind[i] == 4) {
                        fl_proto_emit(p, IOP_SETGLOBAL, lhs_a[i], rv, 0, ln);
                    } else if (lhs_kind[i] == 5) {
                        fl_proto_emit(p, IOP_SETTABLE, lhs_a[i], lhs_b[i], rv, ln);
                    }
                }
            }
            free(lhs_kind);
            free(lhs_a);
            free(lhs_b);
            this->cur->reg_top = saved_top;
            return;
        }
        if (st->kind == STMT_EXPR) {
            int saved_top = this->cur->reg_top;
            int tmp = this->alloc_reg();
            this->emit_expr_to(st->expr, tmp, false);
            this->cur->reg_top = saved_top;
            return;
        }
        if (st->kind == STMT_DO) {
            this->emit_block(st->body, true);
            return;
        }
        if (st->kind == STMT_IF) {
            int end_jmps[64];
            int end_cnt = 0;
            for (int i = 0; i < st->branch_count; ++i) {
                int false_jmp = -1;
                if (st->branches[i].cond) {
                    int saved_top = this->cur->reg_top;
                    int rc = this->alloc_reg();
                    this->emit_expr_to(st->branches[i].cond, rc, false);
                    false_jmp = fl_proto_emit(p, IOP_JMP_FALSE, rc, 0, 0, st->branches[i].cond->line);
                    this->cur->reg_top = saved_top;
                }
                this->emit_block(st->branches[i].body, true);
                if (i < st->branch_count - 1 && end_cnt < 64) {
                    end_jmps[end_cnt++] = fl_proto_emit(p, IOP_JMP, 0, 0, 0, ln);
                }
                if (false_jmp >= 0) {
                    p->code[false_jmp].b = p->code_count;
                }
            }
            for (int i = 0; i < end_cnt; ++i) {
                p->code[end_jmps[i]].a = p->code_count;
            }
            return;
        }
        if (st->kind == STMT_WHILE) {
            int loop_start = p->code_count;
            int saved_top = this->cur->reg_top;
            int rc = this->alloc_reg();
            this->emit_expr_to(st->expr, rc, false);
            int exit_jmp = fl_proto_emit(p, IOP_JMP_FALSE, rc, 0, 0, ln);
            this->cur->reg_top = saved_top;

            IcLoop *lp = &this->cur->loops[this->cur->loop_depth++];
            lp->break_count = 0;
            lp->cont_count = 0;
            lp->scope_depth = this->cur->scope_depth;
            lp->tbc_depth = this->cur->tbc_depth;

            this->emit_block(st->body, true);

            for (int i = 0; i < lp->cont_count; ++i) {
                p->code[lp->cont_jmps[i]].a = loop_start;
            }
            fl_proto_emit(p, IOP_JMP, loop_start, 0, 0, ln);
            p->code[exit_jmp].b = p->code_count;
            for (int i = 0; i < lp->break_count; ++i) {
                p->code[lp->break_jmps[i]].a = p->code_count;
            }
            this->cur->loop_depth--;
            return;
        }
        if (st->kind == STMT_REPEAT) {
            int loop_start = p->code_count;
            IcLoop *lp = &this->cur->loops[this->cur->loop_depth++];
            lp->break_count = 0;
            lp->cont_count = 0;
            lp->scope_depth = this->cur->scope_depth;
            lp->tbc_depth = this->cur->tbc_depth;

            int saved_locals = this->cur->local_count;
            int saved_reg = this->cur->reg_top;
            int saved_tbc = this->cur->tbc_depth;
            this->cur->scope_depth++;

            if (st->body) {
                for (int i = 0; i < st->body->count; ++i) {
                    this->emit_stmt(st->body->stmts[i], st->body, i);
                }
            }

            // continue jumps here (before until condition)
            int cond_pc = p->code_count;
            for (int i = 0; i < lp->cont_count; ++i) {
                p->code[lp->cont_jmps[i]].a = cond_pc;
            }

            // Evaluate until condition INSIDE body scope!
            int rc = this->alloc_reg();
            this->emit_expr_to(st->expr, rc, false);

            // Close any <close> locals declared inside repeat body
            if (this->cur->tbc_depth > saved_tbc) {
                fl_proto_emit(p, IOP_TBC_CLOSE, saved_tbc, 0, 0, ln);
            }
            fl_proto_emit(p, IOP_JMP_FALSE, rc, loop_start, 0, ln);

            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
            this->cur->reg_top = saved_reg;
            this->cur->tbc_depth = saved_tbc;

            for (int i = 0; i < lp->break_count; ++i) {
                p->code[lp->break_jmps[i]].a = p->code_count;
            }
            this->cur->loop_depth--;
            return;
        }
        if (st->kind == STMT_FOR_NUM) {
            int saved_top = this->cur->reg_top;
            // 4 internal slots: [base]=init/cur, [base+1]=limit, [base+2]=step, [base+3]=is_int_flag/count
            int base = this->alloc_regs(4);
            this->emit_expr_to(st->start_expr, base, false);
            this->emit_expr_to(st->stop_expr, base + 1, false);
            if (st->step_expr) {
                this->emit_expr_to(st->step_expr, base + 2, false);
            } else {
                int k1 = fl_proto_add_const(p, flcc_int(1));
                fl_proto_emit(p, IOP_LOADK, base + 2, k1, 0, ln);
            }
            int prep_pc = fl_proto_emit(p, IOP_FORPREP, base, 0, 0, ln);
            int body_start = p->code_count;

            IcLoop *lp = &this->cur->loops[this->cur->loop_depth++];
            lp->break_count = 0;
            lp->cont_count = 0;
            lp->scope_depth = this->cur->scope_depth;
            lp->tbc_depth = this->cur->tbc_depth;

            int saved_locals = this->cur->local_count;
            int saved_tbc = this->cur->tbc_depth;
            this->cur->scope_depth++;

            bool boxed = this->name_in_nested_func_block(st->body, st->str, false);
            int li = this->add_local(st->str, boxed, false, false);
            if (boxed) {
                fl_proto_emit(p, IOP_SETBOX, this->cur->locals[li].box_slot, base, 0, ln);
            } else {
                fl_proto_emit(p, IOP_MOVE, this->cur->locals[li].reg, base, 0, ln);
            }

            if (st->body) {
                for (int i = 0; i < st->body->count; ++i) {
                    this->emit_stmt(st->body->stmts[i], st->body, i);
                }
            }

            int cont_pc = p->code_count;
            for (int i = 0; i < lp->cont_count; ++i) {
                p->code[lp->cont_jmps[i]].a = cont_pc;
            }
            if (this->cur->tbc_depth > saved_tbc) {
                fl_proto_emit(p, IOP_TBC_CLOSE, saved_tbc, 0, 0, ln);
            }
            fl_proto_emit(p, IOP_FORLOOP, base, body_start, 0, ln);

            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
            this->cur->tbc_depth = saved_tbc;

            int exit_pc = p->code_count;
            p->code[prep_pc].b = exit_pc;
            for (int i = 0; i < lp->break_count; ++i) {
                p->code[lp->break_jmps[i]].a = exit_pc;
            }
            this->cur->loop_depth--;
            this->cur->reg_top = saved_top;
            return;
        }
        if (st->kind == STMT_FOR_GEN) {
            int saved_top = this->cur->reg_top;
            int saved_tbc = this->cur->tbc_depth;
            // 4 internal slots: [base]=iter, [base+1]=state, [base+2]=ctrl, [base+3]=closing
            int base = this->alloc_regs(4);
            this->emit_rhs_expand(st->rhs, st->rhs_count, 4, base);
            // Mark closing variable as TBC
            this->cur->tbc_depth++;
            int gen_tbc = this->cur->tbc_depth;
            fl_proto_emit(p, IOP_TBC_MARK, base + 3, 0, gen_tbc, ln);

            int loop_start = p->code_count;
            int call_base = this->alloc_regs(3);
            fl_proto_emit(p, IOP_MOVE, call_base, base, 0, ln);
            fl_proto_emit(p, IOP_MOVE, call_base + 1, base + 1, 0, ln);
            fl_proto_emit(p, IOP_MOVE, call_base + 2, base + 2, 0, ln);
            int rret = this->alloc_reg();
            fl_proto_emit(p, IOP_CALL, rret, call_base, 2, ln);

            int vals_base = this->alloc_regs(st->name_count);
            fl_proto_emit(p, IOP_UNPACK, vals_base, rret, st->name_count, ln);

            // Check if vals_base[0] == nil -> break
            int rnil = this->alloc_reg();
            int rcmp = this->alloc_reg();
            fl_proto_emit(p, IOP_LOADNIL, rnil, 0, 0, ln);
            fl_proto_emit(p, IOP_EQ, rcmp, vals_base, rnil, ln);
            int exit_jmp = fl_proto_emit(p, IOP_JMP_TRUE, rcmp, 0, 0, ln);

            // Update control variable
            fl_proto_emit(p, IOP_MOVE, base + 2, vals_base, 0, ln);

            IcLoop *lp = &this->cur->loops[this->cur->loop_depth++];
            lp->break_count = 0;
            lp->cont_count = 0;
            lp->scope_depth = this->cur->scope_depth;
            lp->tbc_depth = gen_tbc;

            int saved_locals = this->cur->local_count;
            int saved_body_reg = this->cur->reg_top;
            this->cur->scope_depth++;

            for (int i = 0; i < st->name_count; ++i) {
                bool boxed = this->name_in_nested_func_block(st->body, st->names[i], false);
                int li = this->add_local(st->names[i], boxed, false, false);
                if (boxed) {
                    fl_proto_emit(p, IOP_SETBOX, this->cur->locals[li].box_slot, vals_base + i, 0, ln);
                } else {
                    fl_proto_emit(p, IOP_MOVE, this->cur->locals[li].reg, vals_base + i, 0, ln);
                }
            }

            if (st->body) {
                for (int i = 0; i < st->body->count; ++i) {
                    this->emit_stmt(st->body->stmts[i], st->body, i);
                }
            }

            int cont_pc = p->code_count;
            for (int i = 0; i < lp->cont_count; ++i) {
                p->code[lp->cont_jmps[i]].a = cont_pc;
            }
            if (this->cur->tbc_depth > gen_tbc) {
                fl_proto_emit(p, IOP_TBC_CLOSE, gen_tbc, 0, 0, ln);
            }
            fl_proto_emit(p, IOP_JMP, loop_start, 0, 0, ln);

            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
            this->cur->reg_top = saved_body_reg;
            this->cur->tbc_depth = gen_tbc;

            int exit_pc = p->code_count;
            p->code[exit_jmp].b = exit_pc;
            for (int i = 0; i < lp->break_count; ++i) {
                p->code[lp->break_jmps[i]].a = exit_pc;
            }
            this->cur->loop_depth--;

            // Close the generic-for closing variable
            fl_proto_emit(p, IOP_TBC_CLOSE, saved_tbc, 0, 0, ln);
            this->cur->tbc_depth = saved_tbc;
            this->cur->reg_top = saved_top;
            return;
        }
        if (st->kind == STMT_BREAK) {
            if (this->cur->loop_depth <= 0) {
                this->fail("<break> not inside a loop");
                return;
            }
            IcLoop *lp = &this->cur->loops[this->cur->loop_depth - 1];
            if (this->cur->tbc_depth > lp->tbc_depth) {
                fl_proto_emit(p, IOP_TBC_CLOSE, lp->tbc_depth, 0, 0, ln);
            }
            if (lp->break_count < 64) {
                lp->break_jmps[lp->break_count++] = fl_proto_emit(p, IOP_JMP, 0, 0, 0, ln);
            }
            return;
        }
        if (st->kind == STMT_CONTINUE) {
            if (this->cur->loop_depth <= 0) {
                this->fail("<continue> not inside a loop");
                return;
            }
            IcLoop *lp = &this->cur->loops[this->cur->loop_depth - 1];
            if (this->cur->tbc_depth > lp->tbc_depth) {
                fl_proto_emit(p, IOP_TBC_CLOSE, lp->tbc_depth, 0, 0, ln);
            }
            if (lp->cont_count < 64) {
                lp->cont_jmps[lp->cont_count++] = fl_proto_emit(p, IOP_JMP, 0, 0, 0, ln);
            }
            return;
        }
        if (st->kind == STMT_LABEL) {
            if (this->cur->label_count < 128) {
                IcLabel *lb = &this->cur->labels[this->cur->label_count++];
                snprintf(lb->name, sizeof(lb->name), "%s", st->str);
                lb->pc = p->code_count;
                lb->scope_depth = this->cur->scope_depth;
                lb->tbc_depth = this->cur->tbc_depth;
            }
            return;
        }
        if (st->kind == STMT_GOTO) {
            if (this->cur->goto_count < 128) {
                IcGoto *gt = &this->cur->gotos[this->cur->goto_count++];
                snprintf(gt->name, sizeof(gt->name), "%s", st->str);
                gt->tbc_pc = fl_proto_emit(p, IOP_TBC_CLOSE, this->cur->tbc_depth, 0, 0, ln);
                gt->jmp_pc = fl_proto_emit(p, IOP_JMP, 0, 0, 0, ln);
                gt->scope_depth = this->cur->scope_depth;
                gt->tbc_depth = this->cur->tbc_depth;
            }
            return;
        }
        if (st->kind == STMT_RETURN) {
            int saved_top = this->cur->reg_top;
            if (st->rhs_count == 0) {
                fl_proto_emit(p, IOP_RETURN, 0, 0, 0, ln);
            } else if (st->rhs_count == 1) {
                int r = this->alloc_reg();
                this->emit_expr_to(st->rhs[0], r, true);
                fl_proto_emit(p, IOP_RETURN, r, 1, 0, ln);
            } else {
                int base = this->alloc_regs(st->rhs_count);
                bool last_multi = false;
                for (int i = 0; i < st->rhs_count; ++i) {
                    bool km = (i == st->rhs_count - 1 && this->is_multi_expr(st->rhs[i]));
                    if (km) last_multi = true;
                    this->emit_expr_to(st->rhs[i], base + i, km);
                }
                int rpack = this->alloc_reg();
                fl_proto_emit(p, last_multi ? IOP_PACK_MULTI_VAR : IOP_PACK_MULTI, rpack, base, st->rhs_count, ln);
                fl_proto_emit(p, IOP_RETURN, rpack, 1, 0, ln);
            }
            this->cur->reg_top = saved_top;
            return;
        }
        if (st->kind == STMT_FUNC) {
            if (st->is_local) {
                AstBlock tail;
                tail.stmts = parent_blk ? (parent_blk->stmts + stmt_idx + 1) : (AstStmt **) 0;
                tail.count = parent_blk ? (parent_blk->count - (stmt_idx + 1)) : 0;
                tail.cap = tail.count;
                bool boxed = this->name_in_nested_func_expr(st->func_expr, st->str, false) ||
                             this->name_in_nested_func_block(&tail, st->str, false);
                int li = this->add_local(st->str, boxed, false, false);
                int saved_top = this->cur->reg_top;
                int rf = this->alloc_reg();
                this->emit_expr_to(st->func_expr, rf, false);
                if (boxed) {
                    fl_proto_emit(p, IOP_SETBOX, this->cur->locals[li].box_slot, rf, this->cur->locals[li].is_top_const ? 1 : 0, ln);
                } else {
                    fl_proto_emit(p, IOP_MOVE, this->cur->locals[li].reg, rf, 0, ln);
                }
                this->cur->reg_top = saved_top;
            } else {
                int saved_top = this->cur->reg_top;
                int rf = this->alloc_reg();
                this->emit_expr_to(st->func_expr, rf, false);
                AstExpr *tgt = st->func_target;
                if (tgt && tgt->kind == EXPR_IDENT) {
                    int li = this->find_local(this->cur, tgt->sval);
                    if (li >= 0) {
                        if (this->cur->locals[li].box_slot >= 0) {
                            fl_proto_emit(p, IOP_SETBOX, this->cur->locals[li].box_slot, rf, this->cur->locals[li].is_top_const ? 1 : 0, ln);
                        } else {
                            fl_proto_emit(p, IOP_MOVE, this->cur->locals[li].reg, rf, 0, ln);
                        }
                    } else {
                        int u = this->resolve_upval(this->cur, tgt->sval, (bool *) 0);
                        if (u >= 0) {
                            fl_proto_emit(p, IOP_SETUPVAL, u, rf, 0, ln);
                        } else if (this->cur->is_top_level && this->pkg_name[0] != 0) {
                            int k = this->str_const(tgt->sval, tgt->slen);
                            fl_proto_emit(p, IOP_SETPKGFUNC, k, rf, 0, ln);
                        } else {
                            int k = this->str_const(tgt->sval, tgt->slen);
                            fl_proto_emit(p, IOP_SETGLOBAL, k, rf, 0, ln);
                        }
                    }
                } else if (tgt && tgt->kind == EXPR_FIELD) {
                    int rt = this->alloc_reg();
                    int rk = this->alloc_reg();
                    this->emit_expr_to(tgt->left, rt, false);
                    int k = this->str_const(tgt->sval, tgt->slen);
                    fl_proto_emit(p, IOP_LOADK, rk, k, 0, ln);
                    fl_proto_emit(p, IOP_SETTABLE, rt, rk, rf, ln);
                } else if (tgt && tgt->kind == EXPR_INDEX) {
                    int rt = this->alloc_reg();
                    int rk = this->alloc_reg();
                    this->emit_expr_to(tgt->left, rt, false);
                    this->emit_expr_to(tgt->right, rk, false);
                    fl_proto_emit(p, IOP_SETTABLE, rt, rk, rf, ln);
                }
                this->cur->reg_top = saved_top;
            }
            return;
        }
    }

    void emit_block(AstBlock *blk, bool new_scope) {
        if (!blk) return;
        int saved_locals = this->cur->local_count;
        int saved_reg = this->cur->reg_top;
        int saved_tbc = this->cur->tbc_depth;
        if (new_scope) this->cur->scope_depth++;

        for (int i = 0; i < blk->count; ++i) {
            this->emit_stmt(blk->stmts[i], blk, i);
            if (this->has_err) break;
        }

        if (new_scope) {
            if (this->cur->tbc_depth > saved_tbc) {
                fl_proto_emit(this->cur->proto, IOP_TBC_CLOSE, saved_tbc, 0, 0, 0);
            }
            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
            this->cur->reg_top = saved_reg;
            this->cur->tbc_depth = saved_tbc;
        }
    }

    InterpProto *compile_func_expr(AstExpr *fn, const char *name) {
        InterpProto *p = fl_interp_proto_new(this->s, name, this->pkg_name);
        p->param_count = fn->param_count;
        p->is_vararg = fn->is_vararg;

        IcFuncCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.parent = this->cur;
        ctx.proto = p;
        ctx.is_top_level = false;
        this->cur = &ctx;

        // Allocate parameter registers 0..param_count-1 first
        for (int i = 0; i < fn->param_count; ++i) {
            this->alloc_reg();
        }
        // Bind parameters (box if captured by nested closure)
        for (int i = 0; i < fn->param_count; ++i) {
            bool boxed = this->name_in_nested_func_block(fn->body, fn->params[i], false);
            int idx = ctx.local_count++;
            IcLocal *loc = &ctx.locals[idx];
            loc->name = fn->params[i];
            loc->scope_depth = 0;
            loc->is_const = false;
            loc->is_close = false;
            loc->is_top_const = false;
            if (boxed) {
                loc->reg = -1;
                loc->box_slot = this->alloc_box();
                fl_proto_emit(p, IOP_BOX_NEW, loc->box_slot, 0, 0, fn->line);
                fl_proto_emit(p, IOP_SETBOX, loc->box_slot, i, 0, fn->line);
            } else {
                loc->reg = i;
                loc->box_slot = -1;
            }
        }

        this->emit_block(fn->body, false);
        if (!this->has_err) {
            this->resolve_gotos(0, 0);
        }
        fl_proto_emit(p, IOP_RETURN, 0, 0, 0, fn->line);

        this->cur = ctx.parent;
        return this->has_err ? (InterpProto *) 0 : p;
    }

    InterpProto *compile_top_block(AstBlock *root, const char *chunk_name) {
        int n = root ? root->count : 0;
        // Pass 0: pick up package declaration first
        for (int i = 0; i < n; ++i) {
            AstStmt *st = root->stmts[i];
            if (st->kind == STMT_PACKAGE && st->str) {
                snprintf(this->pkg_name, sizeof(this->pkg_name), "%s", st->str);
            }
        }

        InterpProto *p = fl_interp_proto_new(this->s, chunk_name ? chunk_name : "=(chunk)", this->pkg_name);
        p->param_count = 0;
        p->is_vararg = true;

        IcFuncCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.parent = (IcFuncCtx *) 0;
        ctx.proto = p;
        ctx.is_top_level = true;
        this->cur = &ctx;

        int *pre_local_func_li = (int *) malloc((size_t) (n > 0 ? n : 1) * sizeof(int));
        bool *hoisted_global_fn = (bool *) calloc((size_t) (n > 0 ? n : 1), sizeof(bool));
        for (int i = 0; i < n; ++i) pre_local_func_li[i] = -1;

        // Pass 1: Pre-declare top-level local functions for same-file mutual recursion
        for (int i = 0; i < n; ++i) {
            AstStmt *st = root->stmts[i];
            if (st->kind == STMT_FUNC && st->is_local && st->str) {
                bool earlier_def = false;
                for (int j = 0; j < i; ++j) {
                    if (this->top_stmt_defines_local(root->stmts[j], st->str)) { earlier_def = true; break; }
                }
                if (!earlier_def) {
                    pre_local_func_li[i] = this->add_local(st->str, true, false, false);
                }
            }
        }

        // Pass 2: Identify top-level global functions referenced by an earlier top-level statement
        bool any_hoisted = false;
        for (int i = 0; i < n; ++i) {
            AstStmt *st = root->stmts[i];
            if (st->kind == STMT_FUNC && !st->is_local && st->func_target &&
                st->func_target->kind == EXPR_IDENT && st->func_target->sval) {
                AstBlock prefix;
                prefix.stmts = root->stmts;
                prefix.count = i;
                prefix.cap = i;
                if (this->name_in_nested_func_block(&prefix, st->func_target->sval, true)) {
                    hoisted_global_fn[i] = true;
                    any_hoisted = true;
                }
            }
        }

        // Pass 3: Pre-declare preceding STMT_LOCAL vars captured by hoisted global functions
        int *pre_local_stmt_idx = (int *) 0;
        int *pre_local_var_idx = (int *) 0;
        int *pre_local_li = (int *) 0;
        int pre_local_count = 0;
        int pre_local_cap = 0;

        if (any_hoisted) {
            for (int i = 0; i < n; ++i) {
                AstStmt *st = root->stmts[i];
                if (st->kind != STMT_LOCAL) continue;
                for (int k = 0; k < st->name_count; ++k) {
                    const char *vname = st->names[k];
                    if (!vname) continue;
                    if (this->name_in_expr_list(st->rhs, st->rhs_count, vname)) continue;
                    bool earlier_def = false;
                    for (int j = 0; j < i; ++j) {
                        if (this->top_stmt_defines_local(root->stmts[j], vname)) { earlier_def = true; break; }
                    }
                    if (earlier_def) continue;
                    bool captured_by_hoisted = false;
                    for (int f = i + 1; f < n; ++f) {
                        if (hoisted_global_fn[f] && this->name_in_nested_func_expr(root->stmts[f]->func_expr, vname, false)) {
                            captured_by_hoisted = true;
                            break;
                        }
                    }
                    if (captured_by_hoisted) {
                        bool is_c = (st->name_attrs && st->name_attrs[k] == 1);
                        bool is_cl = (st->name_attrs && st->name_attrs[k] == 2);
                        int li = this->add_local(vname, true, is_c, is_cl);
                        if (pre_local_count >= pre_local_cap) {
                            pre_local_cap = pre_local_cap ? pre_local_cap * 2 : 8;
                            pre_local_stmt_idx = (int *) realloc(pre_local_stmt_idx, (size_t) pre_local_cap * sizeof(int));
                            pre_local_var_idx = (int *) realloc(pre_local_var_idx, (size_t) pre_local_cap * sizeof(int));
                            pre_local_li = (int *) realloc(pre_local_li, (size_t) pre_local_cap * sizeof(int));
                        }
                        pre_local_stmt_idx[pre_local_count] = i;
                        pre_local_var_idx[pre_local_count] = k;
                        pre_local_li[pre_local_count] = li;
                        pre_local_count++;
                    }
                }
            }

            // Emit hoisted global functions now
            for (int i = 0; i < n; ++i) {
                if (!hoisted_global_fn[i]) continue;
                AstStmt *st = root->stmts[i];
                int saved_top = this->cur->reg_top;
                int rf = this->alloc_reg();
                this->emit_expr_to(st->func_expr, rf, false);
                int k = this->str_const(st->func_target->sval, st->func_target->slen);
                if (this->pkg_name[0] != 0) {
                    fl_proto_emit(p, IOP_SETPKGFUNC, k, rf, 0, st->line);
                } else {
                    fl_proto_emit(p, IOP_SETGLOBAL, k, rf, 0, st->line);
                }
                this->cur->reg_top = saved_top;
            }
        }

        // Pass 4: Emit all top-level statements in order
        for (int i = 0; i < n; ++i) {
            if (this->has_err) break;
            AstStmt *st = root->stmts[i];
            if (hoisted_global_fn[i]) continue;
            if (st->kind == STMT_FUNC && st->is_local && pre_local_func_li[i] >= 0) {
                int saved_top = this->cur->reg_top;
                int rf = this->alloc_reg();
                this->emit_expr_to(st->func_expr, rf, false);
                fl_proto_emit(p, IOP_SETBOX, this->cur->locals[pre_local_func_li[i]].box_slot, rf, 1, st->line);
                this->cur->reg_top = saved_top;
                continue;
            }
            if (st->kind == STMT_LOCAL && pre_local_count > 0) {
                bool any_pre = false;
                for (int q = 0; q < pre_local_count; ++q) {
                    if (pre_local_stmt_idx[q] == i) { any_pre = true; break; }
                }
                if (any_pre) {
                    int rhs_base = this->alloc_regs(st->name_count);
                    this->emit_rhs_expand(st->rhs, st->rhs_count, st->name_count, rhs_base);
                    AstBlock tail;
                    tail.stmts = root->stmts + i + 1;
                    tail.count = root->count - (i + 1);
                    tail.cap = tail.count;
                    for (int k = 0; k < st->name_count; ++k) {
                        int found_li = -1;
                        for (int q = 0; q < pre_local_count; ++q) {
                            if (pre_local_stmt_idx[q] == i && pre_local_var_idx[q] == k) { found_li = pre_local_li[q]; break; }
                        }
                        if (found_li >= 0) {
                            fl_proto_emit(p, IOP_SETBOX, this->cur->locals[found_li].box_slot, rhs_base + k, 1, st->line);
                        } else {
                            bool is_c = (st->name_attrs && st->name_attrs[k] == 1);
                            bool is_cl = (st->name_attrs && st->name_attrs[k] == 2);
                            bool boxed = this->name_in_nested_func_block(&tail, st->names[k], false);
                            int li = this->add_local(st->names[k], boxed, is_c, is_cl);
                            IcLocal *loc = &this->cur->locals[li];
                            if (boxed) {
                                fl_proto_emit(p, IOP_SETBOX, loc->box_slot, rhs_base + k, 1, st->line);
                            } else if (loc->reg != rhs_base + k) {
                                fl_proto_emit(p, IOP_MOVE, loc->reg, rhs_base + k, 0, st->line);
                            }
                            if (is_cl) {
                                this->cur->tbc_depth++;
                                fl_proto_emit(p, IOP_TBC_MARK, boxed ? loc->box_slot : loc->reg, boxed ? 1 : 0, this->cur->tbc_depth, st->line);
                            }
                        }
                    }
                    continue;
                }
            }
            this->emit_stmt(st, root, i);
        }

        if (!this->has_err) {
            this->resolve_gotos(0, 0);
        }
        fl_proto_emit(p, IOP_RETURN, 0, 0, 0, 0);

        free(pre_local_func_li);
        free(hoisted_global_fn);
        if (pre_local_stmt_idx) free(pre_local_stmt_idx);
        if (pre_local_var_idx) free(pre_local_var_idx);
        if (pre_local_li) free(pre_local_li);

        this->cur = (IcFuncCtx *) 0;
        return this->has_err ? (InterpProto *) 0 : p;
    }
};

// ============================================================
// Runtime VM Helpers (Lua 5.4 exact semantics)
// ============================================================

static bool fl_interp_str_to_num(CVar v, CVar *out) {
    if (v.type_ != VAR_STRING || !cvar_s(v)) return false;
    VarString *vs = cvar_s(v);
    const char *p = vs->data_;
    int len = vs->size_;
    int i = 0;
    while (i < len && (p[i] == ' ' || p[i] == '\t' || p[i] == '\n' || p[i] == '\r' || p[i] == '\f' || p[i] == '\v')) i++;
    if (i >= len) return false;
    int end_trim = len;
    while (end_trim > i && (p[end_trim - 1] == ' ' || p[end_trim - 1] == '\t' || p[end_trim - 1] == '\n' || p[end_trim - 1] == '\r' || p[end_trim - 1] == '\f' || p[end_trim - 1] == '\v')) end_trim--;
    int slen = end_trim - i;
    char tmp[128];
    if (slen <= 0 || slen >= (int) sizeof(tmp)) return false;
    memcpy(tmp, p + i, (size_t) slen);
    tmp[slen] = 0;

    // Try integer first (decimal or hex without dot/p)
    bool has_float_ch = false;
    bool is_hex = (slen >= 2 && tmp[0] == '0' && (tmp[1] == 'x' || tmp[1] == 'X')) ||
                  (slen >= 3 && (tmp[0] == '+' || tmp[0] == '-') && tmp[1] == '0' && (tmp[2] == 'x' || tmp[2] == 'X'));
    for (int k = 0; k < slen; ++k) {
        if (tmp[k] == '.' || (!is_hex && (tmp[k] == 'e' || tmp[k] == 'E')) || (is_hex && (tmp[k] == 'p' || tmp[k] == 'P'))) {
            has_float_ch = true;
            break;
        }
    }
    if (!has_float_ch) {
        char *ep = (char *) 0;
        long long iv = strtoll(tmp, &ep, is_hex ? 16 : 10);
        if (ep == tmp + slen) {
            *out = flcc_int((int64_t) iv);
            return true;
        }
    }
    char *ep = (char *) 0;
    double dv = strtod(tmp, &ep);
    if (ep == tmp + slen) {
        *out = flcc_float(dv);
        return true;
    }
    return false;
}

static bool fl_interp_to_int(CVar v, int64_t *out) {
    if (v.type_ == VAR_INT) { *out = cvar_i(v); return true; }
    if (v.type_ == VAR_FLOAT) {
        double d = cvar_f(v);
        if (d != d) return false;
        double f = floor(d);
        if (f != d) return false;
        if (d < -9223372036854775808.0 || d >= 9223372036854775808.0) return false;
        *out = (int64_t) d;
        return true;
    }
    if (v.type_ == VAR_STRING) {
        CVar num = flcc_nil();
        if (fl_interp_str_to_num(v, &num)) return fl_interp_to_int(num, out);
    }
    return false;
}

static bool fl_interp_to_num(CVar v, double *out) {
    if (v.type_ == VAR_INT) { *out = (double) cvar_i(v); return true; }
    if (v.type_ == VAR_FLOAT) { *out = cvar_f(v); return true; }
    if (v.type_ == VAR_STRING) {
        CVar num = flcc_nil();
        if (fl_interp_str_to_num(v, &num)) {
            *out = num.type_ == VAR_INT ? (double) cvar_i(num) : cvar_f(num);
            return true;
        }
    }
    return false;
}

static CVar fl_interp_arith(FakeluaState *s, int iop, CVar a, CVar b) {
    CVar na = a;
    CVar nb = b;
    if (na.type_ == VAR_STRING) { CVar t = flcc_nil(); if (fl_interp_str_to_num(na, &t)) na = t; }
    if (nb.type_ == VAR_STRING) { CVar t = flcc_nil(); if (fl_interp_str_to_num(nb, &t)) nb = t; }

    if (iop == IOP_ADD) {
        if (na.type_ == VAR_INT && nb.type_ == VAR_INT) return flcc_int((int64_t) ((uint64_t) cvar_i(na) + (uint64_t) cvar_i(nb)));
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            double da = na.type_ == VAR_INT ? (double) cvar_i(na) : cvar_f(na);
            double db = nb.type_ == VAR_INT ? (double) cvar_i(nb) : cvar_f(nb);
            return flcc_float(da + db);
        }
        return FakeluaMetaArith((State *) s, FL_META_ADD, a, b);
    }
    if (iop == IOP_SUB) {
        if (na.type_ == VAR_INT && nb.type_ == VAR_INT) return flcc_int((int64_t) ((uint64_t) cvar_i(na) - (uint64_t) cvar_i(nb)));
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            double da = na.type_ == VAR_INT ? (double) cvar_i(na) : cvar_f(na);
            double db = nb.type_ == VAR_INT ? (double) cvar_i(nb) : cvar_f(nb);
            return flcc_float(da - db);
        }
        return FakeluaMetaArith((State *) s, FL_META_SUB, a, b);
    }
    if (iop == IOP_MUL) {
        if (na.type_ == VAR_INT && nb.type_ == VAR_INT) return flcc_int((int64_t) ((uint64_t) cvar_i(na) * (uint64_t) cvar_i(nb)));
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            double da = na.type_ == VAR_INT ? (double) cvar_i(na) : cvar_f(na);
            double db = nb.type_ == VAR_INT ? (double) cvar_i(nb) : cvar_f(nb);
            return flcc_float(da * db);
        }
        return FakeluaMetaArith((State *) s, FL_META_MUL, a, b);
    }
    if (iop == IOP_DIV) {
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            double da = na.type_ == VAR_INT ? (double) cvar_i(na) : cvar_f(na);
            double db = nb.type_ == VAR_INT ? (double) cvar_i(nb) : cvar_f(nb);
            return flcc_float(da / db);
        }
        return FakeluaMetaArith((State *) s, FL_META_DIV, a, b);
    }
    if (iop == IOP_IDIV) {
        if (na.type_ == VAR_INT && nb.type_ == VAR_INT) {
            int64_t ia = cvar_i(na);
            int64_t ib = cvar_i(nb);
            if (ib == 0) FakeluaThrowError((State *) s, "attempt to divide by zero");
            if (ib == -1) return flcc_int((int64_t) (0ULL - (uint64_t) ia));
            int64_t q = ia / ib;
            int64_t r = ia % ib;
            if (r != 0 && ((ia < 0) != (ib < 0))) q--;
            return flcc_int(q);
        }
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            double da = na.type_ == VAR_INT ? (double) cvar_i(na) : cvar_f(na);
            double db = nb.type_ == VAR_INT ? (double) cvar_i(nb) : cvar_f(nb);
            return flcc_float(floor(da / db));
        }
        return FakeluaMetaArith((State *) s, FL_META_IDIV, a, b);
    }
    if (iop == IOP_MOD) {
        if (na.type_ == VAR_INT && nb.type_ == VAR_INT) {
            int64_t ia = cvar_i(na);
            int64_t ib = cvar_i(nb);
            if (ib == 0) FakeluaThrowError((State *) s, "attempt to perform 'n%0'");
            if (ib == -1) return flcc_int(0);
            int64_t r = ia % ib;
            if (r != 0 && ((ia < 0) != (ib < 0))) r += ib;
            return flcc_int(r);
        }
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            double da = na.type_ == VAR_INT ? (double) cvar_i(na) : cvar_f(na);
            double db = nb.type_ == VAR_INT ? (double) cvar_i(nb) : cvar_f(nb);
            double r = fmod(da, db);
            if (r != 0.0 && ((da < 0.0) != (db < 0.0))) r += db;
            return flcc_float(r);
        }
        return FakeluaMetaArith((State *) s, FL_META_MOD, a, b);
    }
    if (iop == IOP_POW) {
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            double da = na.type_ == VAR_INT ? (double) cvar_i(na) : cvar_f(na);
            double db = nb.type_ == VAR_INT ? (double) cvar_i(nb) : cvar_f(nb);
            return flcc_float(pow(da, db));
        }
        return FakeluaMetaArith((State *) s, FL_META_POW, a, b);
    }
    // Bitwise
    int64_t ia = 0;
    int64_t ib = 0;
    if (fl_interp_to_int(a, &ia) && fl_interp_to_int(b, &ib)) {
        if (iop == IOP_BAND) return flcc_int((int64_t) ((uint64_t) ia & (uint64_t) ib));
        if (iop == IOP_BOR) return flcc_int((int64_t) ((uint64_t) ia | (uint64_t) ib));
        if (iop == IOP_BXOR) return flcc_int((int64_t) ((uint64_t) ia ^ (uint64_t) ib));
        if (iop == IOP_SHL) {
            if (ib < 0) {
                int64_t sh = (ib == (-9223372036854775807LL - 1LL)) ? 64 : -ib;
                if (sh >= 64) return flcc_int(0);
                return flcc_int((int64_t) ((uint64_t) ia >> (uint64_t) sh));
            }
            if (ib >= 64) return flcc_int(0);
            return flcc_int((int64_t) ((uint64_t) ia << (uint64_t) ib));
        }
        if (iop == IOP_SHR) {
            if (ib < 0) {
                int64_t sh = (ib == (-9223372036854775807LL - 1LL)) ? 64 : -ib;
                if (sh >= 64) return flcc_int(0);
                return flcc_int((int64_t) ((uint64_t) ia << (uint64_t) sh));
            }
            if (ib >= 64) return flcc_int(0);
            return flcc_int((int64_t) ((uint64_t) ia >> (uint64_t) ib));
        }
    }
    int meta_op = FL_META_BAND;
    if (iop == IOP_BOR) meta_op = FL_META_BOR;
    else if (iop == IOP_BXOR) meta_op = FL_META_BXOR;
    else if (iop == IOP_SHL) meta_op = FL_META_SHL;
    else if (iop == IOP_SHR) meta_op = FL_META_SHR;
    return FakeluaMetaArith((State *) s, meta_op, a, b);
}

static CVar fl_interp_concat(FakeluaState *s, CVar a, CVar b) {
    bool a_ok = (a.type_ == VAR_STRING || a.type_ == VAR_INT || a.type_ == VAR_FLOAT);
    bool b_ok = (b.type_ == VAR_STRING || b.type_ == VAR_INT || b.type_ == VAR_FLOAT);
    if (!a_ok || !b_ok) {
        return FakeluaMetaConcat((State *) s, a, b);
    }
    CVar sa = a.type_ == VAR_STRING ? a : fl_value_to_string(s, a);
    CVar sb = b.type_ == VAR_STRING ? b : fl_value_to_string(s, b);
    VarString *vsa = cvar_s(sa);
    VarString *vsb = cvar_s(sb);
    int la = vsa ? vsa->size_ : 0;
    int lb = vsb ? vsb->size_ : 0;
    VarString *res = (VarString *) FakeluaAlloc((State *) s, sizeof(VarString) + (size_t) (la + lb) + 1, false);
    res->size_ = la + lb;
    if (la > 0) memcpy(res->data_, vsa->data_, (size_t) la);
    if (lb > 0) memcpy(res->data_ + la, vsb->data_, (size_t) lb);
    res->data_[la + lb] = 0;
    res->hash_ = fl_hash_bytes(res->data_, la + lb);
    return cvar_from_s(res);
}

static bool fl_interp_lt_num(CVar a, CVar b) {
    if (a.type_ == VAR_INT && b.type_ == VAR_INT) return cvar_i(a) < cvar_i(b);
    if (a.type_ == VAR_FLOAT && b.type_ == VAR_FLOAT) return cvar_f(a) < cvar_f(b);
    if (a.type_ == VAR_INT && b.type_ == VAR_FLOAT) {
        int64_t ia = cvar_i(a);
        double fb = cvar_f(b);
        if (fb != fb) return false;
        if (fb >= 9223372036854775808.0) return true;
        if (fb < -9223372036854775808.0) return false;
        double flb = floor(fb);
        int64_t ib = (int64_t) flb;
        if (ia < ib) return true;
        if (ia > ib) return false;
        return fb > flb;
    }
    // float < int
    double fa = cvar_f(a);
    int64_t ib = cvar_i(b);
    if (fa != fa) return false;
    if (fa < -9223372036854775808.0) return true;
    if (fa >= 9223372036854775808.0) return false;
    double fla = floor(fa);
    int64_t ia = (int64_t) fla;
    if (ia < ib) return true;
    return false;
}

static bool fl_interp_le_num(CVar a, CVar b) {
    if (a.type_ == VAR_INT && b.type_ == VAR_INT) return cvar_i(a) <= cvar_i(b);
    if (a.type_ == VAR_FLOAT && b.type_ == VAR_FLOAT) return cvar_f(a) <= cvar_f(b);
    if (a.type_ == VAR_INT && b.type_ == VAR_FLOAT) {
        int64_t ia = cvar_i(a);
        double fb = cvar_f(b);
        if (fb != fb) return false;
        if (fb >= 9223372036854775808.0) return true;
        if (fb < -9223372036854775808.0) return false;
        double flb = floor(fb);
        int64_t ib = (int64_t) flb;
        return ia <= ib;
    }
    // float <= int
    double fa = cvar_f(a);
    int64_t ib = cvar_i(b);
    if (fa != fa) return false;
    if (fa < -9223372036854775808.0) return true;
    if (fa >= 9223372036854775808.0) return false;
    double cla = ceil(fa);
    if (cla >= 9223372036854775808.0) return false;
    int64_t ia = (int64_t) cla;
    return ia <= ib;
}

static bool fl_interp_eq(FakeluaState *s, CVar a, CVar b) {
    if (a.type_ == VAR_TABLE && b.type_ == VAR_TABLE) {
        if (cvar_t(a) == cvar_t(b)) return true;
        if (FakeluaHasMetatable((State *) s, cvar_t(a)) || FakeluaHasMetatable((State *) s, cvar_t(b))) {
            return fl_is_truthy(FakeluaMetaEq((State *) s, a, b));
        }
        return false;
    }
    return fl_cvar_equal(a, b);
}

static bool fl_interp_lt(FakeluaState *s, CVar a, CVar b) {
    if ((a.type_ == VAR_INT || a.type_ == VAR_FLOAT) && (b.type_ == VAR_INT || b.type_ == VAR_FLOAT)) {
        return fl_interp_lt_num(a, b);
    }
    if (a.type_ == VAR_STRING && b.type_ == VAR_STRING) {
        VarString *sa = cvar_s(a);
        VarString *sb = cvar_s(b);
        int la = sa ? sa->size_ : 0;
        int lb = sb ? sb->size_ : 0;
        int m = la < lb ? la : lb;
        int cmp = m > 0 ? memcmp(sa->data_, sb->data_, (size_t) m) : 0;
        return cmp != 0 ? (cmp < 0) : (la < lb);
    }
    return fl_is_truthy(FakeluaMetaLt((State *) s, a, b));
}

static bool fl_interp_le(FakeluaState *s, CVar a, CVar b) {
    if ((a.type_ == VAR_INT || a.type_ == VAR_FLOAT) && (b.type_ == VAR_INT || b.type_ == VAR_FLOAT)) {
        return fl_interp_le_num(a, b);
    }
    if (a.type_ == VAR_STRING && b.type_ == VAR_STRING) {
        VarString *sa = cvar_s(a);
        VarString *sb = cvar_s(b);
        int la = sa ? sa->size_ : 0;
        int lb = sb ? sb->size_ : 0;
        int m = la < lb ? la : lb;
        int cmp = m > 0 ? memcmp(sa->data_, sb->data_, (size_t) m) : 0;
        return cmp != 0 ? (cmp < 0) : (la <= lb);
    }
    return fl_is_truthy(FakeluaMetaLe((State *) s, a, b));
}

static bool fl_interp_for_limit_to_int(double limit, int64_t step, int64_t *out) {
    if (limit != limit) return true; // NaN -> 0 iterations
    if (step > 0) {
        if (limit < -9223372036854775808.0) return true;
        if (limit >= 9223372036854775808.0) { *out = 9223372036854775807LL; return false; }
        *out = (int64_t) floor(limit);
        return false;
    } else {
        if (limit >= 9223372036854775808.0) return true;
        if (limit < -9223372036854775808.0) { *out = (-9223372036854775807LL - 1LL); return false; }
        *out = (int64_t) ceil(limit);
        return false;
    }
}

static void fl_interp_close_tbc_to(FakeluaState *s, InterpTbcFrame *tf, int min_scope) {
    while (tf->count > 0 && tf->entries[tf->count - 1].scope_id > min_scope) {
        InterpTbcEntry e = tf->entries[--tf->count];
        CVar v = e.is_box ? *tf->boxes[e.slot] : tf->regs[e.slot];
        if (v.type_ == VAR_NIL || (v.type_ == VAR_BOOL && !cvar_b(v))) continue;
        FakeluaCallClose((State *) s, v);
    }
}

// Called from fl_throw_val BEFORE longjmp to unwind all interpreter <close> variables above target_err_depth
void fl_interp_unwind_tbc(FakeluaState *s, int target_err_depth) {
    if (!s || !s->tbc_head) return;
    CVar saved_err_val = s->last_error_val;
    bool saved_has_err = s->has_error_val;
    char saved_err_msg[1024];
    memcpy(saved_err_msg, s->last_error, sizeof(saved_err_msg));

    while (s->tbc_head) {
        InterpTbcFrame *tf = (InterpTbcFrame *) s->tbc_head;
        if (tf->err_depth < target_err_depth) break;
        s->tbc_head = (void *) tf->prev;

        while (tf->count > 0) {
            InterpTbcEntry e = tf->entries[--tf->count];
            CVar v = e.is_box ? *tf->boxes[e.slot] : tf->regs[e.slot];
            if (v.type_ == VAR_NIL || (v.type_ == VAR_BOOL && !cvar_b(v))) continue;
            if (s->err_depth < FL_ERR_STACK_MAX) {
                ErrorFrame *ef = &s->err_stack[s->err_depth++];
                ef->saved_lua_depth = s->lua_depth;
                ef->saved_loc = s->active_loc;
                if (_setjmp(ef->jb) == 0) {
                    CVar mm = fl_get_mm(s, v, "__close");
                    if (mm.type_ != VAR_NIL) {
                        CVar args[2];
                        args[0] = v;
                        args[1] = saved_has_err ? saved_err_val : fl_make_cstr(s, saved_err_msg);
                        FakeluaCallClosureHost((State *) s, mm, 2, args);
                    }
                    s->err_depth--;
                } else {
                    s->err_depth--;
                    // Close handler threw a new error; keep it as the latest error and continue closing!
                    saved_err_val = s->last_error_val;
                    saved_has_err = s->has_error_val;
                    memcpy(saved_err_msg, s->last_error, sizeof(saved_err_msg));
                }
            }
        }
    }

    s->last_error_val = saved_err_val;
    s->has_error_val = saved_has_err;
    memcpy(s->last_error, saved_err_msg, sizeof(saved_err_msg));
}

// ============================================================
// Bytecode VM Execution Loop
// ============================================================

CVar fl_interp_call_closure(FakeluaState *s, VarClosure *cl, int argc, const CVar *argv) {
    if (!s) s = g_active_state;
    if (!cl || !cl->func_ptr || cl->code_str != (const char *) (uintptr_t) 1) {
        FakeluaThrowError((State *) s, "cross-backend closure call is not allowed");
    }
    if (s->jit_ctx != 2) {
        FakeluaThrowError((State *) s, "cross-backend closure call is not allowed");
    }
    if (s->lua_depth >= 240) {
        FakeluaThrowError((State *) s, "C stack overflow");
    }

    InterpProto *proto = (InterpProto *) cl->func_ptr;
    int nregs = proto->max_regs > 0 ? proto->max_regs : 1;
    int nboxes = proto->max_boxes;

    CVar stack_regs[64];
    CVar *stack_boxes[32];
    CVar *regs = nregs <= 64 ? stack_regs : (CVar *) FakeluaAlloc((State *) s, (size_t) nregs * sizeof(CVar), false);
    CVar **boxes = nboxes <= 32 ? stack_boxes : (CVar **) FakeluaAlloc((State *) s, (size_t) nboxes * sizeof(CVar *), false);
    for (int i = 0; i < nregs; ++i) regs[i] = flcc_nil();
    for (int i = 0; i < nboxes; ++i) boxes[i] = (CVar *) 0;

    // Flatten incoming args (expand trailing VAR_MULTI)
    CVar flat_args[64];
    int flat_n = 0;
    for (int i = 0; i < argc; ++i) {
        if (i == argc - 1 && argv[i].type_ == VAR_MULTI) {
            VarMulti *m = cvar_m(argv[i]);
            if (m) {
                for (uint32_t j = 0; j < m->count && flat_n < 64; ++j) {
                    flat_args[flat_n++] = m->vars[j];
                }
            }
        } else if (argv[i].type_ == VAR_MULTI) {
            if (flat_n < 64) flat_args[flat_n++] = fl_unwrap_single(argv[i]);
        } else {
            if (flat_n < 64) flat_args[flat_n++] = argv[i];
        }
    }

    for (int i = 0; i < proto->param_count; ++i) {
        regs[i] = (i < flat_n) ? flat_args[i] : flcc_nil();
    }
    CVar varargs = flcc_nil();
    if (proto->is_vararg) {
        int vn = flat_n - proto->param_count;
        if (vn < 0) vn = 0;
        varargs = FakeluaAllocMultiCVar((State *) s, vn);
        for (int i = 0; i < vn; ++i) {
            cvar_m(varargs)->vars[i] = flat_args[proto->param_count + i];
        }
    }

    InterpTbcFrame tbc_frame;
    tbc_frame.prev = (InterpTbcFrame *) s->tbc_head;
    tbc_frame.err_depth = s->err_depth;
    tbc_frame.regs = regs;
    tbc_frame.boxes = boxes;
    tbc_frame.count = 0;
    s->tbc_head = (void *) &tbc_frame;

    s->lua_depth++;
    int pc = 0;
    InterpInstr *code = proto->code;
    CVar *consts = proto->consts;
    CVar ret_val = flcc_nil();

    while (pc < proto->code_count) {
        InterpInstr ins = code[pc++];
        int op = ins.op;

        if (op == IOP_LOADNIL) {
            for (int i = 0; i <= ins.b; ++i) regs[ins.a + i] = flcc_nil();
        } else if (op == IOP_LOADBOOL) {
            regs[ins.a] = flcc_bool(ins.b != 0);
        } else if (op == IOP_LOADK) {
            regs[ins.a] = consts[ins.b];
        } else if (op == IOP_MOVE) {
            regs[ins.a] = fl_unwrap_single(regs[ins.b]);
        } else if (op == IOP_UNWRAP) {
            regs[ins.a] = fl_unwrap_single(regs[ins.a]);
        } else if (op == IOP_BOX_NEW) {
            CVar *box = (CVar *) FakeluaAlloc((State *) s, sizeof(CVar), ins.b != 0);
            *box = flcc_nil();
            boxes[ins.a] = box;
        } else if (op == IOP_GETBOX) {
            regs[ins.a] = *boxes[ins.b];
        } else if (op == IOP_SETBOX) {
            CVar v = fl_unwrap_single(regs[ins.b]);
            if (ins.c != 0) v = FakeluaPromoteConstBoxValue((State *) s, v);
            *boxes[ins.a] = v;
        } else if (op == IOP_GETUPVAL) {
            regs[ins.a] = *cl->upvalues[ins.b];
        } else if (op == IOP_SETUPVAL) {
            *cl->upvalues[ins.a] = fl_unwrap_single(regs[ins.b]);
        } else if (op == IOP_GETGLOBAL) {
            const char *gname = cvar_s(consts[ins.b])->data_;
            regs[ins.a] = FakeluaGetPkgOrGlobal((State *) s, proto->pkg_name ? proto->pkg_name : "", gname);
        } else if (op == IOP_SETGLOBAL) {
            const char *gname = cvar_s(consts[ins.a])->data_;
            FakeluaSetGlobal((State *) s, gname, fl_unwrap_single(regs[ins.b]));
        } else if (op == IOP_SETPKGFUNC) {
            const char *gname = cvar_s(consts[ins.a])->data_;
            FakeluaSetPkgFunc((State *) s, proto->pkg_name ? proto->pkg_name : "", gname, fl_unwrap_single(regs[ins.b]));
        } else if (op == IOP_NEWTABLE) {
            regs[ins.a] = fl_table_new(s);
        } else if (op == IOP_GETTABLE) {
            CVar t = regs[ins.b];
            CVar k = regs[ins.c];
            if (t.type_ == VAR_TABLE && cvar_t(t) && !FakeluaHasMetatable((State *) s, cvar_t(t))) {
                regs[ins.a] = fl_table_rawget(cvar_t(t), k);
            } else {
                regs[ins.a] = FakeluaMetaGetTable((State *) s, t, k);
            }
        } else if (op == IOP_SETTABLE) {
            CVar t = regs[ins.a];
            CVar k = regs[ins.b];
            CVar v = fl_unwrap_single(regs[ins.c]);
            if (t.type_ == VAR_TABLE && cvar_t(t) && !FakeluaHasMetatable((State *) s, cvar_t(t))) {
                fl_table_rawset(s, cvar_t(t), k, v);
            } else {
                FakeluaMetaSetTable((State *) s, t, k, v);
            }
        } else if (op == IOP_TABLE_APPEND) {
            VarTable *t = cvar_t(regs[ins.a]);
            int64_t idx = cvar_i(regs[ins.b]);
            fl_table_rawset(s, t, flcc_int(idx), fl_unwrap_single(regs[ins.c]));
            regs[ins.b] = flcc_int(idx + 1);
        } else if (op == IOP_TABLE_APPEND_VAR) {
            VarTable *t = cvar_t(regs[ins.a]);
            int64_t idx = cvar_i(regs[ins.b]);
            CVar v = regs[ins.c];
            if (v.type_ == VAR_MULTI && cvar_m(v)) {
                VarMulti *m = cvar_m(v);
                for (uint32_t j = 0; j < m->count; ++j) {
                    fl_table_rawset(s, t, flcc_int(idx++), m->vars[j]);
                }
            } else {
                fl_table_rawset(s, t, flcc_int(idx++), v);
            }
            regs[ins.b] = flcc_int(idx);
        } else if (op >= IOP_ADD && op <= IOP_SHR) {
            regs[ins.a] = fl_interp_arith(s, op, regs[ins.b], regs[ins.c]);
        } else if (op == IOP_CONCAT) {
            regs[ins.a] = fl_interp_concat(s, regs[ins.b], regs[ins.c]);
        } else if (op == IOP_UNM) {
            CVar v = regs[ins.b];
            if (v.type_ == VAR_STRING) { CVar t = flcc_nil(); if (fl_interp_str_to_num(v, &t)) v = t; }
            if (v.type_ == VAR_INT) regs[ins.a] = flcc_int((int64_t) (0ULL - (uint64_t) cvar_i(v)));
            else if (v.type_ == VAR_FLOAT) regs[ins.a] = flcc_float(-cvar_f(v));
            else regs[ins.a] = FakeluaMetaUnm((State *) s, regs[ins.b]);
        } else if (op == IOP_NOT) {
            regs[ins.a] = flcc_bool(!fl_is_truthy(regs[ins.b]));
        } else if (op == IOP_LEN) {
            CVar v = regs[ins.b];
            if (v.type_ == VAR_STRING) {
                regs[ins.a] = flcc_int(cvar_s(v) ? (int64_t) cvar_s(v)->size_ : 0);
            } else if (v.type_ == VAR_TABLE && cvar_t(v)) {
                if (FakeluaHasMetatable((State *) s, cvar_t(v))) {
                    regs[ins.a] = FakeluaMetaLen((State *) s, v);
                } else {
                    regs[ins.a] = flcc_int(fl_table_rawlen(cvar_t(v)));
                }
            } else {
                FakeluaThrowError((State *) s, "attempt to get length of a non-string/table value");
            }
        } else if (op == IOP_BNOT) {
            int64_t iv = 0;
            if (fl_interp_to_int(regs[ins.b], &iv)) {
                regs[ins.a] = flcc_int((int64_t) (~(uint64_t) iv));
            } else {
                CVar mm = fl_get_mm(s, regs[ins.b], "__bnot");
                if (mm.type_ != VAR_NIL) {
                    CVar ma[2];
                    ma[0] = regs[ins.b];
                    ma[1] = regs[ins.b];
                    regs[ins.a] = fl_unwrap_single(FakeluaCallClosureHost((State *) s, mm, 2, ma));
                } else {
                    FakeluaThrowError((State *) s, "attempt to perform bitwise operation on a non-integer value");
                }
            }
        } else if (op == IOP_EQ) {
            regs[ins.a] = flcc_bool(fl_interp_eq(s, regs[ins.b], regs[ins.c]));
        } else if (op == IOP_NE) {
            regs[ins.a] = flcc_bool(!fl_interp_eq(s, regs[ins.b], regs[ins.c]));
        } else if (op == IOP_LT) {
            regs[ins.a] = flcc_bool(fl_interp_lt(s, regs[ins.b], regs[ins.c]));
        } else if (op == IOP_LE) {
            regs[ins.a] = flcc_bool(fl_interp_le(s, regs[ins.b], regs[ins.c]));
        } else if (op == IOP_JMP) {
            pc = ins.a;
        } else if (op == IOP_JMP_FALSE) {
            if (!fl_is_truthy(regs[ins.a])) pc = ins.b;
        } else if (op == IOP_JMP_TRUE) {
            if (fl_is_truthy(regs[ins.a])) pc = ins.b;
        } else if (op == IOP_CLOSURE) {
            InterpProto *cp = proto->protos[ins.b];
            VarClosure *ncl = (VarClosure *) FakeluaAlloc((State *) s, sizeof(VarClosure) + (size_t) cp->upval_count * sizeof(CVar *), true);
            ncl->func_ptr = (void *) cp;
            ncl->upvalue_count = cp->upval_count;
            ncl->expected_arg_count = cp->param_count + (cp->is_vararg ? 1 : 0);
            ncl->is_vararg = cp->is_vararg;
            ncl->code_str = (const char *) (uintptr_t) 1; // JIT_INTERP tag (matches FlClosureTagForJit(2))
            for (int i = 0; i < cp->upval_count; ++i) {
                if (cp->upvals[i].in_stack) {
                    ncl->upvalues[i] = boxes[cp->upvals[i].idx];
                } else {
                    ncl->upvalues[i] = cl->upvalues[cp->upvals[i].idx];
                }
            }
            regs[ins.a] = cvar_from_cl(ncl);
        } else if (op == IOP_CALL || op == IOP_CALL_VAR) {
            CVar callee = regs[ins.b];
            int nargs = ins.c;
            CVar *arg_ptr = nargs > 0 ? &regs[ins.b + 1] : (CVar *) 0;
            // Fast path: direct interpreter closure call when no VAR_MULTI flattening needed
            if (callee.type_ == VAR_CLOSURE && cvar_cl(callee) &&
                cvar_cl(callee)->code_str == (const char *) (uintptr_t) 1) {
                regs[ins.a] = fl_interp_call_closure(s, cvar_cl(callee), nargs, arg_ptr);
            } else {
                regs[ins.a] = FakeluaCallClosureHost((State *) s, callee, nargs, arg_ptr);
            }
        } else if (op == IOP_VARARG) {
            regs[ins.a] = varargs;
        } else if (op == IOP_PACK_MULTI || op == IOP_PACK_MULTI_VAR) {
            int cnt = ins.c;
            int total = cnt;
            VarMulti *tail_m = (VarMulti *) 0;
            if (op == IOP_PACK_MULTI_VAR && cnt > 0 && regs[ins.b + cnt - 1].type_ == VAR_MULTI) {
                tail_m = cvar_m(regs[ins.b + cnt - 1]);
                total = (cnt - 1) + (tail_m ? (int) tail_m->count : 0);
            }
            CVar vm = FakeluaAllocMultiCVar((State *) s, total);
            int k = 0;
            for (int i = 0; i < cnt - 1; ++i) {
                cvar_m(vm)->vars[k++] = fl_unwrap_single(regs[ins.b + i]);
            }
            if (tail_m) {
                for (uint32_t j = 0; j < tail_m->count; ++j) {
                    cvar_m(vm)->vars[k++] = tail_m->vars[j];
                }
            } else if (cnt > 0) {
                cvar_m(vm)->vars[k++] = fl_unwrap_single(regs[ins.b + cnt - 1]);
            }
            regs[ins.a] = vm;
        } else if (op == IOP_UNPACK) {
            CVar v = regs[ins.b];
            int want = ins.c;
            if (v.type_ == VAR_MULTI && cvar_m(v)) {
                VarMulti *m = cvar_m(v);
                for (int i = 0; i < want; ++i) {
                    regs[ins.a + i] = ((uint32_t) i < m->count) ? m->vars[i] : flcc_nil();
                }
            } else {
                if (want > 0) regs[ins.a] = v;
                for (int i = 1; i < want; ++i) regs[ins.a + i] = flcc_nil();
            }
        } else if (op == IOP_TBC_MARK) {
            CVar v = (ins.b != 0) ? *boxes[ins.a] : regs[ins.a];
            if (v.type_ != VAR_NIL && !(v.type_ == VAR_BOOL && !cvar_b(v))) {
                CVar mm = fl_get_mm(s, v, "__close");
                if (mm.type_ == VAR_NIL) {
                    FakeluaThrowError((State *) s, "variable got a non-closable value");
                }
                if (tbc_frame.count < 64) {
                    tbc_frame.entries[tbc_frame.count].slot = ins.a;
                    tbc_frame.entries[tbc_frame.count].is_box = (ins.b != 0);
                    tbc_frame.entries[tbc_frame.count].scope_id = ins.c;
                    tbc_frame.count++;
                }
            }
        } else if (op == IOP_TBC_CLOSE) {
            fl_interp_close_tbc_to(s, &tbc_frame, ins.a);
        } else if (op == IOP_FORPREP) {
            int base = ins.a;
            CVar sv = regs[base];
            CVar ev = regs[base + 1];
            CVar stv = regs[base + 2];
            if (sv.type_ == VAR_STRING) { CVar t = flcc_nil(); if (fl_interp_str_to_num(sv, &t)) sv = t; }
            if (ev.type_ == VAR_STRING) { CVar t = flcc_nil(); if (fl_interp_str_to_num(ev, &t)) ev = t; }
            if (stv.type_ == VAR_STRING) { CVar t = flcc_nil(); if (fl_interp_str_to_num(stv, &t)) stv = t; }
            if (sv.type_ != VAR_INT && sv.type_ != VAR_FLOAT) FakeluaThrowError((State *) s, "bad 'for' initial value (number expected)");
            if (ev.type_ != VAR_INT && ev.type_ != VAR_FLOAT) FakeluaThrowError((State *) s, "bad 'for' limit (number expected)");
            if (stv.type_ != VAR_INT && stv.type_ != VAR_FLOAT) FakeluaThrowError((State *) s, "bad 'for' step (number expected)");

            if (sv.type_ == VAR_INT && stv.type_ == VAR_INT) {
                int64_t ci = cvar_i(sv);
                int64_t si = cvar_i(stv);
                if (si == 0) FakeluaThrowError((State *) s, "'for' step is zero");
                int64_t li = 0;
                bool skip = false;
                if (ev.type_ == VAR_INT) {
                    li = cvar_i(ev);
                } else {
                    skip = fl_interp_for_limit_to_int(cvar_f(ev), si, &li);
                }
                if (skip || (si > 0 && ci > li) || (si < 0 && ci < li)) {
                    pc = ins.b;
                } else {
                    regs[base] = flcc_int(ci);
                    regs[base + 1] = flcc_int(li);
                    regs[base + 2] = flcc_int(si);
                    regs[base + 3] = flcc_int(1); // integer mode
                }
            } else {
                double cf = sv.type_ == VAR_INT ? (double) cvar_i(sv) : cvar_f(sv);
                double lf = ev.type_ == VAR_INT ? (double) cvar_i(ev) : cvar_f(ev);
                double sf = stv.type_ == VAR_INT ? (double) cvar_i(stv) : cvar_f(stv);
                if (sf == 0.0) FakeluaThrowError((State *) s, "'for' step is zero");
                if ((sf > 0.0 && !(cf <= lf)) || (sf < 0.0 && !(cf >= lf)) || sf != sf) {
                    pc = ins.b;
                } else {
                    regs[base] = flcc_float(cf);
                    regs[base + 1] = flcc_float(lf);
                    regs[base + 2] = flcc_float(sf);
                    regs[base + 3] = flcc_int(0); // float mode
                }
            }
        } else if (op == IOP_FORLOOP) {
            int base = ins.a;
            if (cvar_i(regs[base + 3]) != 0) {
                int64_t ci = cvar_i(regs[base]);
                int64_t li = cvar_i(regs[base + 1]);
                int64_t si = cvar_i(regs[base + 2]);
                bool ok = false;
                if (si > 0) {
                    if (ci <= 9223372036854775807LL - si) {
                        ci += si;
                        if (ci <= li) ok = true;
                    }
                } else {
                    if (ci >= (-9223372036854775807LL - 1LL) - si) {
                        ci += si;
                        if (ci >= li) ok = true;
                    }
                }
                if (ok) {
                    regs[base] = flcc_int(ci);
                    pc = ins.b;
                }
            } else {
                double cf = cvar_f(regs[base]) + cvar_f(regs[base + 2]);
                double lf = cvar_f(regs[base + 1]);
                double sf = cvar_f(regs[base + 2]);
                if ((sf > 0.0 && cf <= lf) || (sf < 0.0 && cf >= lf)) {
                    regs[base] = flcc_float(cf);
                    pc = ins.b;
                }
            }
        } else if (op == IOP_RETURN) {
            ret_val = ins.b == 0 ? flcc_nil() : regs[ins.a];
            break;
        }
    }

    // Close any remaining TBC variables before returning
    fl_interp_close_tbc_to(s, &tbc_frame, 0);
    s->tbc_head = (void *) tbc_frame.prev;
    s->lua_depth--;
    return ret_val;
}

int fl_interp_compile_string(FakeluaState *s, const char *code, const char *chunk_name) {
    if (!s || !code) return -1;
    s->last_error[0] = 0;
    s->current_package[0] = 0;
    s->entry_fn = (void *) 0;
    s->entry_interp_cl = flcc_nil();
    if (!chunk_name) chunk_name = "=(string)";

    Lexer lex;
    lex.init(code, strlen(code));
    AstPool pool;
    ast_pool_init(&pool);
    Parser parser;
    parser.init(&lex, &pool);
    AstBlock *root = parser.parse_block();
    if (lex.has_err) {
        snprintf(s->last_error, sizeof(s->last_error), "lex error (%s): %s", chunk_name, lex.err_msg);
        ast_pool_destroy(&pool);
        lex.destroy();
        return -1;
    }
    if (parser.has_err) {
        snprintf(s->last_error, sizeof(s->last_error), "parse error (%s): %s", chunk_name, parser.err_msg);
        ast_pool_destroy(&pool);
        lex.destroy();
        return -1;
    }

    InterpCompiler ic;
    ic.init(s);
    InterpProto *proto = ic.compile_top_block(root, chunk_name);
    if (ic.has_err || !proto) {
        snprintf(s->last_error, sizeof(s->last_error), "compile error (%s): %s", chunk_name, ic.err_msg);
        ast_pool_destroy(&pool);
        lex.destroy();
        return -1;
    }
    if (ic.pkg_name[0]) {
        snprintf(s->current_package, sizeof(s->current_package), "%s", ic.pkg_name);
    }

    ast_pool_destroy(&pool);
    lex.destroy();

    VarClosure *cl = (VarClosure *) FakeluaAlloc((State *) s, sizeof(VarClosure), true);
    cl->func_ptr = (void *) proto;
    cl->upvalue_count = 0;
    cl->expected_arg_count = 1;
    cl->is_vararg = true;
    cl->code_str = (const char *) (uintptr_t) 1; // JIT_INTERP tag
    s->entry_interp_cl = cvar_from_cl(cl);
    return 0;
}
