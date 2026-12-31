/* Frame-tracking adapter (TCC / WASM / Apple LLVM / FakeCC; zero preprocessor directives) */
typedef struct State State;

static State *_S = (State *) 0;
static void *fl_temp_heap = (void *) 0;
static void *fl_const_heap = (void *) 0;
static const bool fl_const_alloc_false = false;
static const bool *fl_const_alloc = &fl_const_alloc_false;
static bool __fakelua_init_flag__ = false;

typedef struct FlSpecHint {
    const char *name;
    int line;
} FlSpecHint;

static const FlSpecHint fl_spec_hint = { (const char *) 0, 0 };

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

enum { kFlLuaStackMax = 256 };

static const char *fl_lua_file = "";
static FlLuaLoc fl_lua_loc = { (const char *) 0, 0 };
static FlLuaLoc *fl_active_loc = &fl_lua_loc;
static FlLuaLoc *fl_active_base = &fl_lua_loc;
static FlLuaFrame *fl_lua_frames = (FlLuaFrame *) 0;
static int *fl_lua_depth = (int *) 0;
static const uint64_t fl_vm_version_zero = 0;
static const uint64_t *fl_vm_version = &fl_vm_version_zero;

extern void FakeluaThrowError(State *s, const char *msg);
extern void FakeluaThrowSpec(State *s, const char *msg, const char *spec_name, const char *spec_file, int spec_line);
extern void FakeluaRegisterFnMap(State *s, const void *owner, const FlLuaFnMap *map, int count, const char *file);

static inline void FlRaise(State *s, const char *msg, const FlSpecHint *hint) {
    (void) hint;
    FakeluaThrowError(s, msg);
}

static inline void FlLocSet(const char *f, int l) {
    if (!kFlLuaRecordStmtLine) return;
    if (fl_lua_frames && fl_lua_depth && *fl_lua_depth > 0) {
        int top = *fl_lua_depth - 1;
        if (top >= kFlLuaStackMax) top = kFlLuaStackMax;
        fl_active_loc = (FlLuaLoc *) &fl_lua_frames[top];
    }
    fl_active_loc->file = f;
    fl_active_loc->line = l;
}

static inline void FlLuaPush(const char *func, int line, FlLuaFrame *saved) {
    if (!fl_lua_frames || !fl_lua_depth) return;
    int d = *fl_lua_depth;
    if (d < 0) d = 0;
    int idx = d < kFlLuaStackMax ? d : kFlLuaStackMax;
    FlLuaFrame *fr = &fl_lua_frames[idx];
    if (__builtin_expect(!!(d >= kFlLuaStackMax), 0) && saved) {
        *saved = *fr;
    }
    fr->file = fl_lua_file;
    fr->line = line;
    fr->func = func;
    *fl_lua_depth = d + 1;
    fl_active_loc = (FlLuaLoc *) fr;
}

static inline void FlLuaPop(const FlLuaFrame *saved) {
    if (!fl_lua_frames || !fl_lua_depth) return;
    int d = *fl_lua_depth - 1;
    if (d < 0) d = 0;
    *fl_lua_depth = d;
    if (__builtin_expect(!!(d >= kFlLuaStackMax), 0) && saved) {
        fl_lua_frames[kFlLuaStackMax] = *saved;
    }
    if (d > 0) {
        int top = d - 1;
        if (top >= kFlLuaStackMax) top = kFlLuaStackMax;
        fl_active_loc = (FlLuaLoc *) &fl_lua_frames[top];
    } else {
        fl_active_loc = fl_active_base;
    }
}

static inline void FlRegisterFnMapIfNeeded(State *s, const FlLuaFnMap *map, int count, const char *file) {
    (void) s;
    (void) map;
    (void) count;
    (void) file;
}
