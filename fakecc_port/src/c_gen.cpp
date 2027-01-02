// Lua 5.4 AST -> C99 code generator targeting ../src/compile/c_runtime_cov.h (GCC JIT).
package main;

typedef struct CgLocal {
    const char *name;
    char c_name[48];
    int scope_depth;
    bool is_boxed;
    bool is_const;
    bool is_close;
} CgLocal;

typedef struct CgUpval {
    const char *name;
    int parent_local_idx; // >= 0 if captured from parent local
    int parent_upval_idx; // >= 0 if captured from parent upvalue
} CgUpval;

typedef struct CgFuncCtx {
    struct CgFuncCtx *parent;
    char c_func_name[64];
    CgLocal *locals;
    int local_count;
    int local_cap;
    CgUpval *upvals;
    int upval_count;
    int upval_cap;
    int scope_depth;
    char lbl_names[64][64];
    int lbl_ids[64];
    int lbl_depths[64];
    int lbl_count;
    int repeat_cont_lbl;
    bool is_vararg;
    StrBuf body;
} CgFuncCtx;

class CGen {
public:
    StrBuf protos;
    StrBuf funcs;
    CgFuncCtx *cur;
    int next_func_id;
    int next_var_id;
    int next_lbl_id;
    char pkg_name[128];
    char fn_prefix[32];
    bool has_err;
    char err_msg[256];

    void init() {
        this->protos.init_cap(4096);
        this->funcs.init_cap(16384);
        this->cur = (CgFuncCtx *) 0;
        this->next_func_id = 0;
        this->next_var_id = 0;
        this->next_lbl_id = 0;
        this->pkg_name[0] = 0;
        snprintf(this->fn_prefix, sizeof(this->fn_prefix), "fl");
        this->has_err = false;
        this->err_msg[0] = 0;
    }

    void destroy() {
        this->protos.destroy();
        this->funcs.destroy();
    }

    int alloc_var_id() {
        return ++this->next_var_id;
    }

    int alloc_lbl_id() {
        return ++this->next_lbl_id;
    }

    // Add local to ctx
    int add_local(CgFuncCtx *ctx, const char *name, bool boxed) {
        if (ctx->local_count >= ctx->local_cap) {
            int ncap = ctx->local_cap == 0 ? 16 : ctx->local_cap * 2;
            ctx->locals = (CgLocal *) realloc(ctx->locals, (size_t) ncap * sizeof(CgLocal));
            ctx->local_cap = ncap;
        }
        int idx = ctx->local_count++;
        ctx->locals[idx].name = name;
        snprintf(ctx->locals[idx].c_name, sizeof(ctx->locals[idx].c_name), "_lv%d", this->alloc_var_id());
        ctx->locals[idx].scope_depth = ctx->scope_depth;
        ctx->locals[idx].is_boxed = boxed;
        ctx->locals[idx].is_const = false;
        ctx->locals[idx].is_close = false;
        return idx;
    }

    int find_local(CgFuncCtx *ctx, const char *name) {
        for (int i = ctx->local_count - 1; i >= 0; --i) {
            if (strcmp(ctx->locals[i].name, name) == 0) return i;
        }
        return -1;
    }

    int resolve_upval(CgFuncCtx *ctx, const char *name) {
        if (!ctx || !ctx->parent) return -1;
        for (int i = 0; i < ctx->upval_count; ++i) {
            if (strcmp(ctx->upvals[i].name, name) == 0) return i;
        }
        int pl = this->find_local(ctx->parent, name);
        if (pl >= 0) {
            ctx->parent->locals[pl].is_boxed = true;
            if (ctx->upval_count >= ctx->upval_cap) {
                int ncap = ctx->upval_cap == 0 ? 8 : ctx->upval_cap * 2;
                ctx->upvals = (CgUpval *) realloc(ctx->upvals, (size_t) ncap * sizeof(CgUpval));
                ctx->upval_cap = ncap;
            }
            int ui = ctx->upval_count++;
            ctx->upvals[ui].name = name;
            ctx->upvals[ui].parent_local_idx = pl;
            ctx->upvals[ui].parent_upval_idx = -1;
            return ui;
        }
        int pu = this->resolve_upval(ctx->parent, name);
        if (pu >= 0) {
            if (ctx->upval_count >= ctx->upval_cap) {
                int ncap = ctx->upval_cap == 0 ? 8 : ctx->upval_cap * 2;
                ctx->upvals = (CgUpval *) realloc(ctx->upvals, (size_t) ncap * sizeof(CgUpval));
                ctx->upval_cap = ncap;
            }
            int ui = ctx->upval_count++;
            ctx->upvals[ui].name = name;
            ctx->upvals[ui].parent_local_idx = -1;
            ctx->upvals[ui].parent_upval_idx = pu;
            return ui;
        }
        return -1;
    }

    // Pre-scan AST of a block to see if 'name' is referenced inside any nested EXPR_FUNC
    bool name_in_nested_func_expr(AstExpr *e, const char *name, bool in_nested) {
        if (!e) return false;
        if (e->kind == EXPR_IDENT) {
            return in_nested && strcmp(e->sval, name) == 0;
        }
        if (e->kind == EXPR_FUNC) {
            // Check if shadowed by param
            for (int i = 0; i < e->param_count; ++i) {
                if (strcmp(e->params[i], name) == 0) return false;
            }
            return this->name_in_nested_func_block(e->body, name, true);
        }
        if (this->name_in_nested_func_expr(e->left, name, in_nested)) return true;
        if (this->name_in_nested_func_expr(e->right, name, in_nested)) return true;
        for (int i = 0; i < e->arg_count; ++i) {
            if (this->name_in_nested_func_expr(e->args[i], name, in_nested)) return true;
        }
        for (int i = 0; i < e->field_count; ++i) {
            AstTableField *f = &e->fields[i];
            if (this->name_in_nested_func_expr(f->key, name, in_nested)) return true;
            if (this->name_in_nested_func_expr(f->val, name, in_nested)) return true;
        }
        return false;
    }

    bool name_in_nested_func_block(AstBlock *b, const char *name, bool in_nested) {
        if (!b) return false;
        for (int i = 0; i < b->count; ++i) {
            AstStmt *st = b->stmts[i];
            if (st->kind == STMT_LOCAL) {
                for (int j = 0; j < st->rhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->rhs[j], name, in_nested)) return true;
                }
                for (int j = 0; j < st->name_count; ++j) {
                    if (strcmp(st->names[j], name) == 0) return false; // shadowed
                }
            } else if (st->kind == STMT_FUNC) {
                if (st->is_local && st->str && strcmp(st->str, name) == 0) return false;
                if (this->name_in_nested_func_expr(st->func_target, name, in_nested)) return true;
                if (this->name_in_nested_func_expr(st->func_expr, name, in_nested)) return true;
            } else if (st->kind == STMT_ASSIGN || st->kind == STMT_RETURN) {
                for (int j = 0; j < st->lhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->lhs[j], name, in_nested)) return true;
                }
                for (int j = 0; j < st->rhs_count; ++j) {
                    if (this->name_in_nested_func_expr(st->rhs[j], name, in_nested)) return true;
                }
            } else if (st->kind == STMT_EXPR) {
                if (this->name_in_nested_func_expr(st->expr, name, in_nested)) return true;
            } else if (st->kind == STMT_IF) {
                for (int j = 0; j < st->branch_count; ++j) {
                    AstIfBranch *br = &st->branches[j];
                    if (this->name_in_nested_func_expr(br->cond, name, in_nested)) return true;
                    if (this->name_in_nested_func_block(br->body, name, in_nested)) return true;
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
            }
        }
        return false;
    }

    // Emit an expression into out_var (a fresh CVar temp) and return its C name in buf
    void emit_expr_raw(AstExpr *e, char *out_var, size_t out_cap) {
        StrBuf *b = &this->cur->body;
        snprintf(out_var, out_cap, "_t%d", this->alloc_var_id());

        if (!e || e->kind == EXPR_NIL) {
            b->append("CVar "); b->append(out_var); b->append(" = (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
            return;
        }
        if (e->kind == EXPR_BOOL) {
            b->append("CVar "); b->append(out_var);
            b->append(e->bval ? " = (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = true};\n"
                              : " = (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = false};\n");
            return;
        }
        if (e->kind == EXPR_INT) {
            b->append("CVar "); b->append(out_var); b->append(" = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = ");
            if (e->ival == (-9223372036854775807LL - 1LL)) {
                b->append("(-9223372036854775807LL - 1LL)");
            } else {
                b->append_int(e->ival);
                b->append("LL");
            }
            b->append("};\n");
            return;
        }
        if (e->kind == EXPR_FLOAT) {
            char fbuf[64];
            snprintf(fbuf, sizeof(fbuf), "%.17g", e->fval);
            b->append("CVar "); b->append(out_var); b->append(" = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = ");
            b->append(fbuf);
            b->append("};\n");
            return;
        }
        if (e->kind == EXPR_STRING) {
            b->append("CVar "); b->append(out_var); b->append(" = FlMakeString(");
            b->append_c_escaped(e->sval ? e->sval : "", (size_t) e->slen);
            b->append(", ");
            b->append_int(e->slen);
            b->append(");\n");
            return;
        }
        if (e->kind == EXPR_VARARG) {
            b->append("CVar "); b->append(out_var);
            if (this->cur->is_vararg) {
                b->append(" = __fl_vararg;\n");
            } else {
                int vui = this->resolve_upval(this->cur, "...");
                if (vui >= 0) {
                    b->append(" = FlLoadUpvalueBox(__cl->upvalues[");
                    b->append_int(vui);
                    b->append("]);\n");
                } else {
                    b->append(" = (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
                }
            }
            return;
        }
        if (e->kind == EXPR_IDENT) {
            int li = this->find_local(this->cur, e->sval);
            if (li >= 0) {
                b->append("CVar "); b->append(out_var); b->append(" = ");
                if (this->cur->locals[li].is_boxed) {
                    b->append("FlLoadUpvalueBox(");
                    b->append(this->cur->locals[li].c_name);
                    b->append(");\n");
                } else {
                    b->append(this->cur->locals[li].c_name);
                    b->append(";\n");
                }
                return;
            }
            int ui = this->resolve_upval(this->cur, e->sval);
            if (ui >= 0) {
                b->append("CVar "); b->append(out_var); b->append(" = FlLoadUpvalueBox(__cl->upvalues[");
                b->append_int(ui);
                b->append("]);\n");
                return;
            }
            if (this->pkg_name[0] != 0) {
                b->append("CVar "); b->append(out_var); b->append(" = FakeluaGetPkgOrGlobal(_S, ");
                b->append_c_escaped(this->pkg_name, strlen(this->pkg_name));
                b->append(", ");
                b->append_c_escaped(e->sval, (size_t) e->slen);
                b->append(");\n");
            } else {
                b->append("CVar "); b->append(out_var); b->append(" = FakeluaGetGlobal(_S, ");
                b->append_c_escaped(e->sval, (size_t) e->slen);
                b->append(");\n");
            }
            return;
        }
        if (e->kind == EXPR_UNARY) {
            char lv[32];
            this->emit_expr_single(e->left, lv, sizeof(lv));
            b->append("CVar "); b->append(out_var); b->append(" = ");
            if (e->op == OP_UNM) { b->append("FlPUnm("); b->append(lv); b->append(");\n"); }
            else if (e->op == OP_NOT) { b->append("FlOpNot("); b->append(lv); b->append(");\n"); }
            else if (e->op == OP_LEN) { b->append("FlPLen("); b->append(lv); b->append(");\n"); }
            else if (e->op == OP_BNOT) { b->append("FlOpBitNot("); b->append(lv); b->append(", &fl_spec_hint);\n"); }
            else { b->append(lv); b->append(";\n"); }
            return;
        }
        if (e->kind == EXPR_BINARY) {
            if (e->op == OP_AND || e->op == OP_OR) {
                char lv[32];
                this->emit_expr_single(e->left, lv, sizeof(lv));
                b->append("CVar "); b->append(out_var); b->append(" = "); b->append(lv); b->append(";\n");
                if (e->op == OP_AND) {
                    b->append("if (FlIsTrue("); b->append(lv); b->append(")) {\n");
                } else {
                    b->append("if (!FlIsTrue("); b->append(lv); b->append(")) {\n");
                }
                char rv[32];
                this->emit_expr_single(e->right, rv, sizeof(rv));
                b->append(out_var); b->append(" = "); b->append(rv); b->append(";\n}\n");
                return;
            }
            char lv[32];
            char rv[32];
            this->emit_expr_single(e->left, lv, sizeof(lv));
            this->emit_expr_single(e->right, rv, sizeof(rv));
            b->append("CVar "); b->append(out_var); b->append(" = ");
            if (e->op == OP_ADD) { b->append("FlPAdd("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_SUB) { b->append("FlPSub("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_MUL) { b->append("FlPMul("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_DIV) { b->append("FlPDiv("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_IDIV) { b->append("FlPIdiv("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_MOD) { b->append("FlPMod("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_POW) { b->append("FlPPow("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_CONCAT) { b->append("FlPConcat("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_EQ) { b->append("FlPEq("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_NE) { b->append("FlPNe("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_LT) { b->append("FlPLt("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_LE) { b->append("FlPLe("); b->append(lv); b->append(", "); b->append(rv); b->append(");\n"); }
            else if (e->op == OP_GT) { b->append("FlPLt("); b->append(rv); b->append(", "); b->append(lv); b->append(");\n"); }
            else if (e->op == OP_GE) { b->append("FlPLe("); b->append(rv); b->append(", "); b->append(lv); b->append(");\n"); }
            else if (e->op == OP_BAND) { b->append("FlOpBitAnd("); b->append(lv); b->append(", "); b->append(rv); b->append(", &fl_spec_hint);\n"); }
            else if (e->op == OP_BOR) { b->append("FlOpBitOr("); b->append(lv); b->append(", "); b->append(rv); b->append(", &fl_spec_hint);\n"); }
            else if (e->op == OP_BXOR) { b->append("FlOpBitXor("); b->append(lv); b->append(", "); b->append(rv); b->append(", &fl_spec_hint);\n"); }
            else if (e->op == OP_SHL) { b->append("FlOpLeftShift("); b->append(lv); b->append(", "); b->append(rv); b->append(", &fl_spec_hint);\n"); }
            else if (e->op == OP_SHR) { b->append("FlOpRightShift("); b->append(lv); b->append(", "); b->append(rv); b->append(", &fl_spec_hint);\n"); }
            else { b->append("kNil;\n"); }
            return;
        }
        if (e->kind == EXPR_INDEX) {
            char tv[32];
            char kv[32];
            this->emit_expr_single(e->left, tv, sizeof(tv));
            this->emit_expr_single(e->right, kv, sizeof(kv));
            b->append("CVar "); b->append(out_var); b->append(" = FlPGet(");
            b->append(tv); b->append(", "); b->append(kv); b->append(");\n");
            return;
        }
        if (e->kind == EXPR_FIELD) {
            char tv[32];
            this->emit_expr_single(e->left, tv, sizeof(tv));
            b->append("CVar "); b->append(out_var); b->append(" = FlPGet(");
            b->append(tv); b->append(", FlMakeString(");
            b->append_c_escaped(e->sval, (size_t) e->slen);
            b->append(", "); b->append_int(e->slen); b->append("));\n");
            return;
        }
        if (e->kind == EXPR_CALL || e->kind == EXPR_METHOD) {
            char fnv[32];
            char selfv[32];
            bool is_meth = (e->kind == EXPR_METHOD);
            if (is_meth) {
                this->emit_expr_single(e->left, selfv, sizeof(selfv));
                snprintf(fnv, sizeof(fnv), "_t%d", this->alloc_var_id());
                b->append("CVar "); b->append(fnv); b->append(" = FlPGet(");
                b->append(selfv); b->append(", FlMakeString(");
                b->append_c_escaped(e->sval, (size_t) e->slen);
                b->append(", "); b->append_int(e->slen); b->append("));\n");
            } else {
                this->emit_expr_single(e->left, fnv, sizeof(fnv));
            }
            int total_args = e->arg_count + (is_meth ? 1 : 0);
            if (total_args > 32) {
                // raw_arg_arr in FlCallClosureArr has 32 slots; C++ fakelua raises here.
                char arg_names_big[33][32];
                int bi = 0;
                if (is_meth) strcpy(arg_names_big[bi++], selfv);
                for (int i = 0; i < e->arg_count; ++i) {
                    if (i == e->arg_count - 1) this->emit_expr_raw(e->args[i], arg_names_big[bi], 32);
                    else this->emit_expr_single(e->args[i], arg_names_big[bi], 32);
                    bi++;
                }
                b->append("FlRaise(_S, \"too many arguments\", &fl_spec_hint);\n");
                b->append("CVar "); b->append(out_var); b->append(" = (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
                return;
            }
            char arg_names[32][32];
            int ai = 0;
            if (is_meth) {
                strcpy(arg_names[ai++], selfv);
            }
            for (int i = 0; i < e->arg_count && ai < 32; ++i) {
                if (i == e->arg_count - 1) {
                    this->emit_expr_raw(e->args[i], arg_names[ai], 32);
                } else {
                    this->emit_expr_single(e->args[i], arg_names[ai], 32);
                }
                ai++;
            }
            if (total_args == 0) {
                b->append("CVar "); b->append(out_var); b->append(" = FlPCall(");
                b->append(fnv); b->append(", 0, (const CVar *)0);\n");
            } else {
                char arrv[32];
                snprintf(arrv, sizeof(arrv), "_ca%d", this->alloc_var_id());
                b->append("CVar "); b->append(arrv); b->append("["); b->append_int(ai); b->append("] = {");
                for (int i = 0; i < ai; ++i) {
                    if (i > 0) b->append(", ");
                    b->append(arg_names[i]);
                }
                b->append("};\n");
                b->append("CVar "); b->append(out_var); b->append(" = FlPCall(");
                b->append(fnv); b->append(", "); b->append_int(ai); b->append(", "); b->append(arrv); b->append(");\n");
            }
            return;
        }
        if (e->kind == EXPR_TABLE) {
            b->append("CVar "); b->append(out_var); b->append(" = FlNewTable();\n");
            int64_t arr_idx = 1;
            for (int i = 0; i < e->field_count; ++i) {
                AstTableField *f = &e->fields[i];
                if (!f->key) {
                    if (i == e->field_count - 1) {
                        char vv[32];
                        this->emit_expr_raw(f->val, vv, sizeof(vv));
                        b->append("FlTableExpandMulti("); b->append(out_var); b->append(", ");
                        b->append_int(arr_idx); b->append("LL, "); b->append(vv); b->append(", &fl_spec_hint);\n");
                    } else {
                        char vv[32];
                        this->emit_expr_single(f->val, vv, sizeof(vv));
                        b->append("FlSetTableInt("); b->append(out_var); b->append(", ");
                        b->append_int(arr_idx); b->append("LL, "); b->append(vv); b->append(", &fl_spec_hint);\n");
                    }
                    arr_idx++;
                } else {
                    char kv[32];
                    char vv[32];
                    this->emit_expr_single(f->key, kv, sizeof(kv));
                    this->emit_expr_single(f->val, vv, sizeof(vv));
                    b->append("FlSetTable("); b->append(out_var); b->append(", ");
                    b->append(kv); b->append(", "); b->append(vv); b->append(", &fl_spec_hint);\n");
                }
            }
            return;
        }
        if (e->kind == EXPR_FUNC) {
            this->emit_func_expr(e, out_var);
            return;
        }
        b->append("CVar "); b->append(out_var); b->append(" = (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
    }

    void emit_expr_single(AstExpr *e, char *out_var, size_t out_cap) {
        this->emit_expr_raw(e, out_var, out_cap);
        if (e && (e->kind == EXPR_CALL || e->kind == EXPR_METHOD || e->kind == EXPR_VARARG)) {
            StrBuf *b = &this->cur->body;
            b->append(out_var); b->append(" = FlPFirst("); b->append(out_var); b->append(");\n");
        }
    }

    void emit_func_expr(AstExpr *fn, const char *out_var) {
        CgFuncCtx *parent = this->cur;
        CgFuncCtx *child = (CgFuncCtx *) calloc(1, sizeof(CgFuncCtx));
        child->parent = parent;
        child->is_vararg = fn->is_vararg;
        child->body.init_cap(1024);
        snprintf(child->c_func_name, sizeof(child->c_func_name), "__%s_fn_%d", this->fn_prefix, ++this->next_func_id);

        this->cur = child;
        // Register parameters as locals
        int expected_args = fn->param_count + (fn->is_vararg ? 1 : 0);
        for (int i = 0; i < fn->param_count; ++i) {
            bool boxed = this->name_in_nested_func_block(fn->body, fn->params[i], false);
            int li = this->add_local(child, fn->params[i], boxed);
            if (boxed) {
                child->body.append("CVar *"); child->body.append(child->locals[li].c_name);
                child->body.append(" = FlAllocUpvalueBox(_S, FlInConstInit()); FlStoreUpvalueBox(_S, ");
                child->body.append(child->locals[li].c_name); child->body.append(", __arg_");
                child->body.append_int(i); child->body.append(");\n");
            } else {
                child->body.append("CVar "); child->body.append(child->locals[li].c_name);
                child->body.append(" = __arg_"); child->body.append_int(i); child->body.append(";\n");
            }
        }
        if (fn->is_vararg) {
            // Box the vararg pack so nested non-vararg functions can capture the outer '...'.
            int vli = this->add_local(child, "...", true);
            child->body.append("CVar *"); child->body.append(child->locals[vli].c_name);
            child->body.append(" = FlAllocUpvalueBox(_S, FlInConstInit()); FlStoreUpvalueBox(_S, ");
            child->body.append(child->locals[vli].c_name); child->body.append(", __fl_vararg);\n");
        }
        this->emit_block(fn->body, false);
        child->body.append("return (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
        this->cur = parent;

        // Emit prototype and definition
        StrBuf sig;
        sig.init();
        sig.append("static CVar "); sig.append(child->c_func_name); sig.append("(VarClosure *__cl");
        for (int i = 0; i < fn->param_count; ++i) {
            sig.append(", CVar __arg_"); sig.append_int(i);
        }
        if (fn->is_vararg) sig.append(", CVar __fl_vararg");
        sig.append(")");

        this->protos.append(sig.data); this->protos.append(";\n");
        this->funcs.append(sig.data); this->funcs.append(" {\n    (void)__cl;\n");
        this->funcs.append(child->body.data);
        this->funcs.append("}\n\n");
        sig.destroy();

        // Emit closure creation in parent
        StrBuf *pb = &parent->body;
        if (child->upval_count == 0) {
            pb->append("CVar "); pb->append(out_var); pb->append(" = FlMakeClosure0(_S, (void *)");
            pb->append(child->c_func_name); pb->append(", "); pb->append_int(expected_args);
            pb->append(", "); pb->append_int(fn->is_vararg ? 1 : 0); pb->append(");\n");
        } else {
            char uparr[32];
            snprintf(uparr, sizeof(uparr), "_up%d", this->alloc_var_id());
            pb->append("CVar *"); pb->append(uparr); pb->append("["); pb->append_int(child->upval_count); pb->append("] = {");
            for (int i = 0; i < child->upval_count; ++i) {
                if (i > 0) pb->append(", ");
                if (child->upvals[i].parent_local_idx >= 0) {
                    pb->append(parent->locals[child->upvals[i].parent_local_idx].c_name);
                } else {
                    pb->append("__cl->upvalues[");
                    pb->append_int(child->upvals[i].parent_upval_idx);
                    pb->append("]");
                }
            }
            pb->append("};\n");
            pb->append("CVar "); pb->append(out_var); pb->append(" = FlMakeClosureFromArray(_S, (void *)");
            pb->append(child->c_func_name); pb->append(", "); pb->append_int(child->upval_count);
            pb->append(", "); pb->append_int(expected_args); pb->append(", ");
            pb->append_int(fn->is_vararg ? 1 : 0); pb->append(", "); pb->append(uparr); pb->append(");\n");
        }

        child->body.destroy();
        if (child->locals) free(child->locals);
        if (child->upvals) free(child->upvals);
        free(child);
    }

    // Evaluate RHS expression list into an array of CVar temps of length target_count (expanding last VAR_MULTI)
    void emit_rhs_expand(AstExpr **rhs, int rhs_count, int target_count, const char *arr_name) {
        StrBuf *b = &this->cur->body;
        b->append("CVar "); b->append(arr_name); b->append("["); b->append_int(target_count > 0 ? target_count : 1); b->append("];\n");
        for (int i = 0; i < target_count; ++i) {
            b->append(arr_name); b->append("["); b->append_int(i); b->append("] = (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
        }
        for (int i = 0; i < rhs_count; ++i) {
            bool is_last = (i == rhs_count - 1);
            char tv[32];
            if (is_last) {
                this->emit_expr_raw(rhs[i], tv, sizeof(tv));
                if (i < target_count) {
                    b->append("FlPExpandTo("); b->append(tv); b->append(", "); b->append(arr_name);
                    b->append(" + "); b->append_int(i); b->append(", "); b->append_int(target_count - i); b->append(");\n");
                }
            } else {
                this->emit_expr_single(rhs[i], tv, sizeof(tv));
                if (i < target_count) {
                    b->append(arr_name); b->append("["); b->append_int(i); b->append("] = "); b->append(tv); b->append(";\n");
                }
            }
        }
    }

    void emit_store_target(AstExpr *lhs, const char *val_expr) {
        StrBuf *b = &this->cur->body;
        if (lhs->kind == EXPR_IDENT) {
            int li = this->find_local(this->cur, lhs->sval);
            if (li >= 0) {
                if (this->cur->locals[li].is_const || this->cur->locals[li].is_close) {
                    this->has_err = true;
                    snprintf(this->err_msg, sizeof(this->err_msg), "attempt to assign to const variable '%s'", lhs->sval);
                    return;
                }
                if (this->cur->locals[li].is_boxed) {
                    b->append("FlStoreUpvalueBox(_S, "); b->append(this->cur->locals[li].c_name);
                    b->append(", "); b->append(val_expr); b->append(");\n");
                } else {
                    b->append(this->cur->locals[li].c_name); b->append(" = "); b->append(val_expr); b->append(";\n");
                }
                return;
            }
            int ui = this->resolve_upval(this->cur, lhs->sval);
            if (ui >= 0) {
                b->append("FlStoreUpvalueBox(_S, __cl->upvalues["); b->append_int(ui);
                b->append("], "); b->append(val_expr); b->append(");\n");
                return;
            }
            b->append("FakeluaSetGlobal(_S, ");
            b->append_c_escaped(lhs->sval, (size_t) lhs->slen);
            b->append(", "); b->append(val_expr); b->append(");\n");
        } else if (lhs->kind == EXPR_INDEX) {
            char tv[32];
            char kv[32];
            this->emit_expr_single(lhs->left, tv, sizeof(tv));
            this->emit_expr_single(lhs->right, kv, sizeof(kv));
            b->append("FlPSet("); b->append(tv); b->append(", "); b->append(kv);
            b->append(", "); b->append(val_expr); b->append(");\n");
        } else if (lhs->kind == EXPR_FIELD) {
            char tv[32];
            this->emit_expr_single(lhs->left, tv, sizeof(tv));
            b->append("FlPSet("); b->append(tv); b->append(", FlMakeString(");
            b->append_c_escaped(lhs->sval, (size_t) lhs->slen);
            b->append(", "); b->append_int(lhs->slen); b->append("), "); b->append(val_expr); b->append(");\n");
        }
    }

    void emit_stmt(AstStmt *st, AstBlock *enclosing_block, int stmt_idx) {
        StrBuf *b = &this->cur->body;
        if (st->kind == STMT_PACKAGE) {
            if (st->str) snprintf(this->pkg_name, sizeof(this->pkg_name), "%s", st->str);
            return;
        }
        if (st->kind == STMT_LOCAL) {
            char rhs_arr[32];
            snprintf(rhs_arr, sizeof(rhs_arr), "_lr%d", this->alloc_var_id());
            this->emit_rhs_expand(st->rhs, st->rhs_count, st->name_count, rhs_arr);
            // Build remaining tail block view to check if any local is captured by nested functions
            AstBlock tail;
            tail.stmts = enclosing_block->stmts + stmt_idx + 1;
            tail.count = enclosing_block->count - (stmt_idx + 1);
            tail.cap = tail.count;
            for (int i = 0; i < st->name_count; ++i) {
                bool boxed = this->name_in_nested_func_block(&tail, st->names[i], false);
                int li = this->add_local(this->cur, st->names[i], boxed);
                if (st->name_attrs && st->name_attrs[i] == 1) this->cur->locals[li].is_const = true;
                if (st->name_attrs && st->name_attrs[i] == 2) this->cur->locals[li].is_close = true;
                if (boxed) {
                    b->append("CVar *"); b->append(this->cur->locals[li].c_name);
                    b->append(" = FlAllocUpvalueBox(_S, FlInConstInit()); FlStoreUpvalueBox(_S, ");
                    b->append(this->cur->locals[li].c_name); b->append(", ");
                    b->append(rhs_arr); b->append("["); b->append_int(i); b->append("]);\n");
                } else {
                    b->append("CVar "); b->append(this->cur->locals[li].c_name);
                    b->append(" = "); b->append(rhs_arr); b->append("["); b->append_int(i); b->append("];\n");
                }
            }
            return;
        }
        if (st->kind == STMT_ASSIGN) {
            char lhs_tbl[32][32];
            char lhs_key[32][32];
            int n_lhs = st->lhs_count;
            if (n_lhs > 1 && n_lhs <= 32) {
                for (int i = 0; i < n_lhs; ++i) {
                    AstExpr *t = st->lhs[i];
                    if (t->kind == EXPR_INDEX) {
                        this->emit_expr_single(t->left, lhs_tbl[i], 32);
                        this->emit_expr_single(t->right, lhs_key[i], 32);
                    } else if (t->kind == EXPR_FIELD) {
                        this->emit_expr_single(t->left, lhs_tbl[i], 32);
                        snprintf(lhs_key[i], 32, "_fk%d", this->alloc_var_id());
                        b->append("CVar "); b->append(lhs_key[i]); b->append(" = FlMakeString(");
                        b->append_c_escaped(t->sval, (size_t) t->slen);
                        b->append(", "); b->append_int(t->slen); b->append(");\n");
                    }
                }
            }
            char rhs_arr[32];
            snprintf(rhs_arr, sizeof(rhs_arr), "_ar%d", this->alloc_var_id());
            this->emit_rhs_expand(st->rhs, st->rhs_count, st->lhs_count, rhs_arr);
            for (int i = 0; i < st->lhs_count; ++i) {
                char elem[48];
                snprintf(elem, sizeof(elem), "%s[%d]", rhs_arr, i);
                if (n_lhs > 1 && n_lhs <= 32 && (st->lhs[i]->kind == EXPR_INDEX || st->lhs[i]->kind == EXPR_FIELD)) {
                    b->append("FlPSet("); b->append(lhs_tbl[i]);
                    b->append(", "); b->append(lhs_key[i]);
                    b->append(", "); b->append(elem); b->append(");\n");
                } else {
                    this->emit_store_target(st->lhs[i], elem);
                }
            }
            return;
        }
        if (st->kind == STMT_EXPR) {
            char tv[32];
            this->emit_expr_raw(st->expr, tv, sizeof(tv));
            b->append("(void)"); b->append(tv); b->append(";\n");
            return;
        }
        if (st->kind == STMT_FUNC) {
            if (st->is_local) {
                // Declare local first (boxed if referenced by its own body or subsequent closures!)
                AstBlock tail;
                tail.stmts = enclosing_block->stmts + stmt_idx + 1;
                tail.count = enclosing_block->count - (stmt_idx + 1);
                tail.cap = tail.count;
                bool boxed = this->name_in_nested_func_expr(st->func_expr, st->str, false) ||
                             this->name_in_nested_func_block(&tail, st->str, false);
                int li = this->add_local(this->cur, st->str, boxed);
                if (boxed) {
                    b->append("CVar *"); b->append(this->cur->locals[li].c_name);
                    b->append(" = FlAllocUpvalueBox(_S, FlInConstInit());\n");
                } else {
                    b->append("CVar "); b->append(this->cur->locals[li].c_name);
                    b->append(" = (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
                }
                char fv[32];
                this->emit_expr_single(st->func_expr, fv, sizeof(fv));
                if (boxed) {
                    b->append("FlStoreUpvalueBox(_S, "); b->append(this->cur->locals[li].c_name);
                    b->append(", "); b->append(fv); b->append(");\n");
                } else {
                    b->append(this->cur->locals[li].c_name); b->append(" = "); b->append(fv); b->append(";\n");
                }
            } else {
                char fv[32];
                this->emit_expr_single(st->func_expr, fv, sizeof(fv));
                if (this->pkg_name[0] != 0 && st->func_target && st->func_target->kind == EXPR_IDENT && !this->cur->parent) {
                    b->append("FakeluaSetPkgFunc(_S, ");
                    b->append_c_escaped(this->pkg_name, strlen(this->pkg_name));
                    b->append(", ");
                    b->append_c_escaped(st->func_target->sval, (size_t) st->func_target->slen);
                    b->append(", "); b->append(fv); b->append(");\n");
                } else {
                    this->emit_store_target(st->func_target, fv);
                }
            }
            return;
        }
        if (st->kind == STMT_IF) {
            int end_lbl = this->alloc_lbl_id();
            for (int i = 0; i < st->branch_count; ++i) {
                AstIfBranch *br = &st->branches[i];
                if (br->cond) {
                    int next_lbl = this->alloc_lbl_id();
                    char cv[32];
                    this->emit_expr_single(br->cond, cv, sizeof(cv));
                    b->append("if (!FlIsTrue("); b->append(cv); b->append(")) goto _L");
                    b->append_int(next_lbl); b->append(";\n");
                    this->emit_block(br->body, true);
                    b->append("goto _L"); b->append_int(end_lbl); b->append(";\n");
                    b->append("_L"); b->append_int(next_lbl); b->append(": ;\n");
                } else {
                    this->emit_block(br->body, true);
                }
            }
            b->append("_L"); b->append_int(end_lbl); b->append(": ;\n");
            return;
        }
        if (st->kind == STMT_WHILE) {
            int saved_rc = this->cur->repeat_cont_lbl; this->cur->repeat_cont_lbl = 0;
            b->append("while (1) {\n");
            char cv[32];
            this->emit_expr_single(st->expr, cv, sizeof(cv));
            b->append("if (!FlIsTrue("); b->append(cv); b->append(")) break;\n");
            this->emit_block(st->body, true);
            this->cur->repeat_cont_lbl = saved_rc;
            b->append("}\n");
            return;
        }
        if (st->kind == STMT_REPEAT) {
            int saved_rc = this->cur->repeat_cont_lbl;
            int rlbl = this->alloc_lbl_id();
            this->cur->repeat_cont_lbl = rlbl;
            b->append("while (1) {\n");
            int saved_locals = this->cur->local_count;
            this->cur->scope_depth++;
            for (int i = 0; i < st->body->count; ++i) {
                this->emit_stmt(st->body->stmts[i], st->body, i);
            }
            b->append("_R"); b->append_int(rlbl); b->append(": ;\n");
            char cv[32];
            this->emit_expr_single(st->expr, cv, sizeof(cv));
            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
            this->cur->repeat_cont_lbl = saved_rc;
            b->append("if (FlIsTrue("); b->append(cv); b->append(")) break;\n}\n");
            return;
        }
        if (st->kind == STMT_DO) {
            this->emit_block(st->body, true);
            return;
        }
        if (st->kind == STMT_FOR_NUM) {
            char sv[32];
            char ev[32];
            char stv[32];
            this->emit_expr_single(st->start_expr, sv, sizeof(sv));
            this->emit_expr_single(st->stop_expr, ev, sizeof(ev));
            if (st->step_expr) {
                this->emit_expr_single(st->step_expr, stv, sizeof(stv));
            } else {
                snprintf(stv, sizeof(stv), "_t%d", this->alloc_var_id());
                b->append("CVar "); b->append(stv); b->append(" = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = 1};\n");
            }
            int fid = this->alloc_var_id();
            char is_int_v[32];
            char ci_v[32];
            char li_v[32];
            char si_v[32];
            char cf_v[32];
            char lf_v[32];
            char sf_v[32];
            snprintf(is_int_v, sizeof(is_int_v), "_fi%d", fid);
            snprintf(ci_v, sizeof(ci_v), "_fci%d", fid);
            snprintf(li_v, sizeof(li_v), "_fli%d", fid);
            snprintf(si_v, sizeof(si_v), "_fsi%d", fid);
            snprintf(cf_v, sizeof(cf_v), "_fcf%d", fid);
            snprintf(lf_v, sizeof(lf_v), "_flf%d", fid);
            snprintf(sf_v, sizeof(sf_v), "_fsf%d", fid);

            b->append("{\nbool "); b->append(is_int_v); b->append(" = (");
            b->append(sv); b->append(".type_ == VAR_INT && "); b->append(stv); b->append(".type_ == VAR_INT);\n");
            b->append("int64_t "); b->append(ci_v); b->append(" = 0, "); b->append(li_v); b->append(" = 0, "); b->append(si_v); b->append(" = 1;\n");
            b->append("double "); b->append(cf_v); b->append(" = 0.0, "); b->append(lf_v); b->append(" = 0.0, "); b->append(sf_v); b->append(" = 1.0;\n");
            b->append("if ("); b->append(is_int_v); b->append(") {\n");
            b->append("    "); b->append(ci_v); b->append(" = "); b->append(sv); b->append(".data_.i;\n");
            b->append("    "); b->append(si_v); b->append(" = "); b->append(stv); b->append(".data_.i;\n");
            b->append("    if ("); b->append(si_v); b->append(" == 0) FlRaise(_S, \"'for' step is zero\", &fl_spec_hint);\n");
            b->append("    if ("); b->append(ev); b->append(".type_ == VAR_INT) "); b->append(li_v); b->append(" = "); b->append(ev); b->append(".data_.i;\n");
            b->append("    else { if (FlForLimitToInt("); b->append(ev); b->append(".data_.f, "); b->append(si_v); b->append(", &"); b->append(li_v); b->append(")) { "); b->append(ci_v); b->append(" = 1; "); b->append(li_v); b->append(" = 0; "); b->append(si_v); b->append(" = 1; } }\n");
            b->append("} else {\n");
            b->append("    "); b->append(cf_v); b->append(" = ("); b->append(sv); b->append(".type_ == VAR_INT) ? (double)"); b->append(sv); b->append(".data_.i : "); b->append(sv); b->append(".data_.f;\n");
            b->append("    "); b->append(lf_v); b->append(" = ("); b->append(ev); b->append(".type_ == VAR_INT) ? (double)"); b->append(ev); b->append(".data_.i : "); b->append(ev); b->append(".data_.f;\n");
            b->append("    "); b->append(sf_v); b->append(" = ("); b->append(stv); b->append(".type_ == VAR_INT) ? (double)"); b->append(stv); b->append(".data_.i : "); b->append(stv); b->append(".data_.f;\n");
            b->append("    if ("); b->append(sf_v); b->append(" == 0.0) FlRaise(_S, \"'for' step is zero\", &fl_spec_hint);\n");
            b->append("}\n");
            b->append("bool _f_first"); b->append_int(fid); b->append(" = true;\n");
            b->append("while (1) {\n");
            b->append("    if ("); b->append(is_int_v); b->append(") {\n");
            b->append("        if (!_f_first"); b->append_int(fid); b->append(") { if (!FlForIntAdvance(&"); b->append(ci_v); b->append(", "); b->append(si_v); b->append(")) break; }\n");
            b->append("        _f_first"); b->append_int(fid); b->append(" = false;\n");
            b->append("        if (("); b->append(si_v); b->append(" > 0 && "); b->append(ci_v); b->append(" > "); b->append(li_v);
            b->append(") || ("); b->append(si_v); b->append(" < 0 && "); b->append(ci_v); b->append(" < "); b->append(li_v); b->append(")) break;\n");
            b->append("    } else {\n");
            b->append("        if (_f_first"); b->append_int(fid); b->append(") {\n");
            b->append("            _f_first"); b->append_int(fid); b->append(" = false;\n");
            b->append("            if (("); b->append(sf_v); b->append(" > 0.0 && "); b->append(lf_v); b->append(" < "); b->append(cf_v);
            b->append(") || ("); b->append(sf_v); b->append(" < 0.0 && "); b->append(cf_v); b->append(" < "); b->append(lf_v); b->append(")) break;\n");
            b->append("        } else {\n");
            b->append("            "); b->append(cf_v); b->append(" += "); b->append(sf_v); b->append(";\n");
            b->append("            if (("); b->append(sf_v); b->append(" > 0.0 && !("); b->append(cf_v); b->append(" <= "); b->append(lf_v);
            b->append(")) || ("); b->append(sf_v); b->append(" < 0.0 && !("); b->append(cf_v); b->append(" >= "); b->append(lf_v); b->append("))) break;\n");
            b->append("        }\n");
            b->append("    }\n");

            int saved_locals = this->cur->local_count;
            this->cur->scope_depth++;
            bool boxed = this->name_in_nested_func_block(st->body, st->str, false);
            int li = this->add_local(this->cur, st->str, boxed);
            if (boxed) {
                b->append("    CVar *"); b->append(this->cur->locals[li].c_name); b->append(" = FlAllocUpvalueBox(_S, FlInConstInit());\n");
                b->append("    FlStoreUpvalueBox(_S, "); b->append(this->cur->locals[li].c_name); b->append(", ");
                b->append(is_int_v); b->append(" ? (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = "); b->append(ci_v);
                b->append("} : (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = "); b->append(cf_v); b->append("});\n");
            } else {
                b->append("    CVar "); b->append(this->cur->locals[li].c_name); b->append(" = ");
                b->append(is_int_v); b->append(" ? (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = "); b->append(ci_v);
                b->append("} : (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = "); b->append(cf_v); b->append("};\n");
            }
            int saved_rc = this->cur->repeat_cont_lbl; this->cur->repeat_cont_lbl = 0;
            for (int i = 0; i < st->body->count; ++i) {
                this->emit_stmt(st->body->stmts[i], st->body, i);
            }
            this->cur->repeat_cont_lbl = saved_rc;
            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
            b->append("}\n}\n");
            return;
        }
        if (st->kind == STMT_FOR_GEN) {
            char iter_arr[32];
            snprintf(iter_arr, sizeof(iter_arr), "_gi%d", this->alloc_var_id());
            b->append("{\n");
            this->emit_rhs_expand(st->rhs, st->rhs_count, 3, iter_arr);
            b->append("while (1) {\n");
            char call_args[32];
            snprintf(call_args, sizeof(call_args), "_ga%d", this->alloc_var_id());
            char call_ret[32];
            snprintf(call_ret, sizeof(call_ret), "_gr%d", this->alloc_var_id());
            char vals_arr[32];
            snprintf(vals_arr, sizeof(vals_arr), "_gv%d", this->alloc_var_id());
            b->append("    CVar "); b->append(call_args); b->append("[2] = {"); b->append(iter_arr); b->append("[1], "); b->append(iter_arr); b->append("[2]};\n");
            b->append("    CVar "); b->append(call_ret); b->append(" = FlPCall("); b->append(iter_arr); b->append("[0], 2, "); b->append(call_args); b->append(");\n");
            b->append("    CVar "); b->append(vals_arr); b->append("["); b->append_int(st->name_count); b->append("];\n");
            b->append("    FlPExpandTo("); b->append(call_ret); b->append(", "); b->append(vals_arr); b->append(", "); b->append_int(st->name_count); b->append(");\n");
            b->append("    if ("); b->append(vals_arr); b->append("[0].type_ == VAR_NIL) break;\n");
            b->append("    "); b->append(iter_arr); b->append("[2] = "); b->append(vals_arr); b->append("[0];\n");

            int saved_locals = this->cur->local_count;
            this->cur->scope_depth++;
            for (int i = 0; i < st->name_count; ++i) {
                bool boxed = this->name_in_nested_func_block(st->body, st->names[i], false);
                int li = this->add_local(this->cur, st->names[i], boxed);
                if (boxed) {
                    b->append("    CVar *"); b->append(this->cur->locals[li].c_name);
                    b->append(" = FlAllocUpvalueBox(_S, FlInConstInit()); FlStoreUpvalueBox(_S, ");
                    b->append(this->cur->locals[li].c_name); b->append(", "); b->append(vals_arr); b->append("["); b->append_int(i); b->append("]);\n");
                } else {
                    b->append("    CVar "); b->append(this->cur->locals[li].c_name);
                    b->append(" = "); b->append(vals_arr); b->append("["); b->append_int(i); b->append("];\n");
                }
            }
            for (int i = 0; i < st->body->count; ++i) {
                this->emit_stmt(st->body->stmts[i], st->body, i);
            }
            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
            b->append("}\n}\n");
            return;
        }
        if (st->kind == STMT_RETURN) {
            char ret_tmp[32];
            snprintf(ret_tmp, sizeof(ret_tmp), "_ret%d", this->alloc_var_id());
            if (st->rhs_count == 0) {
                b->append("CVar "); b->append(ret_tmp); b->append(" = (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
            } else if (st->rhs_count == 1) {
                char rv[32];
                this->emit_expr_raw(st->rhs[0], rv, sizeof(rv));
                b->append("CVar "); b->append(ret_tmp); b->append(" = "); b->append(rv); b->append(";\n");
            } else {
                char pfx[32][32];
                for (int i = 0; i < st->rhs_count - 1 && i < 32; ++i) {
                    this->emit_expr_single(st->rhs[i], pfx[i], 32);
                }
                char lastv[32];
                this->emit_expr_raw(st->rhs[st->rhs_count - 1], lastv, sizeof(lastv));
                char pfx_arr[32];
                snprintf(pfx_arr, sizeof(pfx_arr), "_rp%d", this->alloc_var_id());
                int pn = st->rhs_count - 1;
                b->append("CVar "); b->append(pfx_arr); b->append("["); b->append_int(pn); b->append("] = {");
                for (int i = 0; i < pn; ++i) {
                    if (i > 0) b->append(", ");
                    b->append(pfx[i]);
                }
                b->append("};\n");
                b->append("CVar "); b->append(ret_tmp); b->append(" = FlCombineMulti(_S, "); b->append_int(pn); b->append(", ");
                b->append(pfx_arr); b->append(", "); b->append(lastv); b->append(");\n");
            }
            for (int i = this->cur->local_count - 1; i >= 0; --i) {
                if (this->cur->locals[i].is_close) {
                    b->append("FakeluaCallClose(_S, ");
                    if (this->cur->locals[i].is_boxed) { b->append("FlLoadUpvalueBox("); b->append(this->cur->locals[i].c_name); b->append(")"); }
                    else { b->append(this->cur->locals[i].c_name); }
                    b->append(");\n");
                }
            }
            b->append("return "); b->append(ret_tmp); b->append(";\n");
            return;
        }
        if (st->kind == STMT_BREAK) {
            b->append("break;\n");
            return;
        }
        if (st->kind == STMT_CONTINUE) {
            if (this->cur->repeat_cont_lbl > 0) { b->append("goto _R"); b->append_int(this->cur->repeat_cont_lbl); b->append(";\n"); }
            else { b->append("continue;\n"); }
            return;
        }
        if (st->kind == STMT_GOTO) {
            int lid = -1;
            for (int k = this->cur->lbl_count - 1; k >= 0; --k) {
                if (strcmp(this->cur->lbl_names[k], st->str) == 0) { lid = this->cur->lbl_ids[k]; break; }
            }
            if (lid >= 0) { b->append("goto __lua_lbl_"); b->append_int(lid); b->append(";\n"); }
            else { b->append("goto __lua_lbl_"); b->append(st->str); b->append(";\n"); }
            return;
        }
        if (st->kind == STMT_LABEL) {
            int lid = -1;
            for (int k = this->cur->lbl_count - 1; k >= 0; --k) {
                if (strcmp(this->cur->lbl_names[k], st->str) == 0) { lid = this->cur->lbl_ids[k]; break; }
            }
            if (lid >= 0) { b->append("__lua_lbl_"); b->append_int(lid); b->append(": ;\n"); }
            else { b->append("__lua_lbl_"); b->append(st->str); b->append(": ;\n"); }
            return;
        }
    }

    void emit_block(AstBlock *block, bool new_scope) {
        StrBuf *b = &this->cur->body;
        int saved_locals = this->cur->local_count;
        int saved_lbls = this->cur->lbl_count;
        if (new_scope) {
            this->cur->scope_depth++;
            b->append("{\n");
        }
        for (int i = 0; i < block->count; ++i) {
            if (block->stmts[i]->kind == STMT_LABEL && this->cur->lbl_count < 64) {
                int idx = this->cur->lbl_count++;
                snprintf(this->cur->lbl_names[idx], 64, "%s", block->stmts[i]->str);
                this->cur->lbl_ids[idx] = this->alloc_lbl_id();
                this->cur->lbl_depths[idx] = this->cur->scope_depth;
            }
        }
        for (int i = 0; i < block->count; ++i) {
            this->emit_stmt(block->stmts[i], block, i);
        }
        this->cur->lbl_count = saved_lbls;
        if (new_scope) {
            for (int i = this->cur->local_count - 1; i >= saved_locals; --i) {
                if (this->cur->locals[i].is_close) {
                    b->append("FakeluaCallClose(_S, ");
                    if (this->cur->locals[i].is_boxed) { b->append("FlLoadUpvalueBox("); b->append(this->cur->locals[i].c_name); b->append(")"); }
                    else { b->append(this->cur->locals[i].c_name); }
                    b->append(");\n");
                }
            }
            b->append("}\n");
            this->cur->scope_depth--;
            this->cur->local_count = saved_locals;
        }
    }

    bool name_in_expr_list(AstExpr **list, int count, const char *name) {
        if (!list || count <= 0) return false;
        for (int i = 0; i < count; ++i) {
            if (this->name_in_nested_func_expr(list[i], name, true)) return true;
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

    void emit_top_level_block(AstBlock *root) {
        if (!root) return;
        StrBuf *b = &this->cur->body;
        int n = root->count;

        // Pass 0: pick up package declaration first so hoisted global functions register under the right package
        for (int i = 0; i < n; ++i) {
            AstStmt *st = root->stmts[i];
            if (st->kind == STMT_PACKAGE && st->str) {
                snprintf(this->pkg_name, sizeof(this->pkg_name), "%s", st->str);
            }
        }

        // Pre-scan labels at top level
        int saved_lbls = this->cur->lbl_count;
        for (int i = 0; i < n; ++i) {
            if (root->stmts[i]->kind == STMT_LABEL && this->cur->lbl_count < 64) {
                int idx = this->cur->lbl_count++;
                snprintf(this->cur->lbl_names[idx], 64, "%s", root->stmts[i]->str);
                this->cur->lbl_ids[idx] = this->alloc_lbl_id();
                this->cur->lbl_depths[idx] = this->cur->scope_depth;
            }
        }

        int *pre_local_func_li = (int *) malloc((size_t) (n > 0 ? n : 1) * sizeof(int));
        bool *hoisted_global_fn = (bool *) calloc((size_t) (n > 0 ? n : 1), sizeof(bool));
        for (int i = 0; i < n; ++i) pre_local_func_li[i] = -1;

        // Pass 1: Pre-declare top-level local functions for same-file mutual recursion / forward visibility
        for (int i = 0; i < n; ++i) {
            AstStmt *st = root->stmts[i];
            if (st->kind == STMT_FUNC && st->is_local && st->str) {
                bool earlier_def = false;
                for (int j = 0; j < i; ++j) {
                    if (this->top_stmt_defines_local(root->stmts[j], st->str)) { earlier_def = true; break; }
                }
                if (!earlier_def) {
                    int li = this->add_local(this->cur, st->str, true);
                    b->append("CVar *"); b->append(this->cur->locals[li].c_name);
                    b->append(" = FlAllocUpvalueBox(_S, FlInConstInit());\n");
                    pre_local_func_li[i] = li;
                }
            }
        }

        // Pass 2: Identify top-level global functions referenced by an earlier top-level statement
        bool any_hoisted = false;
        for (int i = 0; i < n; ++i) {
            AstStmt *st = root->stmts[i];
            if (st->kind == STMT_FUNC && !st->is_local && st->func_target && st->func_target->kind == EXPR_IDENT && st->func_target->sval) {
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

        // Pass 3: If any global function is hoisted, pre-declare preceding STMT_LOCAL vars captured by it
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
                    // Do not pre-declare if shadowed or referenced in its own RHS (e.g. local print = print)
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
                        int li = this->add_local(this->cur, vname, true);
                        if (st->name_attrs && st->name_attrs[k] == 1) this->cur->locals[li].is_const = true;
                        if (st->name_attrs && st->name_attrs[k] == 2) this->cur->locals[li].is_close = true;
                        b->append("CVar *"); b->append(this->cur->locals[li].c_name);
                        b->append(" = FlAllocUpvalueBox(_S, FlInConstInit());\n");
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
                char fv[32];
                this->emit_expr_single(st->func_expr, fv, sizeof(fv));
                if (this->pkg_name[0] != 0) {
                    b->append("FakeluaSetPkgFunc(_S, ");
                    b->append_c_escaped(this->pkg_name, strlen(this->pkg_name));
                    b->append(", ");
                    b->append_c_escaped(st->func_target->sval, (size_t) st->func_target->slen);
                    b->append(", "); b->append(fv); b->append(");\n");
                } else {
                    this->emit_store_target(st->func_target, fv);
                }
            }
        }

        // Pass 4: Emit all top-level statements in order
        for (int i = 0; i < n; ++i) {
            AstStmt *st = root->stmts[i];
            if (hoisted_global_fn[i]) continue;
            if (st->kind == STMT_FUNC && st->is_local && pre_local_func_li[i] >= 0) {
                char fv[32];
                this->emit_expr_single(st->func_expr, fv, sizeof(fv));
                b->append("FlStoreUpvalueBox(_S, ");
                b->append(this->cur->locals[pre_local_func_li[i]].c_name);
                b->append(", "); b->append(fv); b->append(");\n");
                continue;
            }
            if (st->kind == STMT_LOCAL && pre_local_count > 0) {
                bool any_pre = false;
                for (int p = 0; p < pre_local_count; ++p) {
                    if (pre_local_stmt_idx[p] == i) { any_pre = true; break; }
                }
                if (any_pre) {
                    char rhs_arr[32];
                    snprintf(rhs_arr, sizeof(rhs_arr), "_lr%d", this->alloc_var_id());
                    this->emit_rhs_expand(st->rhs, st->rhs_count, st->name_count, rhs_arr);
                    AstBlock tail;
                    tail.stmts = root->stmts + i + 1;
                    tail.count = root->count - (i + 1);
                    tail.cap = tail.count;
                    for (int k = 0; k < st->name_count; ++k) {
                        int found_li = -1;
                        for (int p = 0; p < pre_local_count; ++p) {
                            if (pre_local_stmt_idx[p] == i && pre_local_var_idx[p] == k) { found_li = pre_local_li[p]; break; }
                        }
                        if (found_li >= 0) {
                            b->append("FlStoreUpvalueBox(_S, "); b->append(this->cur->locals[found_li].c_name);
                            b->append(", "); b->append(rhs_arr); b->append("["); b->append_int(k); b->append("]);\n");
                        } else {
                            bool boxed = this->name_in_nested_func_block(&tail, st->names[k], false);
                            int li = this->add_local(this->cur, st->names[k], boxed);
                            if (st->name_attrs && st->name_attrs[k] == 1) this->cur->locals[li].is_const = true;
                            if (st->name_attrs && st->name_attrs[k] == 2) this->cur->locals[li].is_close = true;
                            if (boxed) {
                                b->append("CVar *"); b->append(this->cur->locals[li].c_name);
                                b->append(" = FlAllocUpvalueBox(_S, FlInConstInit()); FlStoreUpvalueBox(_S, ");
                                b->append(this->cur->locals[li].c_name); b->append(", ");
                                b->append(rhs_arr); b->append("["); b->append_int(k); b->append("]);\n");
                            } else {
                                b->append("CVar "); b->append(this->cur->locals[li].c_name);
                                b->append(" = "); b->append(rhs_arr); b->append("["); b->append_int(k); b->append("];\n");
                            }
                        }
                    }
                    continue;
                }
            }
            this->emit_stmt(st, root, i);
        }

        this->cur->lbl_count = saved_lbls;
        free(pre_local_func_li);
        free(hoisted_global_fn);
        if (pre_local_stmt_idx) free(pre_local_stmt_idx);
        if (pre_local_var_idx) free(pre_local_var_idx);
        if (pre_local_li) free(pre_local_li);
    }


    void emit_runtime_preamble(StrBuf *out) {
        out->append_n((const char *) kRtStdHosted_data, (size_t) kRtStdHosted_len);
        out->append("\nenum { kFlJitType = 1, kFlTrackFrame = 1, kFlLuaRecordStmtLine = 0 };\n");
        out->append_n((const char *) kRtFrameTrack_data, (size_t) kRtFrameTrack_len);
        out->append("\n");
        out->append_n((const char *) kRtStrC_data, (size_t) kRtStrC_len);
        out->append("\n");
        out->append_n((const char *) kRtCore_data, (size_t) kRtCore_len);
        out->append(
            "\n"
            "extern CVar FakeluaGetGlobal(State *s, const char *name);\n"
            "extern void FakeluaSetPkgFunc(State *s, const char *pkg, const char *name, CVar val);\n"
            "extern CVar FakeluaGetPkgOrGlobal(State *s, const char *pkg, const char *name);\n"
            "extern void FakeluaCallClose(State *s, CVar v);\n"
            "extern void FakeluaSetGlobal(State *s, const char *name, CVar val);\n"
            "extern bool FakeluaHasMetatable(State *s, VarTable *t);\n"
            "extern CVar FakeluaMetaGetTable(State *s, CVar t, CVar k);\n"
            "extern void FakeluaMetaSetTable(State *s, CVar t, CVar k, CVar v);\n"
            "extern CVar FakeluaMetaArith(State *s, int op, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaUnm(State *s, CVar a);\n"
            "extern CVar FakeluaMetaConcat(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaLen(State *s, CVar a);\n"
            "extern CVar FakeluaMetaEq(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaLt(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaLe(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaCallClosureHost(State *s, CVar cl_var, int argc, const CVar *argv);\n"
            "\n"
            "static inline CVar FlPFirst(CVar v) {\n"
            "    if (v.type_ == VAR_MULTI) { VarMulti *m = v.data_.m; return (m && m->count > 0) ? m->vars[0] : (CVar){.type_ = VAR_NIL}; }\n"
            "    return v;\n"
            "}\n"
            "static inline void FlPExpandTo(CVar v, CVar *dst, int n) {\n"
            "    if (v.type_ == VAR_MULTI) {\n"
            "        VarMulti *m = v.data_.m;\n"
            "        int cnt = m ? (int)m->count : 0;\n"
            "        for (int i = 0; i < n; ++i) dst[i] = (i < cnt) ? m->vars[i] : (CVar){.type_ = VAR_NIL};\n"
            "    } else {\n"
            "        if (n > 0) dst[0] = v;\n"
            "        for (int i = 1; i < n; ++i) dst[i] = (CVar){.type_ = VAR_NIL};\n"
            "    }\n"
            "}\n"
            "static inline CVar FlPGet(CVar t, CVar k) {\n"
            "    if (__builtin_expect(t.type_ == VAR_TABLE && t.data_.t && !FakeluaHasMetatable(_S, t.data_.t), 1)) return FlGetTable(t, k, &fl_spec_hint);\n"
            "    return FakeluaMetaGetTable(_S, t, k);\n"
            "}\n"
            "static inline void FlPSet(CVar t, CVar k, CVar v) {\n"
            "    if (__builtin_expect(t.type_ == VAR_TABLE && t.data_.t && !FakeluaHasMetatable(_S, t.data_.t), 1)) { FlSetTable(t, k, v, &fl_spec_hint); return; }\n"
            "    FakeluaMetaSetTable(_S, t, k, v);\n"
            "}\n"
            "static inline CVar FlPCall(CVar fn, int argc, const CVar *argv) {\n"
            "    if (__builtin_expect(fn.type_ == VAR_CLOSURE, 1)) return FlCallClosureArr(_S, fn, argc, argv, &fl_spec_hint);\n"
            "    return FakeluaCallClosureHost(_S, fn, argc, argv);\n"
            "}\n"
            "static inline CVar FlPAdd(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpAdd(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 1, a, b); }\n"
            "static inline CVar FlPSub(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpSub(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 2, a, b); }\n"
            "static inline CVar FlPMul(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpMul(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 3, a, b); }\n"
            "static inline CVar FlPDiv(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpDiv(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 4, a, b); }\n"
            "static inline CVar FlPIdiv(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpFloorDiv(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 5, a, b); }\n"
            "static inline CVar FlPMod(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpMod(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 6, a, b); }\n"
            "static inline CVar FlPPow(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpPow(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 7, a, b); }\n"
            "static inline CVar FlPUnm(CVar a) { if (__builtin_expect(a.type_ != VAR_TABLE, 1)) return FlOpUnaryMinus(a, &fl_spec_hint); return FakeluaMetaUnm(_S, a); }\n"
            "static inline CVar FlPConcat(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpConcat(a, b, &fl_spec_hint); return FakeluaMetaConcat(_S, a, b); }\n"
            "static inline CVar FlPLen(CVar a) { if (__builtin_expect(a.type_ != VAR_TABLE || !FakeluaHasMetatable(_S, a.data_.t), 1)) return FlOpLen(a, &fl_spec_hint); return FakeluaMetaLen(_S, a); }\n"
            "static inline CVar FlPEq(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE || b.type_ != VAR_TABLE, 1)) return FlOpEq(a, b); return FakeluaMetaEq(_S, a, b); }\n"
            "static inline CVar FlPNe(CVar a, CVar b) { CVar eq = FlPEq(a, b); eq.data_.b = !eq.data_.b; return eq; }\n"
            "static inline CVar FlPLt(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpLt(a, b, &fl_spec_hint); return FakeluaMetaLt(_S, a, b); }\n"
            "static inline CVar FlPLe(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpLe(a, b, &fl_spec_hint); return FakeluaMetaLe(_S, a, b); }\n"
            "\n"
            "void *__fakelua_bind(void *s, void *temp, void *constant, const char *file, void *active_loc, const void *vm_ver, void *lua_frames, int *lua_depth, const void *const_alloc) {\n"
            "    _S = (State *)s; fl_temp_heap = temp; fl_const_heap = constant; fl_lua_file = file;\n"
            "    if (active_loc) { fl_active_loc = (FlLuaLoc *)active_loc; fl_active_base = fl_active_loc; }\n"
            "    if (vm_ver) fl_vm_version = (const uint64_t *)vm_ver;\n"
            "    if (lua_frames) fl_lua_frames = (FlLuaFrame *)lua_frames;\n"
            "    if (lua_depth) fl_lua_depth = lua_depth;\n"
            "    if (const_alloc) fl_const_alloc = (const bool *)const_alloc;\n"
            "    return (void *)0;\n"
            "}\n\n"
        );
    }

    void generate_c_body_only(AstBlock *root, StrBuf *out_protos, StrBuf *out_funcs) {
        CgFuncCtx *chunk = (CgFuncCtx *) calloc(1, sizeof(CgFuncCtx));
        chunk->body.init_cap(4096);
        snprintf(chunk->c_func_name, sizeof(chunk->c_func_name), "%s_chunk_main", this->fn_prefix);
        this->cur = chunk;
        this->emit_top_level_block(root);
        chunk->body.append("__fakelua_init_flag__ = true;\n");
        chunk->body.append("return (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
        this->cur = (CgFuncCtx *) 0;
        if (this->protos.len > 0) out_protos->append_n(this->protos.data, this->protos.len);
        if (this->funcs.len > 0) out_funcs->append_n(this->funcs.data, this->funcs.len);
        out_funcs->append("CVar ");
        out_funcs->append(chunk->c_func_name);
        out_funcs->append("(VarClosure *__cl) {\n    (void)__cl;\n");
        out_funcs->append(chunk->body.data);
        out_funcs->append("}\n");
        chunk->body.destroy();
        if (chunk->locals) free(chunk->locals);
        if (chunk->upvals) free(chunk->upvals);
        free(chunk);
    }

    void generate_c_unit(AstBlock *root, StrBuf *out) {
        // 1. Assemble embedded macro-free C runtime (single source of truth from ../src/compile/)
        out->append_n((const char *) kRtStdHosted_data, (size_t) kRtStdHosted_len);
        out->append("\nenum { kFlJitType = 1, kFlTrackFrame = 1, kFlLuaRecordStmtLine = 0 };\n");
        out->append_n((const char *) kRtFrameTrack_data, (size_t) kRtFrameTrack_len);
        out->append("\n");
        out->append_n((const char *) kRtStrC_data, (size_t) kRtStrC_len);
        out->append("\n");
        out->append_n((const char *) kRtCore_data, (size_t) kRtCore_len);
        out->append("\n");

        // 2. Host extern glue + metatable-aware inline wrappers
        out->append(
            "extern CVar FakeluaGetGlobal(State *s, const char *name);\n"
            "extern void FakeluaSetPkgFunc(State *s, const char *pkg, const char *name, CVar val);\n"
            "extern CVar FakeluaGetPkgOrGlobal(State *s, const char *pkg, const char *name);\n"
            "extern void FakeluaCallClose(State *s, CVar v);\n"
            "extern void FakeluaSetGlobal(State *s, const char *name, CVar val);\n"
            "extern bool FakeluaHasMetatable(State *s, VarTable *t);\n"
            "extern CVar FakeluaMetaGetTable(State *s, CVar t, CVar k);\n"
            "extern void FakeluaMetaSetTable(State *s, CVar t, CVar k, CVar v);\n"
            "extern CVar FakeluaMetaArith(State *s, int op, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaUnm(State *s, CVar a);\n"
            "extern CVar FakeluaMetaConcat(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaLen(State *s, CVar a);\n"
            "extern CVar FakeluaMetaEq(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaLt(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaMetaLe(State *s, CVar a, CVar b);\n"
            "extern CVar FakeluaCallClosureHost(State *s, CVar cl_var, int argc, const CVar *argv);\n"
            "\n"
            "static inline CVar FlPFirst(CVar v) {\n"
            "    if (v.type_ == VAR_MULTI) { VarMulti *m = v.data_.m; return (m && m->count > 0) ? m->vars[0] : (CVar){.type_ = VAR_NIL}; }\n"
            "    return v;\n"
            "}\n"
            "static inline void FlPExpandTo(CVar v, CVar *dst, int n) {\n"
            "    if (v.type_ == VAR_MULTI) {\n"
            "        VarMulti *m = v.data_.m;\n"
            "        int cnt = m ? (int)m->count : 0;\n"
            "        for (int i = 0; i < n; ++i) dst[i] = (i < cnt) ? m->vars[i] : (CVar){.type_ = VAR_NIL};\n"
            "    } else {\n"
            "        if (n > 0) dst[0] = v;\n"
            "        for (int i = 1; i < n; ++i) dst[i] = (CVar){.type_ = VAR_NIL};\n"
            "    }\n"
            "}\n"
            "static inline CVar FlPGet(CVar t, CVar k) {\n"
            "    if (__builtin_expect(t.type_ == VAR_TABLE && t.data_.t && !FakeluaHasMetatable(_S, t.data_.t), 1)) return FlGetTable(t, k, &fl_spec_hint);\n"
            "    return FakeluaMetaGetTable(_S, t, k);\n"
            "}\n"
            "static inline void FlPSet(CVar t, CVar k, CVar v) {\n"
            "    if (__builtin_expect(t.type_ == VAR_TABLE && t.data_.t && !FakeluaHasMetatable(_S, t.data_.t), 1)) { FlSetTable(t, k, v, &fl_spec_hint); return; }\n"
            "    FakeluaMetaSetTable(_S, t, k, v);\n"
            "}\n"
            "static inline CVar FlPCall(CVar fn, int argc, const CVar *argv) {\n"
            "    if (__builtin_expect(fn.type_ == VAR_CLOSURE, 1)) return FlCallClosureArr(_S, fn, argc, argv, &fl_spec_hint);\n"
            "    return FakeluaCallClosureHost(_S, fn, argc, argv);\n"
            "}\n"
            "static inline CVar FlPAdd(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpAdd(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 1, a, b); }\n"
            "static inline CVar FlPSub(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpSub(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 2, a, b); }\n"
            "static inline CVar FlPMul(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpMul(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 3, a, b); }\n"
            "static inline CVar FlPDiv(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpDiv(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 4, a, b); }\n"
            "static inline CVar FlPIdiv(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpFloorDiv(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 5, a, b); }\n"
            "static inline CVar FlPMod(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpMod(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 6, a, b); }\n"
            "static inline CVar FlPPow(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpPow(a, b, &fl_spec_hint); return FakeluaMetaArith(_S, 7, a, b); }\n"
            "static inline CVar FlPUnm(CVar a) { if (__builtin_expect(a.type_ != VAR_TABLE, 1)) return FlOpUnaryMinus(a, &fl_spec_hint); return FakeluaMetaUnm(_S, a); }\n"
            "static inline CVar FlPConcat(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpConcat(a, b, &fl_spec_hint); return FakeluaMetaConcat(_S, a, b); }\n"
            "static inline CVar FlPLen(CVar a) { if (__builtin_expect(a.type_ != VAR_TABLE || !FakeluaHasMetatable(_S, a.data_.t), 1)) return FlOpLen(a, &fl_spec_hint); return FakeluaMetaLen(_S, a); }\n"
            "static inline CVar FlPEq(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE || b.type_ != VAR_TABLE, 1)) return FlOpEq(a, b); return FakeluaMetaEq(_S, a, b); }\n"
            "static inline CVar FlPNe(CVar a, CVar b) { CVar eq = FlPEq(a, b); eq.data_.b = !eq.data_.b; return eq; }\n"
            "static inline CVar FlPLt(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpLt(a, b, &fl_spec_hint); return FakeluaMetaLt(_S, a, b); }\n"
            "static inline CVar FlPLe(CVar a, CVar b) { if (__builtin_expect(a.type_ != VAR_TABLE && b.type_ != VAR_TABLE, 1)) return FlOpLe(a, b, &fl_spec_hint); return FakeluaMetaLe(_S, a, b); }\n"
            "\n"
        );

        // 3. Compile top-level chunk body
        CgFuncCtx *chunk = (CgFuncCtx *) calloc(1, sizeof(CgFuncCtx));
        chunk->body.init_cap(4096);
        strcpy(chunk->c_func_name, "__flcc_chunk_entry");
        this->cur = chunk;
        this->emit_top_level_block(root);
        chunk->body.append("__fakelua_init_flag__ = true;\n");
        chunk->body.append("return (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};\n");
        this->cur = (CgFuncCtx *) 0;

        // 4. Emit bind + prototypes + functions + entry
        out->append(
            "void *__fakelua_bind(void *s, void *temp, void *constant, const char *file, void *active_loc, const void *vm_ver, void *lua_frames, int *lua_depth, const void *const_alloc) {\n"
            "    _S = (State *)s; fl_temp_heap = temp; fl_const_heap = constant; fl_lua_file = file;\n"
            "    if (active_loc) { fl_active_loc = (FlLuaLoc *)active_loc; fl_active_base = fl_active_loc; }\n"
            "    if (vm_ver) fl_vm_version = (const uint64_t *)vm_ver;\n"
            "    if (lua_frames) fl_lua_frames = (FlLuaFrame *)lua_frames;\n"
            "    if (lua_depth) fl_lua_depth = lua_depth;\n"
            "    if (const_alloc) fl_const_alloc = (const bool *)const_alloc;\n"
            "    return (void *)0;\n"
            "}\n\n"
        );
        out->append(this->protos.data);
        out->append("\n");
        out->append(this->funcs.data);
        out->append("CVar __flcc_chunk_entry(VarClosure *__cl) {\n    (void)__cl;\n");
        out->append(chunk->body.data);
        out->append("}\n");

        chunk->body.destroy();
        if (chunk->locals) free(chunk->locals);
        if (chunk->upvals) free(chunk->upvals);
        free(chunk);
    }
};
