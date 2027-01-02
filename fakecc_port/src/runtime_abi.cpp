// Binary-ABI-compatible definitions matching ../src/compile/c_runtime_cov.h
// and ../src/compile/runtime/frame_track.h, plus growable StrBuf helper.
package main;

// Embedded runtime symbols generated into build/embedded_runtime.cpp
extern const unsigned char kRtStdHosted_data[];
extern const int kRtStdHosted_len;
extern const unsigned char kRtFrameTrack_data[];
extern const int kRtFrameTrack_len;
extern const unsigned char kRtStrC_data[];
extern const int kRtStrC_len;
extern const unsigned char kRtCore_data[];
extern const int kRtCore_len;

typedef struct State State;

typedef struct VarString {
    int size_;
    uint32_t hash_;
    char data_[0];
} VarString;

typedef struct VarTable VarTable;
typedef struct VarMulti VarMulti;
typedef struct VarClosure VarClosure;

// 16-byte SysV-ABI-identical CVar (bytes 0..7 = type_/flag_, bytes 8..15 = raw_ in INTEGER class,
// matching c_runtime_cov.h's union { bool; int64_t; double; pointers } data_).
typedef struct CVar {
    int type_;
    int flag_;
    int64_t raw_;
} CVar;

bool cvar_b(CVar v) { return (v.raw_ & 1) != 0; }
int64_t cvar_i(CVar v) { return v.raw_; }
double cvar_f(CVar v) {
    double d = 0.0;
    memcpy(&d, &v.raw_, 8);
    return d;
}
VarString *cvar_s(CVar v) { return (VarString *) (uintptr_t) v.raw_; }
VarTable *cvar_t(CVar v) { return (VarTable *) (uintptr_t) v.raw_; }
VarMulti *cvar_m(CVar v) { return (VarMulti *) (uintptr_t) v.raw_; }
VarClosure *cvar_cl(CVar v) { return (VarClosure *) (uintptr_t) v.raw_; }

CVar cvar_from_s(VarString *s) { CVar v; v.type_ = VAR_STRING; v.flag_ = 0; v.raw_ = (int64_t) (uintptr_t) s; return v; }
CVar cvar_from_t(VarTable *t) { CVar v; v.type_ = VAR_TABLE; v.flag_ = 0; v.raw_ = (int64_t) (uintptr_t) t; return v; }
CVar cvar_from_m(VarMulti *m) { CVar v; v.type_ = VAR_MULTI; v.flag_ = 0; v.raw_ = (int64_t) (uintptr_t) m; return v; }
CVar cvar_from_cl(VarClosure *cl) { CVar v; v.type_ = VAR_CLOSURE; v.flag_ = 0; v.raw_ = (int64_t) (uintptr_t) cl; return v; }

typedef struct VarClosure {
    void *func_ptr;
    int upvalue_count;
    int expected_arg_count;
    bool is_vararg;
    const char *code_str;
    CVar *upvalues[0];
} VarClosure;

typedef struct VarEntry {
    CVar key;
    CVar val;
    uint32_t hash;
} VarEntry;

typedef struct TableNode {
    VarEntry entry;
    uint32_t next;
    uint32_t active_pos;
} TableNode;

typedef CVar (*SpecGetFn)(VarTable *tbl, CVar k, bool *finish);
typedef void (*SpecSetFn)(VarTable *tbl, CVar k, CVar v, bool *finish);

struct VarTable {
    uint32_t count_;
    uint32_t bucket_count_;
    TableNode *nodes_;
    uint32_t *active_list_;
    VarEntry quick_data_[8];
    uint32_t free_list_idx_;
    void *spec;
    SpecGetFn spec_get;
    SpecSetFn spec_set;
    CVar *spec_keys;
    CVar *spec_vals;
    uint32_t spec_count;
    uint32_t seq_len_valid_;
    int64_t seq_len_;
    CVar *arr_;
    uint32_t arr_size_;
    uint32_t arr_cap_;
};

typedef struct VarMulti {
    uint32_t count;
    CVar vars[0];
} VarMulti;

typedef struct FlHeapSlot {
    char *curr;
    char *end;
} FlHeapSlot;

typedef struct FlCallCache {
    uint64_t version;
    void *target;
    int expected_args;
    uint8_t kind;
    uint8_t is_vararg;
} FlCallCache;

typedef struct FlLuaLoc {
    const char *file;
    int line;
} FlLuaLoc;

typedef struct FlLuaFrame {
    const char *file;
    int line;
    const char *func;
} FlLuaFrame;

typedef struct FlLuaFnMap {
    const void *addr;
    const char *lua_name;
    int line;
    int dispatcher;
} FlLuaFnMap;

const int VAR_NIL = 0;
const int VAR_BOOL = 1;
const int VAR_INT = 2;
const int VAR_FLOAT = 3;
const int VAR_STRING = 4;
const int VAR_STRINGID = 5;
const int VAR_TABLE = 6;
const int VAR_MULTI = 7;
const int VAR_CLOSURE = 8;

const int CONST_FLAG = 0x1;
const int kMaxFunctionInputParams = 32;
const int FL_CONST_BOX_FLAG = 0x2;
const int kFlLuaStackMax = 256;

// Growable string buffer in FakeCC .cpp class style
class StrBuf {
public:
    char *data;
    size_t len;
    size_t cap;

    void init() {
        this->cap = 256;
        this->len = 0;
        this->data = (char *) malloc(this->cap);
        this->data[0] = 0;
    }

    void init_cap(size_t initial_cap) {
        if (initial_cap < 64) initial_cap = 64;
        this->cap = initial_cap;
        this->len = 0;
        this->data = (char *) malloc(this->cap);
        this->data[0] = 0;
    }

    void destroy() {
        if (this->data) {
            free(this->data);
            this->data = (char *) 0;
        }
        this->len = 0;
        this->cap = 0;
    }

    void ensure(size_t extra) {
        size_t need = this->len + extra + 1;
        if (need <= this->cap) return;
        size_t new_cap = this->cap ? this->cap : 256;
        while (new_cap < need) new_cap *= 2;
        this->data = (char *) realloc(this->data, new_cap);
        this->cap = new_cap;
    }

    void push_char(char c) {
        this->ensure(1);
        this->data[this->len++] = c;
        this->data[this->len] = 0;
    }

    void append_n(const char *s, size_t n) {
        if (n == 0) return;
        this->ensure(n);
        memcpy(this->data + this->len, s, n);
        this->len += n;
        this->data[this->len] = 0;
    }

    void append(const char *s) {
        if (!s) return;
        this->append_n(s, strlen(s));
    }

    void append_int(int64_t v) {
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "%lld", (long long) v);
        if (n > 0) this->append_n(buf, (size_t) n);
    }

    void append_c_escaped(const char *s, size_t n) {
        this->push_char('"');
        for (size_t i = 0; i < n; ++i) {
            unsigned char c = (unsigned char) s[i];
            if (c == '\\') this->append("\\\\");
            else if (c == '"') this->append("\\\"");
            else if (c == '\n') this->append("\\n");
            else if (c == '\r') this->append("\\r");
            else if (c == '\t') this->append("\\t");
            else if (c >= 32 && c < 127) this->push_char((char) c);
            else {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\%03o", (unsigned int) c);
                this->append(esc);
            }
        }
        this->push_char('"');
    }
};

// DJB2 32-bit string hash (matches c_runtime_cov.h FlHashString exactly)
uint32_t fl_hash_bytes(const char *s, int len) {
    uint32_t h = 5381u;
    for (int i = 0; i < len; ++i) {
        h = ((h << 5) + h) + (uint8_t) s[i];
    }
    if (h == 0) h = 1u;
    return h;
}

CVar flcc_nil(void) {
    CVar v;
    v.type_ = VAR_NIL;
    v.flag_ = 0;
    v.raw_ = 0;
    return v;
}

CVar flcc_bool(bool b) {
    CVar v;
    v.type_ = VAR_BOOL;
    v.flag_ = 0;
    v.raw_ = b ? 1 : 0;
    return v;
}

CVar flcc_int(int64_t i) {
    CVar v;
    v.type_ = VAR_INT;
    v.flag_ = 0;
    v.raw_ = i;
    return v;
}

CVar flcc_float(double f) {
    CVar v;
    v.type_ = VAR_FLOAT;
    v.flag_ = 0;
    v.raw_ = 0;
    memcpy(&v.raw_, &f, 8);
    return v;
}

bool fl_is_truthy(CVar v) {
    if (v.type_ == VAR_NIL) return false;
    if (v.type_ == VAR_BOOL) return cvar_b(v);
    return true;
}

CVar fl_unwrap_single(CVar v) {
    if (v.type_ == VAR_MULTI) {
        VarMulti *m = cvar_m(v);
        if (!m || m->count == 0) return flcc_nil();
        return m->vars[0];
    }
    return v;
}
