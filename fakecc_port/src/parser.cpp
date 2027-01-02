// Hand-written Lua 5.4 recursive-descent + Pratt expression parser in FakeCC .cpp dialect.
package main;

class Parser {
public:
    Lexer *lex;
    AstPool *pool;
    Token cur;
    Token peek_tok;
    bool has_peek;
    bool has_err;
    char err_msg[256];

    void init(Lexer *l, AstPool *p) {
        this->lex = l;
        this->pool = p;
        this->has_peek = false;
        this->has_err = false;
        this->err_msg[0] = 0;
        this->cur = this->lex->next_token();
    }

    void set_error(const char *msg) {
        if (!this->has_err) {
            this->has_err = true;
            snprintf(this->err_msg, sizeof(this->err_msg), "line %d: %s", this->cur.line, msg);
        }
    }

    Token peek_next() {
        if (!this->has_peek) {
            this->peek_tok = this->lex->next_token();
            this->has_peek = true;
        }
        return this->peek_tok;
    }

    Token advance() {
        Token prev = this->cur;
        if (this->has_peek) {
            this->cur = this->peek_tok;
            this->has_peek = false;
        } else {
            this->cur = this->lex->next_token();
        }
        return prev;
    }

    bool check(int kind) {
        return this->cur.kind == kind;
    }

    bool check_char(int ch) {
        return this->cur.kind == TK_CHAR_BASE + ch;
    }

    bool match(int kind) {
        if (this->cur.kind == kind) {
            this->advance();
            return true;
        }
        return false;
    }

    bool match_char(int ch) {
        if (this->cur.kind == TK_CHAR_BASE + ch) {
            this->advance();
            return true;
        }
        return false;
    }

    void expect(int kind, const char *what) {
        if (this->cur.kind == kind) {
            this->advance();
        } else {
            char buf[128];
            snprintf(buf, sizeof(buf), "expected %s", what);
            this->set_error(buf);
        }
    }

    void expect_char(int ch, const char *what) {
        if (this->cur.kind == TK_CHAR_BASE + ch) {
            this->advance();
        } else {
            char buf[128];
            snprintf(buf, sizeof(buf), "expected %s", what);
            this->set_error(buf);
        }
    }

    const char *expect_ident(const char *what) {
        if (this->cur.kind == TK_IDENT) {
            const char *s = this->cur.text;
            this->advance();
            return s;
        }
        char buf[128];
        snprintf(buf, sizeof(buf), "expected %s", what);
        this->set_error(buf);
        return "_err";
    }

    bool is_block_end() {
        int k = this->cur.kind;
        return k == TK_EOF || k == TK_END || k == TK_ELSE || k == TK_ELSEIF || k == TK_UNTIL;
    }

    // Binary operator precedence table (Lua 5.4 manual 3.4.8)
    int binop_from_tok(int k, int *out_lprec, int *out_rprec) {
        if (k == TK_OR) { *out_lprec = 1; *out_rprec = 1; return OP_OR; }
        if (k == TK_AND) { *out_lprec = 2; *out_rprec = 2; return OP_AND; }
        if (k == TK_EQ) { *out_lprec = 3; *out_rprec = 3; return OP_EQ; }
        if (k == TK_NE) { *out_lprec = 3; *out_rprec = 3; return OP_NE; }
        if (k == TK_LE) { *out_lprec = 3; *out_rprec = 3; return OP_LE; }
        if (k == TK_GE) { *out_lprec = 3; *out_rprec = 3; return OP_GE; }
        if (k == TK_CHAR_BASE + '<') { *out_lprec = 3; *out_rprec = 3; return OP_LT; }
        if (k == TK_CHAR_BASE + '>') { *out_lprec = 3; *out_rprec = 3; return OP_GT; }
        if (k == TK_CHAR_BASE + '|') { *out_lprec = 4; *out_rprec = 4; return OP_BOR; }
        if (k == TK_CHAR_BASE + '~') { *out_lprec = 5; *out_rprec = 5; return OP_BXOR; }
        if (k == TK_CHAR_BASE + '&') { *out_lprec = 6; *out_rprec = 6; return OP_BAND; }
        if (k == TK_SHL) { *out_lprec = 7; *out_rprec = 7; return OP_SHL; }
        if (k == TK_SHR) { *out_lprec = 7; *out_rprec = 7; return OP_SHR; }
        if (k == TK_CONCAT) { *out_lprec = 9; *out_rprec = 8; return OP_CONCAT; } // right-assoc
        if (k == TK_CHAR_BASE + '+') { *out_lprec = 10; *out_rprec = 10; return OP_ADD; }
        if (k == TK_CHAR_BASE + '-') { *out_lprec = 10; *out_rprec = 10; return OP_SUB; }
        if (k == TK_CHAR_BASE + '*') { *out_lprec = 11; *out_rprec = 11; return OP_MUL; }
        if (k == TK_CHAR_BASE + '/') { *out_lprec = 11; *out_rprec = 11; return OP_DIV; }
        if (k == TK_IDIV) { *out_lprec = 11; *out_rprec = 11; return OP_IDIV; }
        if (k == TK_CHAR_BASE + '%') { *out_lprec = 11; *out_rprec = 11; return OP_MOD; }
        if (k == TK_CHAR_BASE + '^') { *out_lprec = 14; *out_rprec = 13; return OP_POW; } // right-assoc
        return 0;
    }

    AstExpr **parse_expr_list(int *out_count) {
        AstExpr **arr = (AstExpr **) 0;
        int cnt = 0;
        int cap = 0;
        while (!this->has_err) {
            AstExpr *e = this->parse_expr(0);
            if (cnt >= cap) {
                int ncap = cap == 0 ? 4 : cap * 2;
                AstExpr **narr = (AstExpr **) ast_alloc(this->pool, (size_t) ncap * sizeof(AstExpr *));
                if (arr) memcpy(narr, arr, (size_t) cnt * sizeof(AstExpr *));
                arr = narr;
                cap = ncap;
            }
            arr[cnt++] = e;
            if (!this->match_char(',')) break;
        }
        *out_count = cnt;
        return arr;
    }

    AstExpr *parse_table_ctor() {
        int line = this->cur.line;
        this->expect_char('{', "'{'");
        AstExpr *t = ast_new_expr(this->pool, EXPR_TABLE, line);
        AstTableField *fields = (AstTableField *) 0;
        int cnt = 0;
        int cap = 0;
        while (!this->has_err && !this->check_char('}') && !this->check(TK_EOF)) {
            AstExpr *key = (AstExpr *) 0;
            AstExpr *val = (AstExpr *) 0;
            if (this->match_char('[')) {
                key = this->parse_expr(0);
                this->expect_char(']', "']'");
                this->expect_char('=', "'='");
                val = this->parse_expr(0);
            } else if (this->check(TK_IDENT) && this->peek_next().kind == TK_CHAR_BASE + '=') {
                Token id = this->advance();
                this->advance(); // '='
                key = ast_new_expr(this->pool, EXPR_STRING, id.line);
                key->sval = id.text;
                key->slen = id.text_len;
                val = this->parse_expr(0);
            } else {
                val = this->parse_expr(0);
            }
            if (cnt >= cap) {
                int ncap = cap == 0 ? 8 : cap * 2;
                AstTableField *nf = (AstTableField *) ast_alloc(this->pool, (size_t) ncap * sizeof(AstTableField));
                if (fields) memcpy(nf, fields, (size_t) cnt * sizeof(AstTableField));
                fields = nf;
                cap = ncap;
            }
            fields[cnt].key = key;
            fields[cnt].val = val;
            cnt++;
            if (!this->match_char(',') && !this->match_char(';')) break;
        }
        this->expect_char('}', "'}'");
        t->fields = fields;
        t->field_count = cnt;
        return t;
    }

    AstExpr *parse_func_body(int line, bool add_self) {
        this->expect_char('(', "'('");
        AstExpr *fn = ast_new_expr(this->pool, EXPR_FUNC, line);
        const char **params = (const char **) 0;
        int cnt = 0;
        int cap = 0;
        if (add_self) {
            cap = 4;
            params = (const char **) ast_alloc(this->pool, (size_t) cap * sizeof(const char *));
            params[cnt++] = "self";
        }
        if (!this->check_char(')')) {
            while (!this->has_err) {
                if (this->match(TK_DOTS)) {
                    fn->is_vararg = true;
                    break;
                }
                const char *pname = this->expect_ident("parameter name");
                if (cnt >= cap) {
                    int ncap = cap == 0 ? 4 : cap * 2;
                    const char **np = (const char **) ast_alloc(this->pool, (size_t) ncap * sizeof(const char *));
                    if (params) memcpy(np, params, (size_t) cnt * sizeof(const char *));
                    params = np;
                    cap = ncap;
                }
                params[cnt++] = pname;
                if (!this->match_char(',')) break;
            }
        }
        this->expect_char(')', "')'");
        fn->params = params;
        fn->param_count = cnt;
        fn->body = this->parse_block();
        this->expect(TK_END, "'end'");
        return fn;
    }

    AstExpr **parse_call_args(int *out_count) {
        if (this->match_char('(')) {
            if (this->match_char(')')) {
                *out_count = 0;
                return (AstExpr **) 0;
            }
            AstExpr **args = this->parse_expr_list(out_count);
            this->expect_char(')', "')'");
            return args;
        }
        if (this->check_char('{')) {
            AstExpr **args = (AstExpr **) ast_alloc(this->pool, sizeof(AstExpr *));
            args[0] = this->parse_table_ctor();
            *out_count = 1;
            return args;
        }
        if (this->check(TK_STRING)) {
            Token t = this->advance();
            AstExpr *s = ast_new_expr(this->pool, EXPR_STRING, t.line);
            s->sval = t.text;
            s->slen = t.text_len;
            AstExpr **args = (AstExpr **) ast_alloc(this->pool, sizeof(AstExpr *));
            args[0] = s;
            *out_count = 1;
            return args;
        }
        this->set_error("expected function arguments");
        *out_count = 0;
        return (AstExpr **) 0;
    }

    AstExpr *parse_primary_expr() {
        int line = this->cur.line;
        if (this->match_char('(')) {
            AstExpr *e = this->parse_expr(0);
            this->expect_char(')', "')'");
            return e;
        }
        if (this->check(TK_IDENT)) {
            Token t = this->advance();
            AstExpr *e = ast_new_expr(this->pool, EXPR_IDENT, line);
            e->sval = t.text;
            e->slen = t.text_len;
            return e;
        }
        this->set_error("unexpected token in expression");
        this->advance();
        return ast_new_expr(this->pool, EXPR_NIL, line);
    }

    AstExpr *parse_suffixed_expr() {
        AstExpr *e = this->parse_primary_expr();
        while (!this->has_err) {
            int line = this->cur.line;
            if (this->match_char('.')) {
                const char *field = this->expect_ident("field name");
                AstExpr *fe = ast_new_expr(this->pool, EXPR_FIELD, line);
                fe->left = e;
                fe->sval = field;
                fe->slen = (int) strlen(field);
                e = fe;
            } else if (this->match_char('[')) {
                AstExpr *idx = this->parse_expr(0);
                this->expect_char(']', "']'");
                AstExpr *ie = ast_new_expr(this->pool, EXPR_INDEX, line);
                ie->left = e;
                ie->right = idx;
                e = ie;
            } else if (this->match_char(':')) {
                const char *mname = this->expect_ident("method name");
                AstExpr *me = ast_new_expr(this->pool, EXPR_METHOD, line);
                me->left = e;
                me->sval = mname;
                me->slen = (int) strlen(mname);
                me->args = this->parse_call_args(&me->arg_count);
                e = me;
            } else if (this->check_char('(') || this->check_char('{') || this->check(TK_STRING)) {
                AstExpr *ce = ast_new_expr(this->pool, EXPR_CALL, line);
                ce->left = e;
                ce->args = this->parse_call_args(&ce->arg_count);
                e = ce;
            } else {
                break;
            }
        }
        return e;
    }

    AstExpr *parse_simple_expr() {
        int line = this->cur.line;
        if (this->match(TK_NIL)) return ast_new_expr(this->pool, EXPR_NIL, line);
        if (this->match(TK_TRUE)) {
            AstExpr *e = ast_new_expr(this->pool, EXPR_BOOL, line);
            e->bval = true;
            return e;
        }
        if (this->match(TK_FALSE)) {
            AstExpr *e = ast_new_expr(this->pool, EXPR_BOOL, line);
            e->bval = false;
            return e;
        }
        if (this->check(TK_INT)) {
            Token t = this->advance();
            AstExpr *e = ast_new_expr(this->pool, EXPR_INT, line);
            e->ival = t.ival;
            return e;
        }
        if (this->check(TK_FLOAT)) {
            Token t = this->advance();
            AstExpr *e = ast_new_expr(this->pool, EXPR_FLOAT, line);
            e->fval = t.fval;
            return e;
        }
        if (this->check(TK_STRING)) {
            Token t = this->advance();
            AstExpr *e = ast_new_expr(this->pool, EXPR_STRING, line);
            e->sval = t.text;
            e->slen = t.text_len;
            return e;
        }
        if (this->match(TK_DOTS)) {
            return ast_new_expr(this->pool, EXPR_VARARG, line);
        }
        if (this->check_char('{')) {
            return this->parse_table_ctor();
        }
        if (this->match(TK_FUNCTION)) {
            return this->parse_func_body(line, false);
        }
        return this->parse_suffixed_expr();
    }

    AstExpr *parse_expr(int min_prec) {
        int line = this->cur.line;
        AstExpr *lhs = (AstExpr *) 0;
        // Unary operators (precedence 12 in Lua 5.4, below '^' = 14)
        int uop = 0;
        if (this->match_char('-')) uop = OP_UNM;
        else if (this->match(TK_NOT)) uop = OP_NOT;
        else if (this->match_char('#')) uop = OP_LEN;
        else if (this->match_char('~')) uop = OP_BNOT;

        if (uop != 0) {
            AstExpr *sub = this->parse_expr(12);
            if (uop == OP_UNM && sub && sub->kind == EXPR_FLOAT && sub->fval == 9223372036854775808.0) {
                AstExpr *ie = ast_new_expr(this->pool, EXPR_INT, line);
                ie->ival = (-9223372036854775807LL - 1LL);
                lhs = ie;
            } else {
                AstExpr *ue = ast_new_expr(this->pool, EXPR_UNARY, line);
                ue->op = uop;
                ue->left = sub;
                lhs = ue;
            }
        } else {
            lhs = this->parse_simple_expr();
        }

        while (!this->has_err) {
            int lprec = 0;
            int rprec = 0;
            int bop = this->binop_from_tok(this->cur.kind, &lprec, &rprec);
            if (bop == 0 || lprec < min_prec) break;
            int op_line = this->cur.line;
            this->advance();
            AstExpr *rhs = this->parse_expr(rprec + 1);
            AstExpr *be = ast_new_expr(this->pool, EXPR_BINARY, op_line);
            be->op = bop;
            be->left = lhs;
            be->right = rhs;
            lhs = be;
        }
        return lhs;
    }

    AstStmt *parse_if_stmt() {
        int line = this->cur.line;
        this->expect(TK_IF, "'if'");
        AstStmt *st = ast_new_stmt(this->pool, STMT_IF, line);
        AstIfBranch *brs = (AstIfBranch *) 0;
        int cnt = 0;
        int cap = 0;

        while (!this->has_err) {
            AstExpr *cond = this->parse_expr(0);
            this->expect(TK_THEN, "'then'");
            AstBlock *body = this->parse_block();
            if (cnt >= cap) {
                int ncap = cap == 0 ? 4 : cap * 2;
                AstIfBranch *nb = (AstIfBranch *) ast_alloc(this->pool, (size_t) ncap * sizeof(AstIfBranch));
                if (brs) memcpy(nb, brs, (size_t) cnt * sizeof(AstIfBranch));
                brs = nb;
                cap = ncap;
            }
            brs[cnt].cond = cond;
            brs[cnt].body = body;
            cnt++;
            if (!this->match(TK_ELSEIF)) break;
        }
        if (this->match(TK_ELSE)) {
            AstBlock *ebody = this->parse_block();
            if (cnt >= cap) {
                int ncap = cap == 0 ? 4 : cap * 2;
                AstIfBranch *nb = (AstIfBranch *) ast_alloc(this->pool, (size_t) ncap * sizeof(AstIfBranch));
                if (brs) memcpy(nb, brs, (size_t) cnt * sizeof(AstIfBranch));
                brs = nb;
                cap = ncap;
            }
            brs[cnt].cond = (AstExpr *) 0;
            brs[cnt].body = ebody;
            cnt++;
        }
        this->expect(TK_END, "'end'");
        st->branches = brs;
        st->branch_count = cnt;
        return st;
    }

    AstStmt *parse_for_stmt() {
        int line = this->cur.line;
        this->expect(TK_FOR, "'for'");
        const char *first = this->expect_ident("loop variable");
        if (this->match_char('=')) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_FOR_NUM, line);
            st->str = first;
            st->start_expr = this->parse_expr(0);
            this->expect_char(',', "','");
            st->stop_expr = this->parse_expr(0);
            if (this->match_char(',')) {
                st->step_expr = this->parse_expr(0);
            }
            this->expect(TK_DO, "'do'");
            st->body = this->parse_block();
            this->expect(TK_END, "'end'");
            return st;
        }
        AstStmt *st = ast_new_stmt(this->pool, STMT_FOR_GEN, line);
        const char **names = (const char **) ast_alloc(this->pool, 4 * sizeof(const char *));
        int cnt = 0;
        int cap = 4;
        names[cnt++] = first;
        while (this->match_char(',')) {
            const char *nm = this->expect_ident("loop variable");
            if (cnt >= cap) {
                int ncap = cap * 2;
                const char **nn = (const char **) ast_alloc(this->pool, (size_t) ncap * sizeof(const char *));
                memcpy(nn, names, (size_t) cnt * sizeof(const char *));
                names = nn;
                cap = ncap;
            }
            names[cnt++] = nm;
        }
        this->expect(TK_IN, "'in'");
        st->names = names;
        st->name_count = cnt;
        st->rhs = this->parse_expr_list(&st->rhs_count);
        this->expect(TK_DO, "'do'");
        st->body = this->parse_block();
        this->expect(TK_END, "'end'");
        return st;
    }

    AstStmt *parse_local_stmt() {
        int line = this->cur.line;
        this->expect(TK_LOCAL, "'local'");
        if (this->match(TK_FUNCTION)) {
            const char *fname = this->expect_ident("function name");
            AstStmt *st = ast_new_stmt(this->pool, STMT_FUNC, line);
            st->is_local = true;
            st->str = fname;
            st->func_expr = this->parse_func_body(line, false);
            return st;
        }
        AstStmt *st = ast_new_stmt(this->pool, STMT_LOCAL, line);
        const char **names = (const char **) 0;
        int *attrs = (int *) 0;
        int cnt = 0;
        int cap = 0;
        while (!this->has_err) {
            const char *nm = this->expect_ident("local variable name");
            int attr = 0;
            if (this->match_char('<')) {
                const char *an = this->expect_ident("attribute");
                this->expect_char('>', "'>'");
                if (strcmp(an, "const") == 0) attr = 1;
                else if (strcmp(an, "close") == 0) attr = 2;
                else this->set_error("unknown variable attribute");
            }
            if (cnt >= cap) {
                int ncap = cap == 0 ? 4 : cap * 2;
                const char **nn = (const char **) ast_alloc(this->pool, (size_t) ncap * sizeof(const char *));
                int *na = (int *) ast_alloc(this->pool, (size_t) ncap * sizeof(int));
                if (names) memcpy(nn, names, (size_t) cnt * sizeof(const char *));
                if (attrs) memcpy(na, attrs, (size_t) cnt * sizeof(int));
                names = nn;
                attrs = na;
                cap = ncap;
            }
            names[cnt] = nm;
            attrs[cnt] = attr;
            cnt++;
            if (!this->match_char(',')) break;
        }
        st->names = names;
        st->name_attrs = attrs;
        st->name_count = cnt;
        if (this->match_char('=')) {
            st->rhs = this->parse_expr_list(&st->rhs_count);
        }
        return st;
    }

    AstStmt *parse_func_stmt() {
        int line = this->cur.line;
        this->expect(TK_FUNCTION, "'function'");
        const char *base = this->expect_ident("function name");
        AstExpr *target = ast_new_expr(this->pool, EXPR_IDENT, line);
        target->sval = base;
        target->slen = (int) strlen(base);
        bool is_method = false;
        while (this->match_char('.')) {
            const char *fld = this->expect_ident("field name");
            AstExpr *fe = ast_new_expr(this->pool, EXPR_FIELD, this->cur.line);
            fe->left = target;
            fe->sval = fld;
            fe->slen = (int) strlen(fld);
            target = fe;
        }
        if (this->match_char(':')) {
            const char *mname = this->expect_ident("method name");
            AstExpr *fe = ast_new_expr(this->pool, EXPR_FIELD, this->cur.line);
            fe->left = target;
            fe->sval = mname;
            fe->slen = (int) strlen(mname);
            target = fe;
            is_method = true;
        }
        AstStmt *st = ast_new_stmt(this->pool, STMT_FUNC, line);
        st->is_local = false;
        st->is_method = is_method;
        st->func_target = target;
        if (target->kind == EXPR_IDENT) st->str = target->sval;
        st->func_expr = this->parse_func_body(line, is_method);
        return st;
    }

    AstStmt *parse_stmt() {
        while (this->match_char(';')) {}
        if (this->is_block_end()) return (AstStmt *) 0;
        int line = this->cur.line;

        // fakelua extension: package "Pkg" | package("Pkg") | package = "Pkg"
        if (this->check(TK_IDENT) && this->cur.text_len == 7 &&
            memcmp(this->cur.text, "package", 7) == 0) {
            int nk = this->peek_next().kind;
            if (nk == TK_STRING) {
                this->advance();
                Token pkg = this->advance();
                AstStmt *st = ast_new_stmt(this->pool, STMT_PACKAGE, line);
                st->str = pkg.text;
                return st;
            }
            if (nk == TK_CHAR_BASE + '(') {
                this->advance(); // package
                this->advance(); // '('
                if (this->check(TK_STRING)) {
                    Token pkg = this->advance();
                    this->expect_char(')', "')'");
                    AstStmt *st = ast_new_stmt(this->pool, STMT_PACKAGE, line);
                    st->str = pkg.text;
                    return st;
                }
                this->set_error("expected package name string");
                return ast_new_stmt(this->pool, STMT_PACKAGE, line);
            }
            if (nk == TK_CHAR_BASE + '=') {
                this->advance(); // package
                this->advance(); // '='
                if (this->check(TK_STRING)) {
                    Token pkg = this->advance();
                    AstStmt *st = ast_new_stmt(this->pool, STMT_PACKAGE, line);
                    st->str = pkg.text;
                    return st;
                }
                this->set_error("expected package name string");
                return ast_new_stmt(this->pool, STMT_PACKAGE, line);
            }
        }

        if (this->check(TK_IF)) return this->parse_if_stmt();
        if (this->check(TK_LOCAL)) return this->parse_local_stmt();
        if (this->check(TK_FUNCTION)) return this->parse_func_stmt();
        if (this->check(TK_FOR)) return this->parse_for_stmt();

        if (this->match(TK_WHILE)) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_WHILE, line);
            st->expr = this->parse_expr(0);
            this->expect(TK_DO, "'do'");
            st->body = this->parse_block();
            this->expect(TK_END, "'end'");
            return st;
        }
        if (this->match(TK_REPEAT)) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_REPEAT, line);
            st->body = this->parse_block();
            this->expect(TK_UNTIL, "'until'");
            st->expr = this->parse_expr(0);
            return st;
        }
        if (this->match(TK_DO)) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_DO, line);
            st->body = this->parse_block();
            this->expect(TK_END, "'end'");
            return st;
        }
        if (this->match(TK_RETURN)) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_RETURN, line);
            if (!this->is_block_end() && !this->check_char(';')) {
                st->rhs = this->parse_expr_list(&st->rhs_count);
            }
            this->match_char(';');
            return st;
        }
        if (this->match(TK_BREAK)) {
            return ast_new_stmt(this->pool, STMT_BREAK, line);
        }
        if (this->cur.kind == TK_IDENT && this->cur.text_len == 8 && memcmp(this->cur.text, "continue", 8) == 0) {
            int nk = this->peek_next().kind;
            if (nk != TK_CHAR_BASE + '=' && nk != TK_CHAR_BASE + ',' && nk != TK_CHAR_BASE + '(' &&
                nk != TK_CHAR_BASE + '.' && nk != TK_CHAR_BASE + ':' && nk != TK_CHAR_BASE + '[' &&
                nk != TK_CHAR_BASE + '{' && nk != TK_STRING) {
                this->advance();
                return ast_new_stmt(this->pool, STMT_CONTINUE, line);
            }
        }
        if (this->match(TK_GOTO)) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_GOTO, line);
            st->str = this->expect_ident("label name");
            return st;
        }
        if (this->match(TK_DBCOLON)) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_LABEL, line);
            st->str = this->expect_ident("label name");
            this->expect(TK_DBCOLON, "'::'");
            return st;
        }

        // Expression statement (call) or assignment list
        AstExpr *first = this->parse_suffixed_expr();
        if (this->check_char('=') || this->check_char(',')) {
            AstStmt *st = ast_new_stmt(this->pool, STMT_ASSIGN, line);
            AstExpr **lhs = (AstExpr **) ast_alloc(this->pool, 4 * sizeof(AstExpr *));
            int cnt = 0;
            int cap = 4;
            lhs[cnt++] = first;
            while (this->match_char(',')) {
                AstExpr *nx = this->parse_suffixed_expr();
                if (cnt >= cap) {
                    int ncap = cap * 2;
                    AstExpr **nl = (AstExpr **) ast_alloc(this->pool, (size_t) ncap * sizeof(AstExpr *));
                    memcpy(nl, lhs, (size_t) cnt * sizeof(AstExpr *));
                    lhs = nl;
                    cap = ncap;
                }
                lhs[cnt++] = nx;
            }
            this->expect_char('=', "'='");
            st->lhs = lhs;
            st->lhs_count = cnt;
            st->rhs = this->parse_expr_list(&st->rhs_count);
            if (!this->has_err && cnt != st->rhs_count) {
                bool last_multi = false;
                if (st->rhs_count > 0) {
                    int lk = st->rhs[st->rhs_count - 1]->kind;
                    last_multi = (lk == EXPR_CALL || lk == EXPR_METHOD || lk == EXPR_VARARG);
                }
                if (!(last_multi && cnt > st->rhs_count)) {
                    char msg[128];
                    snprintf(msg, sizeof(msg), "assign stmt var count %d not match exp count %d", cnt, st->rhs_count);
                    this->set_error(msg);
                }
            }
            return st;
        }

        AstStmt *st = ast_new_stmt(this->pool, STMT_EXPR, line);
        st->expr = first;
        return st;
    }

    AstBlock *parse_block() {
        AstBlock *b = ast_new_block(this->pool);
        while (!this->has_err && !this->is_block_end()) {
            AstStmt *st = this->parse_stmt();
            if (!st) break;
            ast_block_push(b, st);
            if (st->kind == STMT_RETURN) break;
        }
        return b;
    }
};
