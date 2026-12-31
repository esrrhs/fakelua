/* EH-frame adapter (Linux / Windows GCC & LLVM; zero preprocessor directives) */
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
    if (hint != (const FlSpecHint *) 0 && hint->name != (const char *) 0) {
        FakeluaThrowSpec(s, msg, hint->name, fl_lua_file, hint->line);
    } else {
        FakeluaThrowError(s, msg);
    }
}

static inline void FlLocSet(const char *f, int l) {
    (void) f;
    (void) l;
}

static inline void FlLuaPush(const char *func, int line, FlLuaFrame *saved) {
    (void) func;
    (void) line;
    (void) saved;
}

static inline void FlLuaPop(const FlLuaFrame *saved) {
    (void) saved;
}

static inline void FlRegisterFnMapIfNeeded(State *s, const FlLuaFnMap *map, int count, const char *file) {
    if (count > 0) {
        FakeluaRegisterFnMap(s, &fl_lua_loc, map, count, file);
    }
}
