// Lua 5.4 AST definitions and arena allocator in FakeCC .cpp dialect.
package main;

// Expression kinds
const int EXPR_NIL = 1;
const int EXPR_BOOL = 2;
const int EXPR_INT = 3;
const int EXPR_FLOAT = 4;
const int EXPR_STRING = 5;
const int EXPR_VARARG = 6;
const int EXPR_IDENT = 7;
const int EXPR_UNARY = 8;
const int EXPR_BINARY = 9;
const int EXPR_INDEX = 10;   // obj[key]
const int EXPR_FIELD = 11;   // obj.name
const int EXPR_CALL = 12;    // fn(args...)
const int EXPR_METHOD = 13;  // obj:name(args...)
const int EXPR_TABLE = 14;   // { fields... }
const int EXPR_FUNC = 15;    // function(params...) body end

// Statement kinds
const int STMT_LOCAL = 1;      // local names = exprs
const int STMT_ASSIGN = 2;     // lhs... = rhs...
const int STMT_EXPR = 3;       // call statement
const int STMT_IF = 4;         // if/elseif/else
const int STMT_WHILE = 5;
const int STMT_REPEAT = 6;
const int STMT_FOR_NUM = 7;    // for var = start, stop [, step] do
const int STMT_FOR_GEN = 8;    // for vars in exprs do
const int STMT_DO = 9;
const int STMT_RETURN = 10;
const int STMT_BREAK = 11;
const int STMT_GOTO = 12;
const int STMT_LABEL = 13;
const int STMT_FUNC = 14;      // [local] function name(...) body end
const int STMT_PACKAGE = 15;   // package "main"
const int STMT_CONTINUE = 16;

// Binary / unary operator tags
const int OP_ADD = 1;
const int OP_SUB = 2;
const int OP_MUL = 3;
const int OP_DIV = 4;
const int OP_IDIV = 5;
const int OP_MOD = 6;
const int OP_POW = 7;
const int OP_CONCAT = 8;
const int OP_EQ = 9;
const int OP_NE = 10;
const int OP_LT = 11;
const int OP_LE = 12;
const int OP_GT = 13;
const int OP_GE = 14;
const int OP_AND = 15;
const int OP_OR = 16;
const int OP_BAND = 17;
const int OP_BOR = 18;
const int OP_BXOR = 19;
const int OP_SHL = 20;
const int OP_SHR = 21;
const int OP_UNM = 22;
const int OP_NOT = 23;
const int OP_LEN = 24;
const int OP_BNOT = 25;

typedef struct AstExpr AstExpr;
typedef struct AstStmt AstStmt;
typedef struct AstBlock AstBlock;

typedef struct AstTableField {
    AstExpr *key;   // NULL for array-style element
    AstExpr *val;
} AstTableField;

typedef struct AstIfBranch {
    AstExpr *cond;  // NULL for final 'else'
    AstBlock *body;
} AstIfBranch;

struct AstBlock {
    AstStmt **stmts;
    int count;
    int cap;
};

struct AstExpr {
    int kind;
    int line;
    bool bval;
    int64_t ival;
    double fval;
    const char *sval;
    int slen;
    int op;
    AstExpr *left;
    AstExpr *right;
    // Call / method
    AstExpr **args;
    int arg_count;
    // Table
    AstTableField *fields;
    int field_count;
    // Function
    const char **params;
    int param_count;
    bool is_vararg;
    AstBlock *body;
};

struct AstStmt {
    int kind;
    int line;
    // Local / for_gen / func params
    const char **names;
    int *name_attrs; // 0=none, 1=const, 2=close
    int name_count;
    // Assign / local / return / for_gen
    AstExpr **lhs;
    int lhs_count;
    AstExpr **rhs;
    int rhs_count;
    // Expr stmt / while / repeat / for_num
    AstExpr *expr;
    AstExpr *start_expr;
    AstExpr *stop_expr;
    AstExpr *step_expr;
    // If branches
    AstIfBranch *branches;
    int branch_count;
    // Body block
    AstBlock *body;
    // Label / goto / package / func name
    const char *str;
    bool is_local;
    bool is_method;
    AstExpr *func_expr;   // for STMT_FUNC: EXPR_FUNC node
    AstExpr *func_target; // for non-local STMT_FUNC: target lvalue
};

typedef struct AstPool {
    void **ptrs;
    int count;
    int cap;
} AstPool;

void ast_pool_init(AstPool *p) {
    p->ptrs = (void **) 0;
    p->count = 0;
    p->cap = 0;
}

void *ast_alloc(AstPool *p, size_t sz) {
    void *m = calloc(1, sz);
    if (p->count >= p->cap) {
        int ncap = p->cap == 0 ? 128 : p->cap * 2;
        p->ptrs = (void **) realloc(p->ptrs, (size_t) ncap * sizeof(void *));
        p->cap = ncap;
    }
    p->ptrs[p->count++] = m;
    return m;
}

void ast_pool_destroy(AstPool *p) {
    for (int i = 0; i < p->count; ++i) free(p->ptrs[i]);
    if (p->ptrs) free(p->ptrs);
    p->ptrs = (void **) 0;
    p->count = 0;
    p->cap = 0;
}

AstExpr *ast_new_expr(AstPool *p, int kind, int line) {
    AstExpr *e = (AstExpr *) ast_alloc(p, sizeof(AstExpr));
    e->kind = kind;
    e->line = line;
    return e;
}

AstStmt *ast_new_stmt(AstPool *p, int kind, int line) {
    AstStmt *s = (AstStmt *) ast_alloc(p, sizeof(AstStmt));
    s->kind = kind;
    s->line = line;
    return s;
}

AstBlock *ast_new_block(AstPool *p) {
    return (AstBlock *) ast_alloc(p, sizeof(AstBlock));
}

void ast_block_push(AstBlock *b, AstStmt *st) {
    if (b->count >= b->cap) {
        int ncap = b->cap == 0 ? 8 : b->cap * 2;
        b->stmts = (AstStmt **) realloc(b->stmts, (size_t) ncap * sizeof(AstStmt *));
        b->cap = ncap;
    }
    b->stmts[b->count++] = st;
}
