

typedef struct VarString {
    int size_;
    uint32_t hash_;
    char data_[0];
} VarString;

typedef struct VarTable VarTable;
typedef struct VarMulti VarMulti;
typedef struct VarClosure VarClosure;

typedef struct CVar {
    int type_;
    int flag_;

    union {
        bool b;
        int64_t i;
        double f;
        VarString *s;
        VarTable *t;
        VarMulti *m;
        VarClosure *cl;
    } data_;
} CVar;

typedef struct VarClosure {
    void *func_ptr;
    int upvalue_count;
    int expected_arg_count;
    bool is_vararg;
    const char *code_str;
    CVar *upvalues[0];
} VarClosure;

// 编译期断言：确保 CVar 大小为 16 字节
typedef char check_cvar_size[sizeof(CVar) == 16 ? 1 : -1];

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

struct VarTable;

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
    /* 连续整数键前缀长度（# 运算符结果）的缓存。seq_len_valid_ == 0 代表缓存无效，
       需要重算——因此把 VarTable 整体清零的分配路径天然落在安全的重算分支上。 */
    uint32_t seq_len_valid_;
    int64_t seq_len_;
    /* 数组部分：整数键 1..arr_size_ 只存放在 arr_ 中（允许 nil 空洞），哈希部分不含 [1, arr_size_+1]
       范围内的整数键。arr_size_ 只增不减，遍历时偏移保持稳定。spec 表不使用数组部分。
       哈希部分写满时按 Lua 的规则（整数键占用率 > 50%）把整数键迁入数组，见 FlArrTryResize。 */
    CVar *arr_;
    uint32_t arr_size_;
    uint32_t arr_cap_;
};


enum {
    VAR_NIL = 0,
    VAR_BOOL = 1,
    VAR_INT = 2,
    VAR_FLOAT = 3,
    VAR_STRING = 4,
    VAR_STRINGID = 5,
    VAR_TABLE = 6,
    VAR_MULTI = 7,
    VAR_CLOSURE = 8,
};

// CVar flag bits: 第 0 位表示该变量为只读（const），不可修改其值或表字段。
// __fakelua_init_flag__：false=仍在 __fakelua_init（可填充 const 表）；true=init 已结束。
// init 期间 NEWTABLE/SET_TABLE 创建的表直接打 CONST_FLAG（整棵树，含嵌套）；
// SETTABLE 仅在 init 结束后才因 CONST_FLAG 抛错，以便构造器写字段。
enum {
    CONST_FLAG = 0x1,
    kMaxFunctionInputParams = 32,
    FL_CONST_BOX_FLAG = 0x2,
};

static inline bool FlInConstInit(void) {
    return !__fakelua_init_flag__ || *fl_const_alloc;
}

static inline void FlCheckConstTable(CVar t, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!((t.flag_ & CONST_FLAG) && !FlInConstInit()), 0)) {
        FlRaise(_S, "attempt to modify a const table", __fl_hint);
    }
}

/* 探测整数键 k 是否存在且值非 nil。查找逻辑与 FlGetTableInt 一致，但直接作用于
   VarTable*，供序列长度计算与缓存维护复用。必须查 spec：特化表的 1..n 只在
   spec 里，不在 quick/nodes。以前从 spec_count 起扫，等于把字段个数当成 #。 */
static inline bool FlTableHasIntKey(VarTable *t, int64_t k) {
    if (t->spec_get) {
        CVar key_cvar;
        key_cvar.type_ = VAR_INT;
        key_cvar.flag_ = 0;
        key_cvar.data_.i = k;
        bool __finish = false;
        CVar __r = t->spec_get(t, key_cvar, &__finish);
        if (__finish) return __r.type_ != VAR_NIL;
    }
    if ((uint64_t) k - 1 < (uint64_t) t->arr_size_) {
        return t->arr_[k - 1].type_ != VAR_NIL;
    }
    if (t->spec_count > 0 && t->spec_keys && t->spec_vals) {
        uint32_t i;
        for (i = 0; i < t->spec_count; ++i) {
            if (t->spec_keys[i].type_ == VAR_INT && t->spec_keys[i].data_.i == k && t->spec_vals[i].type_ != VAR_NIL) {
                return true;
            }
        }
    }
    if (__builtin_expect(!!(t->bucket_count_ == 0), 1)) {
        uint32_t i;
        for (i = 0; i < t->count_; ++i) {
            if (t->quick_data_[i].key.type_ == VAR_INT && t->quick_data_[i].key.data_.i == k && t->quick_data_[i].val.type_ != VAR_NIL) {
                return true;
            }
        }
        return false;
    } else {
        uint32_t h = (uint32_t) (k ^ (k >> 32));
        uint32_t mask = t->bucket_count_ - 1;
        TableNode *curr = &t->nodes_[h & mask];
        while (1) {
            if (curr->entry.key.type_ == VAR_INT && curr->entry.key.data_.i == k && curr->entry.val.type_ != VAR_NIL) {
                return true;
            }
            if (curr->next == 0xFFFFFFFF) return false;
            curr = &t->nodes_[curr->next];
        }
    }
}

/* 从 base 起向上数连续存在的整数键，返回前缀长度。*/
static inline int64_t FlSeqScanFrom(VarTable *t, int64_t base) {
    while (base < FL_INT64_MAX && FlTableHasIntKey(t, base + 1)) {
        base++;
    }
    return base;
}

/* 带 spec 的表字段布局在构造期固定且规模很小，不参与缓存，每次直接重算。*/
static inline bool FlSeqCacheable(VarTable *t) {
    return t->spec == 0 && t->spec_count == 0;
}

static inline int64_t FlGetTableSeqLen(VarTable *t) {
    if (!t) return 0;
    if (__builtin_expect(!!(!FlSeqCacheable(t)), 0)) {
        /* spec_count 是特化字段总数（含字符串键），不是数组前缀。从 0 起扫。 */
        return FlSeqScanFrom(t, 0);
    }
    if (__builtin_expect(!!(t->seq_len_valid_ != 0), 1)) {
        return t->seq_len_;
    }
    t->seq_len_ = FlSeqScanFrom(t, 0);
    t->seq_len_valid_ = 1;
    return t->seq_len_;
}

/* 在整数键写入完成后同步序列长度缓存。缓存无效时什么都不做，交由下一次
   FlGetTableSeqLen 懒重算——这保证漏挂钩的写入路径只会退化性能而不会算错长度。
   本函数对同一次写入重复调用是幂等的。 */
static inline void FlSeqNoteIntSet(VarTable *t, int64_t k, bool is_nil) {
    if (!t || t->seq_len_valid_ == 0) return;
    if (__builtin_expect(!!(!FlSeqCacheable(t)), 0)) {
        t->seq_len_valid_ = 0;
        return;
    }
    if (is_nil) {
        /* t[k] 变为 nil，前缀在 k-1 处截断；1..k-1 都还在，故新长度恰为 k-1。*/
        if (k >= 1 && k <= t->seq_len_) {
            t->seq_len_ = k - 1;
        }
        return;
    }
    /* 只有正好补上 t[len+1] 才会延长前缀，随后继续吸收先前写入的更高键。*/
    if (t->seq_len_ < FL_INT64_MAX && k == t->seq_len_ + 1) {
        t->seq_len_ = FlSeqScanFrom(t, k);
    }
}

/* NativeObject Wrap 惰性快照：pairs/GET_TABLE_ENTRY 读 spec_count 前调用。非 Native 表 no-op。 */
extern void FlEnsureNativeSpecSnapshot(VarTable *t);

static inline void FlEnsureNativeSpecSnapshotInline(VarTable *t) {
    if (__builtin_expect(!!(t != 0 && t->spec != 0), 0)) {
        FlEnsureNativeSpecSnapshot(t);
    }
}

static inline uint32_t FlTableSize(const VarTable *t) {
    return t->count_ + t->spec_count + t->arr_size_;
}

typedef struct VarMulti {
    uint32_t count;
    CVar vars[0];
} VarMulti;

typedef struct FlHeapSlot {
    char *curr;
    char *end;
} FlHeapSlot;

extern void *FakeluaAlloc(State *s, size_t size, bool is_const);

static inline void *FlFastAlloc(State *state, size_t size, bool is_const) {
    FlHeapSlot *hs = (is_const || FlInConstInit()) ? (FlHeapSlot *) fl_const_heap : (FlHeapSlot *) fl_temp_heap;
    if (__builtin_expect(!!(hs != 0), 1)) {
        size_t aligned_size = (size + 15) & ~(size_t) 15;
        char *c = hs->curr;
        if (__builtin_expect(!!(c != 0 && aligned_size >= size && hs->end >= c && (size_t) (hs->end - c) >= aligned_size), 1)) {
            hs->curr = c + aligned_size;
            return (void *) c;
        }
    }
    return FakeluaAlloc(state, size, is_const);
}

static inline CVar FlAllocMulti(State *state, uint32_t count) {
    VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + count * sizeof(CVar), FlInConstInit());
    m->count = count;
    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = m;
    return res;
}

// 设置 multi-value 的元素，避免链接 inter::SetMultiCVarElement（Windows TCC 找不到符号）
static inline void FlSetMultiCVarElement(CVar multi, int idx, CVar val) {
    VarMulti *m = multi.data_.m;
    if (idx >= 0 && idx < (int) m->count) {
        m->vars[idx] = val;
    }
}


// Apple arm64 的 Clang 在降低 va_arg(ap, CVar) 时会崩溃，因为 CVar 是 16 字节结构体。
// 改为把实参收进复合字面量数组，避免按值从可变参数读取 CVar。
static inline CVar FlMakeMultiFromArray(State *state, uint32_t count, const CVar *vals) {
    VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + count * sizeof(CVar), FlInConstInit());
    m->count = count;
    for (uint32_t i = 0; i < count; ++i) {
        m->vars[i] = vals[i];
    }
    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = m;
    return res;
}


static inline CVar FlCombineMulti(State *state, uint32_t prefix_count, const CVar *prefix_vars, CVar last) {
    uint32_t last_count = 1;
    const CVar *last_vars = &last;
    if (last.type_ == VAR_MULTI) {
        VarMulti *m = last.data_.m;
        last_count = m->count;
        last_vars = m->vars;
    }

    uint32_t total_count = prefix_count + last_count;
    VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + total_count * sizeof(CVar), FlInConstInit());
    m->count = total_count;

    for (uint32_t i = 0; i < prefix_count; ++i) {
        if (prefix_vars[i].type_ == VAR_MULTI) {
            m->vars[i] = prefix_vars[i].data_.m->count > 0 ? prefix_vars[i].data_.m->vars[0] : (CVar) {VAR_NIL};
        } else {
            m->vars[i] = prefix_vars[i];
        }
    }
    for (uint32_t i = 0; i < last_count; ++i) {
        m->vars[prefix_count + i] = last_vars[i];
    }

    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = m;
    return res;
}

static inline CVar FlUnboxMulti(CVar v, uint32_t idx) {
    if (__builtin_expect(!!(v.type_ != VAR_MULTI), 1)) {
        return (idx == 0) ? v : (CVar) {VAR_NIL};
    }
    VarMulti *m = v.data_.m;
    return (idx < m->count) ? m->vars[idx] : (CVar) {VAR_NIL};
}

static inline CVar FlSliceMulti(State *state, CVar v, uint32_t start_idx) {
    if (v.type_ != VAR_MULTI) {
        return (start_idx == 0) ? v : (CVar) {VAR_NIL};
    }
    VarMulti *m = v.data_.m;
    if (start_idx >= m->count) {
        return (CVar) {VAR_NIL};
    }
    uint32_t count = m->count - start_idx;
    VarMulti *nm = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + count * sizeof(CVar), FlInConstInit());
    nm->count = count;
    for (uint32_t i = 0; i < count; ++i) {
        nm->vars[i] = m->vars[start_idx + i];
    }
    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = nm;
    return res;
}

/* 2^63：精确 double，也是第一个无法放入 int64 的整数。
 * (double)FL_INT64_MAX 会向上舍入成这个值，因此不能用 <= (double)FL_INT64_MAX。 */
static const double FL_INT64_FLOAT_EXCL = 9223372036854775808.0;

static inline int FlDoubleFitsInt64(double d, int64_t *out) {
    double ip;
    if (d != d) return 0;
    if (modf(d, &ip) != 0.0) return 0;
    if (ip < (double) FL_INT64_MIN || ip >= FL_INT64_FLOAT_EXCL) return 0;
    *out = (int64_t) ip;
    return 1;
}

static inline CVar FlNormalizeTableKey(CVar key) {
    if (key.type_ == VAR_FLOAT) {
        int64_t i;
        if (FlDoubleFitsInt64(key.data_.f, &i)) {
            key.type_ = VAR_INT;
            key.data_.i = i;
        }
    }
    return key;
}

extern void *FakeluaAlloc(State *s, size_t size, bool is_const);

typedef struct FlCallCache {
    uint64_t version;
    void *target;
    int expected_args;
    uint8_t kind;
    uint8_t is_vararg;
} FlCallCache;

extern CVar FakeluaCallByName(State *s, int jit_type, const char *name, int arg_num, ...);
extern CVar FakeluaCallByNameCached(State *s, int jit_type, const char *name, FlCallCache *cache, int arg_num, ...);
extern CVar FakeluaCallNativeCached(State *s, const void *native_entry_ptr, int arg_num, CVar *args);
extern CVar FakeluaAllocMultiCVar(State *s, int count);
extern void FakeluaSetMultiCVarElement(CVar *multi, int idx, CVar val);
extern CVar FlEvalLoadClosure(State *state, VarClosure *cl, int arg_num, const CVar *args);
extern CVar FakeluaInterpCall(State *state, VarClosure *cl, int arg_num, const CVar *args);
extern CVar FakeluaPromoteConstBoxValue(State *state, CVar val);
extern int FakeluaJitContextPush(State *s, int jit);
extern void FakeluaJitContextPop(State *s, int prev);
extern void FakeluaRegisterLuaLoc(State *s, int jit_type, FlLuaLoc *loc);
extern int GetLogLevel(State *s);
extern void FakeluaLogLua(State *s, int level, CVar msg, const char *file, int line, const char *func);

static inline CVar *FlAllocUpvalueBox(State *state, bool is_const) {
    CVar *box = (CVar *) FlFastAlloc(state, sizeof(CVar), is_const);
    box->type_ = VAR_NIL;
    box->flag_ = is_const ? FL_CONST_BOX_FLAG : 0;
    box->data_.i = 0;
    return box;
}

static inline CVar FlLoadUpvalueBox(const CVar *box) {
    CVar v = *box;
    v.flag_ &= ~FL_CONST_BOX_FLAG;
    return v;
}

static inline void FlStoreUpvalueBox(State *state, CVar *box, CVar v) {
    if (__builtin_expect(!!((box->flag_ & FL_CONST_BOX_FLAG) != 0), 0)) {
        if (!FlInConstInit()) {
            v = FakeluaPromoteConstBoxValue(state, v);
        }
        v.flag_ |= FL_CONST_BOX_FLAG;
    }
    *box = v;
}

// 闭包 code_str 后端标记（0 保留给原生 C++ 闭包）：
//   JIT_TCC(0)->4, JIT_GCC(1)->2, JIT_INTERP(2)->1, JIT_WASM(3)->5, JIT_LLVM(4)->3
static inline const char *FlClosureTagForJit(int jt) {
    return (const char *) (uintptr_t) (jt == 0 ? 4 : (jt == 1 ? 2 : (jt == 2 ? 1 : (jt == 3 ? 5 : (jt == 4 ? 3 : 6)))));
}

// Apple arm64 的 Clang 19 降低 va_arg 时会崩溃，指针类型的 va_arg 也会。
// 上值指针改为经复合字面量数组传入，避免在生成的 C 里使用 va_arg。
static inline CVar FlMakeClosureFromArray(State *state, void *func_ptr, int upvalue_count, int expected_arg_count, int is_vararg, CVar *const *upvalues) {
    bool is_const = FlInConstInit();
    VarClosure *cl = (VarClosure *) FlFastAlloc(state, sizeof(VarClosure) + upvalue_count * sizeof(CVar *), is_const);
    cl->func_ptr = func_ptr;
    cl->upvalue_count = upvalue_count;
    cl->expected_arg_count = expected_arg_count;
    cl->is_vararg = is_vararg;
    cl->code_str = FlClosureTagForJit(kFlJitType);
    for (int i = 0; i < upvalue_count; ++i) {
        cl->upvalues[i] = upvalues[i];
    }
    CVar res;
    res.type_ = VAR_CLOSURE;
    res.flag_ = 0;
    res.data_.cl = cl;
    if (__builtin_expect(!!(is_const), 0)) {
        res.flag_ = CONST_FLAG;
        res = FakeluaPromoteConstBoxValue(state, res);
    }
    return res;
}


static inline CVar FlMakeClosure0(State *state, void *func_ptr, int expected_arg_count, int is_vararg) {
    bool is_const = FlInConstInit();
    VarClosure *cl = (VarClosure *) FlFastAlloc(state, sizeof(VarClosure), is_const);
    cl->func_ptr = func_ptr;
    cl->upvalue_count = 0;
    cl->expected_arg_count = expected_arg_count;
    cl->is_vararg = is_vararg;
    cl->code_str = FlClosureTagForJit(kFlJitType);
    CVar res;
    res.type_ = VAR_CLOSURE;
    res.flag_ = 0;
    res.data_.cl = cl;
    if (__builtin_expect(!!(is_const), 0)) {
        res.flag_ = CONST_FLAG;
        res = FakeluaPromoteConstBoxValue(state, res);
    }
    return res;
}

static inline CVar FlMakeClosure1(State *state, void *func_ptr, int expected_arg_count, int is_vararg, CVar *up0) {
    bool is_const = FlInConstInit();
    VarClosure *cl = (VarClosure *) FlFastAlloc(state, sizeof(VarClosure) + sizeof(CVar *), is_const);
    cl->func_ptr = func_ptr;
    cl->upvalue_count = 1;
    cl->expected_arg_count = expected_arg_count;
    cl->is_vararg = is_vararg;
    cl->code_str = FlClosureTagForJit(kFlJitType);
    cl->upvalues[0] = up0;
    CVar res;
    res.type_ = VAR_CLOSURE;
    res.flag_ = 0;
    res.data_.cl = cl;
    if (__builtin_expect(!!(is_const), 0)) {
        res.flag_ = CONST_FLAG;
        res = FakeluaPromoteConstBoxValue(state, res);
    }
    return res;
}

static inline CVar FlCallClosureArr(State *state, CVar cl_var, int arg_num, const CVar *raw_args, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(cl_var.type_ != VAR_CLOSURE), 0)) {
        FlRaise(state, "attempt to call a non-function value", __fl_hint);
    }
    // 与 FakeluaCallByName 一致：先拦超限，再读 varargs。
    // raw_arg_arr 只有 32 槽，arg_num>32 会栈缓冲溢出。
    if (__builtin_expect(!!(arg_num < 0 || arg_num > (int) kMaxFunctionInputParams), 0)) {
        FlRaise(state, "too many arguments", __fl_hint);
    }

    CVar raw_arg_arr[kMaxFunctionInputParams];
    for (int i = 0; i < arg_num; ++i) {
        raw_arg_arr[i] = raw_args[i];
    }

    VarClosure *cl = cl_var.data_.cl;
    void *addr = cl->func_ptr;
    if (__builtin_expect(!!(addr == 0), 0)) {
        return FlEvalLoadClosure(state, cl, arg_num, arg_num > 0 ? raw_arg_arr : 0);
    }
    if (__builtin_expect(!!(cl->code_str != FlClosureTagForJit(kFlJitType) && cl->code_str != 0), 0)) {
        FlRaise(state, "cross-backend closure call is not allowed", __fl_hint);
    }
    const bool is_vararg = cl->is_vararg;
    const int expected_arg_count = cl->expected_arg_count;
    const int fixed_arg_count = is_vararg ? (expected_arg_count > 0 ? expected_arg_count - 1 : 0) : expected_arg_count;
    // 形参个数也要限：下面按 expected_arg_count 往 temp_arg_arr（定长 32）里写，
    // 声明了超过上限的形参会栈缓冲溢出（与 vm.cpp 的 CallByNameImpl 一致）。
    if (__builtin_expect(!!(expected_arg_count < 0 || expected_arg_count > (int) kMaxFunctionInputParams), 0)) {
        FlRaise(state, "too many arguments", __fl_hint);
    }

    const CVar *arg_arr = 0;
    const bool last_is_multi = (arg_num > 0 && raw_arg_arr[arg_num - 1].type_ == VAR_MULTI);
    CVar temp_arg_arr[kMaxFunctionInputParams];
    if (__builtin_expect(!!(!is_vararg && arg_num == expected_arg_count && !last_is_multi), 1)) {
        arg_arr = raw_arg_arr;
    } else {
        CVar flat_args_buf[kMaxFunctionInputParams];
        int flat_count = 0;
        for (int i = 0; i < arg_num; ++i) {
            if (i == arg_num - 1 && raw_arg_arr[i].type_ == VAR_MULTI) {
                VarMulti *m = raw_arg_arr[i].data_.m;
                const int extra = m ? (int) m->count : 0;
                if (flat_count + extra > (int) kMaxFunctionInputParams) {
                    FlRaise(state, "too many arguments", __fl_hint);
                }
                if (m) {
                    for (uint32_t j = 0; j < m->count; ++j) {
                        flat_args_buf[flat_count++] = m->vars[j];
                    }
                }
            } else if (raw_arg_arr[i].type_ == VAR_MULTI) {
                VarMulti *m = raw_arg_arr[i].data_.m;
                if (flat_count >= (int) kMaxFunctionInputParams) {
                    FlRaise(state, "too many arguments", __fl_hint);
                }
                flat_args_buf[flat_count++] = (m && m->count > 0) ? m->vars[0] : (CVar) {VAR_NIL};
            } else {
                if (flat_count >= (int) kMaxFunctionInputParams) {
                    FlRaise(state, "too many arguments", __fl_hint);
                }
                flat_args_buf[flat_count++] = raw_arg_arr[i];
            }
        }

        if (__builtin_expect(!!(is_vararg), 0)) {
            for (int i = 0; i < fixed_arg_count; ++i) {
                temp_arg_arr[i] = i < flat_count ? flat_args_buf[i] : (CVar) {VAR_NIL};
            }
            const int vararg_count = flat_count - fixed_arg_count;
            VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + (vararg_count > 0 ? vararg_count : 0) * sizeof(CVar), FlInConstInit());
            m->count = vararg_count > 0 ? vararg_count : 0;
            for (int i = 0; i < vararg_count; ++i) {
                m->vars[i] = flat_args_buf[fixed_arg_count + i];
            }
            CVar vararg_cvar;
            vararg_cvar.type_ = VAR_MULTI;
            vararg_cvar.flag_ = 0;
            vararg_cvar.data_.m = m;
            temp_arg_arr[fixed_arg_count] = vararg_cvar;
        } else {
            for (int i = 0; i < expected_arg_count; ++i) {
                temp_arg_arr[i] = i < flat_count ? flat_args_buf[i] : (CVar) {VAR_NIL};
            }
        }
        arg_arr = temp_arg_arr;
    }

    switch (expected_arg_count) {
        case 0: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *))(addr))(cl);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 1: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar))(addr))(cl, arg_arr[0]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 2: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 3: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 4: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 5: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 6: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 7: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 8: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 9: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 10: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 11: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 12: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 13: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 14: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 15: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 16: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 17: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 18: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 19: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 20: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 21: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 22: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 23: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 24: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 25: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 26: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24], arg_arr[25]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 27: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24], arg_arr[25], arg_arr[26]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 28: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24], arg_arr[25], arg_arr[26], arg_arr[27]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 29: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24], arg_arr[25], arg_arr[26], arg_arr[27], arg_arr[28]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 30: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24], arg_arr[25], arg_arr[26], arg_arr[27], arg_arr[28], arg_arr[29]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 31: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24], arg_arr[25], arg_arr[26], arg_arr[27], arg_arr[28], arg_arr[29], arg_arr[30]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        case 32: {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(addr))(cl, arg_arr[0], arg_arr[1], arg_arr[2], arg_arr[3], arg_arr[4], arg_arr[5], arg_arr[6], arg_arr[7], arg_arr[8], arg_arr[9], arg_arr[10], arg_arr[11], arg_arr[12], arg_arr[13], arg_arr[14], arg_arr[15], arg_arr[16], arg_arr[17], arg_arr[18], arg_arr[19], arg_arr[20], arg_arr[21], arg_arr[22], arg_arr[23], arg_arr[24], arg_arr[25], arg_arr[26], arg_arr[27], arg_arr[28], arg_arr[29], arg_arr[30], arg_arr[31]);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
        default:
            FlRaise(state, "FlCallClosure: expected_arg_count out of range", __fl_hint);
            return (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};
    }
}

static inline CVar FlCallClosure0(State *state, CVar cl_var , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(cl_var.type_ == VAR_CLOSURE), 1)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (__builtin_expect(!!(addr != 0 && !cl->is_vararg && cl->expected_arg_count == 0 && (cl->code_str == FlClosureTagForJit(kFlJitType) || cl->code_str == 0)), 1)) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *))(addr))(cl);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureArr(state, cl_var, 0, (const CVar *) 0, __fl_hint);
}


static inline CVar FlCallClosure1(State *state, CVar cl_var, CVar a0 , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(cl_var.type_ == VAR_CLOSURE), 1)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (__builtin_expect(!!(addr != 0 && !cl->is_vararg && cl->expected_arg_count == 1 && a0.type_ != VAR_MULTI && (cl->code_str == FlClosureTagForJit(kFlJitType) || cl->code_str == 0)), 1)) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar))(addr))(cl, a0);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureArr(state, cl_var, 1, (const CVar[]){a0}, __fl_hint);
}


static inline CVar FlCallClosure2(State *state, CVar cl_var, CVar a0, CVar a1 , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(cl_var.type_ == VAR_CLOSURE), 1)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (__builtin_expect(!!(addr != 0 && !cl->is_vararg && cl->expected_arg_count == 2 && a0.type_ != VAR_MULTI && a1.type_ != VAR_MULTI &&
                   (cl->code_str == FlClosureTagForJit(kFlJitType) || cl->code_str == 0)), 1)) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar))(addr))(cl, a0, a1);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureArr(state, cl_var, 2, (const CVar[]){a0, a1}, __fl_hint);
}


static inline CVar FlCallClosure3(State *state, CVar cl_var, CVar a0, CVar a1, CVar a2 , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(cl_var.type_ == VAR_CLOSURE), 1)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (__builtin_expect(!!(addr != 0 && !cl->is_vararg && cl->expected_arg_count == 3 && a0.type_ != VAR_MULTI && a1.type_ != VAR_MULTI && a2.type_ != VAR_MULTI &&
                   (cl->code_str == FlClosureTagForJit(kFlJitType) || cl->code_str == 0)), 1)) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar))(addr))(cl, a0, a1, a2);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureArr(state, cl_var, 3, (const CVar[]){a0, a1, a2}, __fl_hint);
}


static inline CVar FlCallNamed0(State *state, const char *name, FlCallCache *cache) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 0)) {
            return FakeluaCallNativeCached(state, cache->target, 0, 0);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 0) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *))(cache->target))(0);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 0);
}

static inline CVar FlCallNamed1(State *state, const char *name, FlCallCache *cache, CVar a0) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 1)) {
            CVar __fl_args[1] = {a0};
            return FakeluaCallNativeCached(state, cache->target, 1, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 1) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar))(cache->target))((VarClosure *) 0, a0);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 1, a0);
}

static inline CVar FlCallNamed2(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 2)) {
            CVar __fl_args[2] = {a0, a1};
            return FakeluaCallNativeCached(state, cache->target, 2, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 2) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 2, a0, a1);
}

static inline CVar FlCallNamed3(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 3)) {
            CVar __fl_args[3] = {a0, a1, a2};
            return FakeluaCallNativeCached(state, cache->target, 3, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 3) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 3, a0, a1, a2);
}

static inline CVar FlCallNamed4(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 4)) {
            CVar __fl_args[4] = {a0, a1, a2, a3};
            return FakeluaCallNativeCached(state, cache->target, 4, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 4) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 4, a0, a1, a2, a3);
}

static inline CVar FlCallNamed5(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 5)) {
            CVar __fl_args[5] = {a0, a1, a2, a3, a4};
            return FakeluaCallNativeCached(state, cache->target, 5, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 5) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 5, a0, a1, a2, a3, a4);
}

static inline CVar FlCallNamed6(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI) && (a5.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 6)) {
            CVar __fl_args[6] = {a0, a1, a2, a3, a4, a5};
            return FakeluaCallNativeCached(state, cache->target, 6, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 6) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4, a5);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 6, a0, a1, a2, a3, a4, a5);
}

static inline CVar FlCallNamed7(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI) && (a5.type_ != VAR_MULTI) && (a6.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 7)) {
            CVar __fl_args[7] = {a0, a1, a2, a3, a4, a5, a6};
            return FakeluaCallNativeCached(state, cache->target, 7, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 7) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4, a5, a6);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 7, a0, a1, a2, a3, a4, a5, a6);
}

static inline CVar FlCallNamed8(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6, CVar a7) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI) && (a5.type_ != VAR_MULTI) && (a6.type_ != VAR_MULTI) && (a7.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 8)) {
            CVar __fl_args[8] = {a0, a1, a2, a3, a4, a5, a6, a7};
            return FakeluaCallNativeCached(state, cache->target, 8, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 8) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4, a5, a6, a7);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 8, a0, a1, a2, a3, a4, a5, a6, a7);
}

static inline CVar FlCallNamed9(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6, CVar a7, CVar a8) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI) && (a5.type_ != VAR_MULTI) && (a6.type_ != VAR_MULTI) && (a7.type_ != VAR_MULTI) && (a8.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 9)) {
            CVar __fl_args[9] = {a0, a1, a2, a3, a4, a5, a6, a7, a8};
            return FakeluaCallNativeCached(state, cache->target, 9, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 9) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4, a5, a6, a7, a8);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 9, a0, a1, a2, a3, a4, a5, a6, a7, a8);
}

static inline CVar FlCallNamed10(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6, CVar a7, CVar a8, CVar a9) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI) && (a5.type_ != VAR_MULTI) && (a6.type_ != VAR_MULTI) && (a7.type_ != VAR_MULTI) && (a8.type_ != VAR_MULTI) && (a9.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 10)) {
            CVar __fl_args[10] = {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9};
            return FakeluaCallNativeCached(state, cache->target, 10, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 10) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 10, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9);
}

static inline CVar FlCallNamed11(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6, CVar a7, CVar a8, CVar a9, CVar a10) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI) && (a5.type_ != VAR_MULTI) && (a6.type_ != VAR_MULTI) && (a7.type_ != VAR_MULTI) && (a8.type_ != VAR_MULTI) && (a9.type_ != VAR_MULTI) && (a10.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 11)) {
            CVar __fl_args[11] = {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10};
            return FakeluaCallNativeCached(state, cache->target, 11, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 11) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 11, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10);
}

static inline CVar FlCallNamed12(State *state, const char *name, FlCallCache *cache, CVar a0, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6, CVar a7, CVar a8, CVar a9, CVar a10, CVar a11) {
    if (__builtin_expect(!!(cache->version == *fl_vm_version && ((a0.type_ != VAR_MULTI) && (a1.type_ != VAR_MULTI) && (a2.type_ != VAR_MULTI) && (a3.type_ != VAR_MULTI) && (a4.type_ != VAR_MULTI) && (a5.type_ != VAR_MULTI) && (a6.type_ != VAR_MULTI) && (a7.type_ != VAR_MULTI) && (a8.type_ != VAR_MULTI) && (a9.type_ != VAR_MULTI) && (a10.type_ != VAR_MULTI) && (a11.type_ != VAR_MULTI))), 1)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 12)) {
            CVar __fl_args[12] = {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11};
            return FakeluaCallNativeCached(state, cache->target, 12, __fl_args);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 12) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar))(cache->target))((VarClosure *) 0, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, kFlJitType, name, cache, 12, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11);
}

static inline bool FlIsTrue(CVar v) {
    return __builtin_expect(!!(v.type_ != VAR_NIL), 1) && (v.type_ != VAR_BOOL || v.data_.b);
}

static inline uint32_t FlHashString(const char *str, int len) {
    uint32_t hash = 5381;
    int i;
    for (i = 0; i < len; ++i) {
        hash = ((hash << 5) + hash) + (uint8_t) str[i];
    }
    if (hash == 0) {
        hash = 1;
    }
    return hash;
}

static inline CVar FlMakeString(const char *str, int len) {
    VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + (size_t) len, FlInConstInit());
    vs->size_ = len;
    vs->hash_ = 0;
    memcpy(vs->data_, str, (size_t) len);
    CVar v;
    v.type_ = VAR_STRING;
    v.flag_ = 0;
    v.data_.s = vs;
    return v;
}

static inline CVar FlNewTable(void) {
    VarTable *t = (VarTable *) FlFastAlloc(_S, sizeof(VarTable), FlInConstInit());
    t->count_ = 0;
    t->bucket_count_ = 0;
    t->nodes_ = (TableNode *) 0;
    t->active_list_ = (uint32_t *) 0;
    t->free_list_idx_ = 0xFFFFFFFF;
    t->spec = (void *) 0;
    t->spec_get = (SpecGetFn) 0;
    t->spec_set = (SpecSetFn) 0;
    t->spec_keys = (CVar *) 0;
    t->spec_vals = (CVar *) 0;
    t->spec_count = 0;
    t->seq_len_ = 0;
    t->seq_len_valid_ = 1;
    t->arr_ = (CVar *) 0;
    t->arr_size_ = 0;
    t->arr_cap_ = 0;
    for (int i = 0; i < 8; ++i) {
        t->quick_data_[i].key.type_ = VAR_NIL;
        t->quick_data_[i].val.type_ = VAR_NIL;
        t->quick_data_[i].hash = 0;
    }
    CVar v;
    v.type_ = VAR_TABLE;
    v.flag_ = FlInConstInit() ? CONST_FLAG : 0;
    v.data_.t = t;
    return v;
}

static inline CVar FlNewTableSpec(void *spec, SpecGetFn get_fn, SpecSetFn set_fn, int field_count) {
    CVar v = FlNewTable();
    v.data_.t->spec = spec;
    v.data_.t->spec_get = get_fn;
    v.data_.t->spec_set = set_fn;
    v.data_.t->spec_keys = (CVar *) FlFastAlloc(_S, sizeof(CVar) * (size_t) field_count, FlInConstInit());
    v.data_.t->spec_vals = (CVar *) FlFastAlloc(_S, sizeof(CVar) * (size_t) field_count, FlInConstInit());
    v.data_.t->spec_count = field_count;
    return v;
}

static inline bool FlIntFloatEqual(int64_t i, double f) {
    return (double) i == f && f >= (double) FL_INT64_MIN && f < FL_INT64_FLOAT_EXCL && (int64_t) f == i;
}

static inline bool FlVarEqual(CVar a, CVar b) {
    if (__builtin_expect(!!(a.type_ == b.type_), 1)) {
        switch (a.type_) {
            case VAR_NIL:
                return true;
            case VAR_BOOL:
                return a.data_.b == b.data_.b;
            case VAR_INT:
                return a.data_.i == b.data_.i;
            case VAR_FLOAT:
                return a.data_.f == b.data_.f;
            case VAR_STRING: {
                VarString *sa = a.data_.s;
                VarString *sb = b.data_.s;
                if (sa == sb) return true;
                if (sa->size_ != sb->size_) return false;
                return memcmp(sa->data_, sb->data_, (size_t) sa->size_) == 0;
            }
            case VAR_STRINGID: {
                if (a.data_.i == b.data_.i) {
                    return true;
                }
                VarString *sa = (VarString *) a.data_.i;
                VarString *sb = (VarString *) b.data_.i;
                if (sa->size_ != sb->size_) {
                    return false;
                }
                return memcmp(sa->data_, sb->data_, (size_t) sa->size_) == 0;
            }
            case VAR_TABLE:
                return a.data_.t == b.data_.t;
            case VAR_CLOSURE:
                return a.data_.cl == b.data_.cl;
            default:
                return false;
        }
    } else if (a.type_ == VAR_INT && b.type_ == VAR_FLOAT) {
        return FlIntFloatEqual(a.data_.i, b.data_.f);
    } else if (a.type_ == VAR_FLOAT && b.type_ == VAR_INT) {
        return FlIntFloatEqual(b.data_.i, a.data_.f);
    } else if (a.type_ == VAR_STRING && b.type_ == VAR_STRINGID) {
        VarString *sa = a.data_.s;
        VarString *sb = (VarString *) b.data_.i;
        if (sa == sb) return true;
        if (sa->size_ != sb->size_) return false;
        return memcmp(sa->data_, sb->data_, (size_t) sa->size_) == 0;
    } else if (a.type_ == VAR_STRINGID && b.type_ == VAR_STRING) {
        VarString *sa = (VarString *) a.data_.i;
        VarString *sb = b.data_.s;
        if (sa == sb) return true;
        if (sa->size_ != sb->size_) return false;
        return memcmp(sa->data_, sb->data_, (size_t) sa->size_) == 0;
    }
    return false;
}

static inline uint32_t FlVarHash(CVar v) {
    switch (v.type_) {
        case VAR_NIL:
            return 0;
        case VAR_BOOL:
            return v.data_.b ? 1U : 0U;
        case VAR_INT:
            return (uint32_t) (v.data_.i ^ (v.data_.i >> 32));
        case VAR_FLOAT: {
            union {
                double d;
                uint64_t u;
            } fu;
            fu.d = v.data_.f;
            return (uint32_t) (fu.u ^ (fu.u >> 32));
        }
        case VAR_STRING: {
            if (v.data_.s->hash_ == 0) {
                v.data_.s->hash_ = FlHashString(v.data_.s->data_, v.data_.s->size_);
            }
            return v.data_.s->hash_;
        }
        case VAR_STRINGID: {
            VarString *vs = (VarString *) v.data_.i;
            if (vs->hash_ == 0) {
                vs->hash_ = FlHashString(vs->data_, vs->size_);
            }
            return vs->hash_;
        }
        case VAR_TABLE:
            return (uint32_t) ((uintptr_t) v.data_.t ^ ((uintptr_t) v.data_.t >> 32));
        case VAR_CLOSURE:
            return (uint32_t) ((uintptr_t) v.data_.cl ^ ((uintptr_t) v.data_.cl >> 32));
        default:
            return 0;
    }
}

static inline CVar FlGetTable(CVar t, CVar k , const FlSpecHint *__fl_hint) {
    k = FlNormalizeTableKey(k);
    if (__builtin_expect(!!(t.type_ != VAR_TABLE), 0)) {
        FlRaise(_S, "attempt to index a non-table value", __fl_hint);
    }
    if (__builtin_expect(!!(k.type_ == VAR_NIL), 0)) {
        FlRaise(_S, "table index is nil", __fl_hint);
    }
    if (__builtin_expect(!!(k.type_ == VAR_FLOAT && isnan(k.data_.f)), 0)) {
        FlRaise(_S, "table index is NaN", __fl_hint);
    }
    VarTable *tbl = t.data_.t;
    if (tbl->spec_get) {
        bool __finish = false;
        CVar __r = tbl->spec_get(tbl, k, &__finish);
        if (__finish) return __r;
    }
    if (k.type_ == VAR_INT && (uint64_t) k.data_.i - 1 < (uint64_t) tbl->arr_size_) {
        return tbl->arr_[k.data_.i - 1];
    }
    if (__builtin_expect(!!(tbl->count_ == 0), 0)) {
        return (CVar) {VAR_NIL};
    }
    uint32_t h;
    h = FlVarHash(k);
    if (__builtin_expect(!!(tbl->bucket_count_ == 0), 1)) {
        bool __eq;
        if (tbl->quick_data_[0].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[0].key, k);
            if (__eq) {
                return tbl->quick_data_[0].val;
            }
        }
        if (tbl->count_ > 1 && tbl->quick_data_[1].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[1].key, k);
            if (__eq) {
                return tbl->quick_data_[1].val;
            }
        }
        if (tbl->count_ > 2 && tbl->quick_data_[2].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[2].key, k);
            if (__eq) {
                return tbl->quick_data_[2].val;
            }
        }
        if (tbl->count_ > 3 && tbl->quick_data_[3].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[3].key, k);
            if (__eq) {
                return tbl->quick_data_[3].val;
            }
        }
        if (tbl->count_ > 4 && tbl->quick_data_[4].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[4].key, k);
            if (__eq) {
                return tbl->quick_data_[4].val;
            }
        }
        if (tbl->count_ > 5 && tbl->quick_data_[5].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[5].key, k);
            if (__eq) {
                return tbl->quick_data_[5].val;
            }
        }
        if (tbl->count_ > 6 && tbl->quick_data_[6].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[6].key, k);
            if (__eq) {
                return tbl->quick_data_[6].val;
            }
        }
        if (tbl->count_ > 7 && tbl->quick_data_[7].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[7].key, k);
            if (__eq) {
                return tbl->quick_data_[7].val;
            }
        }
    } else {
        uint32_t mask = tbl->bucket_count_ - 1;
        uint32_t idx = h & mask;
        TableNode *curr = &tbl->nodes_[idx];
        if (__builtin_expect(!!(curr->entry.key.type_ == VAR_NIL), 0)) {
            return (CVar) {VAR_NIL};
        }
        while (1) {
            if (curr->entry.hash == h) {
                bool __eq;
                __eq = FlVarEqual(curr->entry.key, k);
                if (__eq) {
                    return curr->entry.val;
                }
            }
            uint32_t next = curr->next;
            if (next == 0xFFFFFFFF) {
                break;
            }
            curr = &tbl->nodes_[next];
        }
    }
    return (CVar) {VAR_NIL};
}


static inline uint32_t NextPowerOfTwo(uint32_t v) {
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    v++;
    return v;
}

static inline bool FlTableInsertRaw(VarTable *tbl, CVar key, CVar val, uint32_t hash) {
    uint32_t mask = tbl->bucket_count_ - 1;
    uint32_t total_nodes = tbl->bucket_count_ + tbl->bucket_count_ / 2;
    FlAssert(tbl->count_ < total_nodes);
    uint32_t idx = hash & mask;
    TableNode *main_node = &tbl->nodes_[idx];
    if (__builtin_expect(!!(main_node->entry.key.type_ == VAR_NIL), 1)) {
        main_node->entry.key = key;
        main_node->entry.val = val;
        main_node->entry.hash = hash;
        main_node->next = 0xFFFFFFFF;
        main_node->active_pos = tbl->count_;
        tbl->active_list_[tbl->count_] = idx;
        tbl->count_++;
        return true;
    }
    uint32_t curr_idx = idx;
    while (1) {
        TableNode *curr = &tbl->nodes_[curr_idx];
        if (curr->entry.hash == hash) {
            bool __eq;
            __eq = FlVarEqual(curr->entry.key, key);
            if (__eq) {
                curr->entry.val = val;
                return true;
            }
        }
        if (curr->next == 0xFFFFFFFF) {
            break;
        }
        curr_idx = curr->next;
    }
    if (__builtin_expect(!!(tbl->free_list_idx_ == 0xFFFFFFFF), 0)) {
        return false;
    }
    uint32_t new_node_idx = tbl->free_list_idx_;
    TableNode *new_node = &tbl->nodes_[new_node_idx];
    tbl->free_list_idx_ = new_node->next;
    new_node->entry.key = key;
    new_node->entry.val = val;
    new_node->entry.hash = hash;
    new_node->next = main_node->next;
    main_node->next = new_node_idx;
    new_node->active_pos = tbl->count_;
    tbl->active_list_[tbl->count_] = new_node_idx;
    tbl->count_++;
    return true;
}

static inline void FlTableRehash(VarTable *tbl) {
    uint32_t old_count = tbl->count_;
    uint32_t old_bucket_count = tbl->bucket_count_;
    TableNode *old_nodes = tbl->nodes_;
    uint32_t new_bucket_count = NextPowerOfTwo(old_count + 1);
    if (new_bucket_count <= old_bucket_count) {
        new_bucket_count = old_bucket_count * 2;
    }
    while (1) {
        uint32_t overflow_count = new_bucket_count / 2;
        uint32_t total_nodes = new_bucket_count + overflow_count;
        size_t nodes_size = total_nodes * sizeof(TableNode);
        size_t active_list_size = total_nodes * sizeof(uint32_t);
        char *buffer = (char *) FlFastAlloc(_S, nodes_size + active_list_size, FlInConstInit());
        TableNode *new_nodes = (TableNode *) buffer;
        uint32_t *new_active_list = (uint32_t *) (buffer + nodes_size);
        {
            uint32_t i;
            for (i = 0; i < total_nodes; ++i) {
                new_nodes[i].entry.key.type_ = VAR_NIL;
                new_nodes[i].next = 0xFFFFFFFF;
                new_nodes[i].active_pos = 0xFFFFFFFF;
            }
        }
        TableNode *prev_nodes = tbl->nodes_;
        uint32_t *prev_active_list = tbl->active_list_;
        uint32_t prev_bucket_count = tbl->bucket_count_;
        uint32_t prev_count = tbl->count_;
        uint32_t prev_free_list_idx = tbl->free_list_idx_;
        tbl->nodes_ = new_nodes;
        tbl->active_list_ = new_active_list;
        tbl->bucket_count_ = new_bucket_count;
        tbl->count_ = 0;
        if (__builtin_expect(!!(overflow_count > 0), 1)) {
            {
                uint32_t i;
                for (i = 0; i < overflow_count - 1; ++i) {
                    tbl->nodes_[new_bucket_count + i].next = new_bucket_count + i + 1;
                }
            }
            tbl->nodes_[new_bucket_count + overflow_count - 1].next = 0xFFFFFFFF;
            tbl->free_list_idx_ = new_bucket_count;
        } else {
            tbl->free_list_idx_ = 0xFFFFFFFF;
        }
        bool success = true;
        if (__builtin_expect(!!(old_bucket_count == 0), 1)) {
            {
                uint32_t i;
                for (i = 0; i < old_count; ++i) {
                    if (!FlTableInsertRaw(tbl, tbl->quick_data_[i].key, tbl->quick_data_[i].val, tbl->quick_data_[i].hash)) {
                        success = false;
                        break;
                    }
                }
            }
        } else {
            {
                uint32_t i;
                for (i = 0; i < old_bucket_count; ++i) {
                    uint32_t curr_idx = i;
                    while (curr_idx != 0xFFFFFFFF) {
                        TableNode *old_node = &old_nodes[curr_idx];
                        if (__builtin_expect(!!(old_node->entry.key.type_ != VAR_NIL), 1)) {
                            if (!FlTableInsertRaw(tbl, old_node->entry.key, old_node->entry.val, old_node->entry.hash)) {
                                success = false;
                                break;
                            }
                        }
                        curr_idx = old_node->next;
                    }
                    if (!success) {
                        break;
                    }
                }
            }
        }
        if (__builtin_expect(!!(success), 1)) {
            break;
        } else {
            tbl->nodes_ = prev_nodes;
            tbl->active_list_ = prev_active_list;
            tbl->bucket_count_ = prev_bucket_count;
            tbl->count_ = prev_count;
            tbl->free_list_idx_ = prev_free_list_idx;
            new_bucket_count *= 2;
        }
    }
}

static inline bool FlArrResizeInsert(VarTable *tbl, CVar k, CVar v);

static inline void FlHashSet(VarTable *tbl, CVar k, CVar v) {
    uint32_t h;
    h = FlVarHash(k);
    if (__builtin_expect(!!(v.type_ == VAR_NIL), 0)) {
        if (__builtin_expect(!!(tbl->count_ == 0), 0)) {
            return;
        }
        if (__builtin_expect(!!(tbl->bucket_count_ == 0), 1)) {
            bool __eq;
            if (tbl->quick_data_[0].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[0].key, k);
                if (__eq) {
                    if (tbl->count_ > 1) {
                        tbl->quick_data_[0] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 1 && tbl->quick_data_[1].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[1].key, k);
                if (__eq) {
                    if (tbl->count_ > 2) {
                        tbl->quick_data_[1] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 2 && tbl->quick_data_[2].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[2].key, k);
                if (__eq) {
                    if (tbl->count_ > 3) {
                        tbl->quick_data_[2] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 3 && tbl->quick_data_[3].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[3].key, k);
                if (__eq) {
                    if (tbl->count_ > 4) {
                        tbl->quick_data_[3] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 4 && tbl->quick_data_[4].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[4].key, k);
                if (__eq) {
                    if (tbl->count_ > 5) {
                        tbl->quick_data_[4] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 5 && tbl->quick_data_[5].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[5].key, k);
                if (__eq) {
                    if (tbl->count_ > 6) {
                        tbl->quick_data_[5] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 6 && tbl->quick_data_[6].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[6].key, k);
                if (__eq) {
                    if (tbl->count_ > 7) {
                        tbl->quick_data_[6] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 7 && tbl->quick_data_[7].hash == h) {
                __eq = FlVarEqual(tbl->quick_data_[7].key, k);
                if (__eq) {
                    tbl->count_--;
                    return;
                }
            }
        } else {
            uint32_t mask = tbl->bucket_count_ - 1;
            uint32_t idx = h & mask;
            TableNode *curr = &tbl->nodes_[idx];
            if (__builtin_expect(!!(curr->entry.key.type_ == VAR_NIL), 0)) {
                return;
            }
            {
                bool __eq;
                __eq = FlVarEqual(curr->entry.key, k);
                if (curr->entry.hash == h && __eq) {
                    if (curr->next != 0xFFFFFFFF) {
                        uint32_t next_idx = curr->next;
                        TableNode *next_node = &tbl->nodes_[next_idx];
                        uint32_t pos = next_node->active_pos;
                        uint32_t last_node_idx = tbl->active_list_[tbl->count_ - 1];
                        if (next_idx != last_node_idx) {
                            tbl->active_list_[pos] = last_node_idx;
                            tbl->nodes_[last_node_idx].active_pos = pos;
                        }
                        next_node->active_pos = 0xFFFFFFFF;
                        curr->entry = next_node->entry;
                        curr->next = next_node->next;
                        next_node->next = tbl->free_list_idx_;
                        tbl->free_list_idx_ = next_idx;
                    } else {
                        uint32_t pos = curr->active_pos;
                        uint32_t last_node_idx = tbl->active_list_[tbl->count_ - 1];
                        if (idx != last_node_idx) {
                            tbl->active_list_[pos] = last_node_idx;
                            tbl->nodes_[last_node_idx].active_pos = pos;
                        }
                        curr->active_pos = 0xFFFFFFFF;
                        curr->entry.key.type_ = VAR_NIL;
                    }
                    tbl->count_--;
                    return;
                }
            }
            uint32_t prev_idx = idx;
            uint32_t curr_idx = curr->next;
            while (curr_idx != 0xFFFFFFFF) {
                TableNode *node = &tbl->nodes_[curr_idx];
                {
                    bool __eq;
                    __eq = FlVarEqual(node->entry.key, k);
                    if (node->entry.hash == h && __eq) {
                        uint32_t pos = node->active_pos;
                        uint32_t last_node_idx = tbl->active_list_[tbl->count_ - 1];
                        if (curr_idx != last_node_idx) {
                            tbl->active_list_[pos] = last_node_idx;
                            tbl->nodes_[last_node_idx].active_pos = pos;
                        }
                        node->active_pos = 0xFFFFFFFF;
                        tbl->nodes_[prev_idx].next = node->next;
                        node->next = tbl->free_list_idx_;
                        tbl->free_list_idx_ = curr_idx;
                        tbl->count_--;
                        return;
                    }
                }
                prev_idx = curr_idx;
                curr_idx = node->next;
            }
        }
        return;
    }
    if (__builtin_expect(!!(tbl->bucket_count_ == 0), 1)) {
        bool __eq;
        if (tbl->count_ > 0 && tbl->quick_data_[0].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[0].key, k);
            if (__eq) {
                tbl->quick_data_[0].val = v;
                return;
            }
        }
        if (tbl->count_ > 1 && tbl->quick_data_[1].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[1].key, k);
            if (__eq) {
                tbl->quick_data_[1].val = v;
                return;
            }
        }
        if (tbl->count_ > 2 && tbl->quick_data_[2].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[2].key, k);
            if (__eq) {
                tbl->quick_data_[2].val = v;
                return;
            }
        }
        if (tbl->count_ > 3 && tbl->quick_data_[3].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[3].key, k);
            if (__eq) {
                tbl->quick_data_[3].val = v;
                return;
            }
        }
        if (tbl->count_ > 4 && tbl->quick_data_[4].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[4].key, k);
            if (__eq) {
                tbl->quick_data_[4].val = v;
                return;
            }
        }
        if (tbl->count_ > 5 && tbl->quick_data_[5].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[5].key, k);
            if (__eq) {
                tbl->quick_data_[5].val = v;
                return;
            }
        }
        if (tbl->count_ > 6 && tbl->quick_data_[6].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[6].key, k);
            if (__eq) {
                tbl->quick_data_[6].val = v;
                return;
            }
        }
        if (tbl->count_ > 7 && tbl->quick_data_[7].hash == h) {
            __eq = FlVarEqual(tbl->quick_data_[7].key, k);
            if (__eq) {
                tbl->quick_data_[7].val = v;
                return;
            }
        }
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = k;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return;
        }
        if (k.type_ == VAR_INT && FlArrResizeInsert(tbl, k, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    if (__builtin_expect(!!(tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == 0xFFFFFFFF), 0)) {
        if (k.type_ == VAR_INT && FlArrResizeInsert(tbl, k, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    FlTableInsertRaw(tbl, k, v, h);
}

static inline CVar FlHashGetInt(VarTable *tbl, int64_t k) {
    if (__builtin_expect(!!(tbl->count_ == 0), 0)) {
        return (CVar) {VAR_NIL};
    }
    uint32_t h = (uint32_t) (k ^ (k >> 32));
    if (__builtin_expect(!!(tbl->bucket_count_ == 0), 1)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h && tbl->quick_data_[i].key.type_ == VAR_INT && tbl->quick_data_[i].key.data_.i == k) {
                return tbl->quick_data_[i].val;
            }
        }
    } else {
        uint32_t mask = tbl->bucket_count_ - 1;
        uint32_t idx = h & mask;
        TableNode *curr = &tbl->nodes_[idx];
        if (__builtin_expect(!!(curr->entry.key.type_ == VAR_NIL), 0)) {
            return (CVar) {VAR_NIL};
        }
        while (1) {
            if (curr->entry.hash == h && curr->entry.key.type_ == VAR_INT && curr->entry.key.data_.i == k) {
                return curr->entry.val;
            }
            uint32_t next = curr->next;
            if (next == 0xFFFFFFFF) {
                break;
            }
            curr = &tbl->nodes_[next];
        }
    }
    return (CVar) {VAR_NIL};
}

__attribute__((noinline)) static void FlArrGrow(VarTable *tbl) {
    uint32_t cap = tbl->arr_cap_ ? tbl->arr_cap_ * 2 : 4;
    CVar *na = (CVar *) FlFastAlloc(_S, (size_t) cap * sizeof(CVar), FlInConstInit());
    if (tbl->arr_size_ > 0) {
        memcpy(na, tbl->arr_, (size_t) tbl->arr_size_ * sizeof(CVar));
    }
    tbl->arr_ = na;
    tbl->arr_cap_ = cap;
}

/* 数组末尾追加后，把哈希部分中紧随其后的整数键迁入数组，维持「哈希不含 [1, arr_size_+1]」。*/
__attribute__((noinline)) static void FlArrMigrate(VarTable *tbl) {
    while (tbl->count_ != 0) {
        int64_t nk = (int64_t) tbl->arr_size_ + 1;
        CVar hv = FlHashGetInt(tbl, nk);
        if (hv.type_ == VAR_NIL) {
            break;
        }
        CVar key;
        key.type_ = VAR_INT;
        key.flag_ = 0;
        key.data_.i = nk;
        FlHashSet(tbl, key, (CVar) {VAR_NIL});
        if (__builtin_expect(!!(tbl->arr_size_ == tbl->arr_cap_), 0)) {
            FlArrGrow(tbl);
        }
        tbl->arr_[tbl->arr_size_++] = hv;
    }
}

/* 整数键写入的数组部分快路径。返回 true 表示已处理。*/
static inline bool FlArrSetInt(VarTable *tbl, int64_t k, CVar v) {
    uint64_t idx = (uint64_t) k - 1;
    if (__builtin_expect(!!(idx < (uint64_t) tbl->arr_size_), 1)) {
        tbl->arr_[idx] = v;
        return true;
    }
    if (idx == (uint64_t) tbl->arr_size_ && v.type_ != VAR_NIL && !tbl->spec_set) {
        if (__builtin_expect(!!(tbl->arr_size_ == tbl->arr_cap_), 0)) {
            FlArrGrow(tbl);
        }
        tbl->arr_[tbl->arr_size_++] = v;
        if (__builtin_expect(!!(tbl->count_ != 0), 0)) {
            FlArrMigrate(tbl);
        }
        return true;
    }
    return false;
}

/* 哈希部分写满、即将为整数键 nk 扩容前，按 Lua 的 computesizes 规则判断是否应把整数键迁入数组：
   选取最大的 2^i，使 1..2^i 内的整数键数量超过 2^i 的一半。返回 true 表示数组已扩大。 */
static inline void FlCountIntKey(int64_t kk, uint32_t *nums, uint64_t *total) {
    if (kk >= 1 && kk <= (1LL << 30)) {
        nums[kk == 1 ? 0 : 64 - __builtin_clzll((uint64_t) kk - 1)]++;
        (*total)++;
    }
}

__attribute__((noinline)) static bool FlArrTryResize(VarTable *tbl, int64_t nk) {
    uint32_t nums[32];
    uint64_t total = 0;
    uint32_t i;
    memset(nums, 0, sizeof(nums));
    if (tbl->arr_size_ > 0) {
        for (i = 0; i < tbl->arr_size_; ++i) {
            if (tbl->arr_[i].type_ != VAR_NIL) {
                FlCountIntKey((int64_t) i + 1, nums, &total);
            }
        }
    }
    if (tbl->bucket_count_ == 0) {
        for (i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].key.type_ == VAR_INT) {
                FlCountIntKey(tbl->quick_data_[i].key.data_.i, nums, &total);
            }
        }
    } else {
        for (i = 0; i < tbl->count_; ++i) {
            VarEntry *e = &tbl->nodes_[tbl->active_list_[i]].entry;
            if (e->key.type_ == VAR_INT) {
                FlCountIntKey(e->key.data_.i, nums, &total);
            }
        }
    }
    FlCountIntKey(nk, nums, &total);
    uint64_t a = 0, optimal = 0, two = 1;
    for (i = 0; i < 31 && total > two / 2; ++i, two <<= 1) {
        a += nums[i];
        if (a > two / 2) {
            optimal = two;
        }
    }
    if (optimal <= (uint64_t) tbl->arr_size_) {
        return false;
    }
    {
        uint32_t old_size = tbl->arr_size_;
        CVar *na = (CVar *) FlFastAlloc(_S, (size_t) optimal * sizeof(CVar), FlInConstInit());
        if (old_size > 0) {
            memcpy(na, tbl->arr_, (size_t) old_size * sizeof(CVar));
        }
        memset(na + old_size, 0, (size_t) (optimal - old_size) * sizeof(CVar));
        tbl->arr_ = na;
        tbl->arr_cap_ = (uint32_t) optimal;
        tbl->arr_size_ = (uint32_t) optimal;
        if (tbl->count_ != 0) {
            uint64_t j;
            for (j = old_size + 1; j <= optimal && tbl->count_ != 0; ++j) {
                CVar hv = FlHashGetInt(tbl, (int64_t) j);
                if (hv.type_ == VAR_NIL) {
                    continue;
                }
                CVar key;
                key.type_ = VAR_INT;
                key.flag_ = 0;
                key.data_.i = (int64_t) j;
                FlHashSet(tbl, key, (CVar) {VAR_NIL});
                tbl->arr_[j - 1] = hv;
            }
            FlArrMigrate(tbl);
        }
    }
    return true;
}

/* 整数键 k 要插入已写满的哈希部分前调用；返回 true 表示 k 已写入数组或哈希空位，调用方直接返回。*/
static inline bool FlArrResizeInsert(VarTable *tbl, CVar k, CVar v) {
    if (k.type_ != VAR_INT || tbl->spec_set) {
        return false;
    }
    if (!FlArrTryResize(tbl, k.data_.i)) {
        return false;
    }
    if (FlArrSetInt(tbl, k.data_.i, v)) {
        return true;
    }
    uint32_t h = (uint32_t) (k.data_.i ^ (k.data_.i >> 32));
    if (tbl->bucket_count_ == 0) {
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = k;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return true;
        }
    } else {
        if (tbl->count_ < tbl->bucket_count_ && tbl->free_list_idx_ != 0xFFFFFFFF) {
            FlTableInsertRaw(tbl, k, v, h);
            return true;
        }
    }
    return false;
}

static inline void FlSetTableImpl(CVar t, CVar k, CVar v , const FlSpecHint *__fl_hint) {
    k = FlNormalizeTableKey(k);
    if (__builtin_expect(!!(t.type_ != VAR_TABLE), 0)) {
        FlRaise(_S, "attempt to index a non-table value", __fl_hint);
    }
    FlCheckConstTable(t, __fl_hint);
    if (__builtin_expect(!!(k.type_ == VAR_NIL), 0)) {
        FlRaise(_S, "table index is nil", __fl_hint);
    }
    if (__builtin_expect(!!(k.type_ == VAR_FLOAT && isnan(k.data_.f)), 0)) {
        FlRaise(_S, "table index is NaN", __fl_hint);
    }
    VarTable *tbl = t.data_.t;
    if (__builtin_expect(!!(tbl->spec_set), 0)) {
        bool __finish = false;
        tbl->spec_set(tbl, k, v, &__finish);
        if (__finish) return;
    }
    if (k.type_ == VAR_INT && FlArrSetInt(tbl, k.data_.i, v)) {
        return;
    }
    FlHashSet(tbl, k, v);
}

static inline void FlSetTable(CVar t, CVar k, CVar v , const FlSpecHint *__fl_hint) {
    k = FlNormalizeTableKey(k);
    FlSetTableImpl(t, k, v , __fl_hint);
    if (__builtin_expect(!!(t.type_ == VAR_TABLE), 1)) {
        if (k.type_ == VAR_INT) {
            FlSeqNoteIntSet(t.data_.t, k.data_.i, v.type_ == VAR_NIL);
        }
    }
}


static inline CVar FlGetTableInt(CVar t, int64_t k , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ != VAR_TABLE), 0)) {
        FlRaise(_S, "attempt to index a non-table value", __fl_hint);
    }
    VarTable *tbl = t.data_.t;
    if (__builtin_expect(!!((uint64_t) k - 1 < (uint64_t) tbl->arr_size_), 1)) {
        return tbl->arr_[k - 1];
    }
    if (__builtin_expect(!!(tbl->spec_get), 0)) {
        CVar key_cvar;
        key_cvar.type_ = VAR_INT;
        key_cvar.flag_ = 0;
        key_cvar.data_.i = k;
        bool __finish = false;
        CVar __r = tbl->spec_get(tbl, key_cvar, &__finish);
        if (__finish) return __r;
    }
    return FlHashGetInt(tbl, k);
}


static inline void FlSetTableIntImpl(CVar t, int64_t k, CVar v , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ != VAR_TABLE), 0)) {
        FlRaise(_S, "attempt to index a non-table value", __fl_hint);
    }
    FlCheckConstTable(t, __fl_hint);
    VarTable *tbl = t.data_.t;
    if (__builtin_expect(!!(tbl->spec_set), 0)) {
        CVar key_cvar;
        key_cvar.type_ = VAR_INT;
        key_cvar.flag_ = 0;
        key_cvar.data_.i = k;
        bool __finish = false;
        tbl->spec_set(tbl, key_cvar, v, &__finish);
        if (__finish) return;
    }
    if (FlArrSetInt(tbl, k, v)) {
        return;
    }
    uint32_t h = (uint32_t) (k ^ (k >> 32));
    CVar key_cvar;
    key_cvar.type_ = VAR_INT;
    key_cvar.flag_ = 0;
    key_cvar.data_.i = k;
    if (__builtin_expect(!!(v.type_ == VAR_NIL), 0)) {
        FlHashSet(tbl, key_cvar, v);
        return;
    }
    if (__builtin_expect(!!(tbl->bucket_count_ == 0), 1)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h && tbl->quick_data_[i].key.type_ == VAR_INT && tbl->quick_data_[i].key.data_.i == k) {
                tbl->quick_data_[i].val = v;
                return;
            }
        }
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = key_cvar;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return;
        }
        if (FlArrResizeInsert(tbl, key_cvar, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    if (__builtin_expect(!!(tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == 0xFFFFFFFF), 0)) {
        if (FlArrResizeInsert(tbl, key_cvar, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    FlTableInsertRaw(tbl, key_cvar, v, h);
}

static inline void FlSetTableInt(CVar t, int64_t k, CVar v , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FlInConstInit())), 1)) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        /* 新旧值都非 nil 时序列长度不变，可跳过缓存维护。*/
        if (__builtin_expect(!!(idx < (uint64_t) tbl->arr_size_ && v.type_ != VAR_NIL && tbl->arr_[idx].type_ != VAR_NIL), 1)) {
            tbl->arr_[idx] = v;
            return;
        }
    }
    FlSetTableIntImpl(t, k, v , __fl_hint);
    if (__builtin_expect(!!(t.type_ == VAR_TABLE), 1)) {
        FlSeqNoteIntSet(t.data_.t, k, v.type_ == VAR_NIL);
    }
}


static inline void FlSetTableInt_Int(CVar t, int64_t k, int64_t v , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FlInConstInit())), 1)) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        if (__builtin_expect(!!(idx < (uint64_t) tbl->arr_size_ && tbl->arr_[idx].type_ != VAR_NIL), 1)) {
            tbl->arr_[idx].type_ = VAR_INT;
            tbl->arr_[idx].flag_ = 0;
            tbl->arr_[idx].data_.i = v;
            return;
        }
    }
    CVar cv;
    cv.type_ = VAR_INT;
    cv.flag_ = 0;
    cv.data_.i = v;
    FlSetTableIntImpl(t, k, cv , __fl_hint);
    if (__builtin_expect(!!(t.type_ == VAR_TABLE), 1)) {
        FlSeqNoteIntSet(t.data_.t, k, false);
    }
}


static inline void FlSetTableInt_Float(CVar t, int64_t k, double v , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FlInConstInit())), 1)) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        if (__builtin_expect(!!(idx < (uint64_t) tbl->arr_size_ && tbl->arr_[idx].type_ != VAR_NIL), 1)) {
            tbl->arr_[idx].type_ = VAR_FLOAT;
            tbl->arr_[idx].flag_ = 0;
            tbl->arr_[idx].data_.f = v;
            return;
        }
    }
    CVar cv;
    cv.type_ = VAR_FLOAT;
    cv.flag_ = 0;
    cv.data_.f = v;
    FlSetTableIntImpl(t, k, cv , __fl_hint);
    if (__builtin_expect(!!(t.type_ == VAR_TABLE), 1)) {
        FlSeqNoteIntSet(t.data_.t, k, false);
    }
}


static inline void FlSetTableInt_Bool(CVar t, int64_t k, bool b , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FlInConstInit())), 1)) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        if (__builtin_expect(!!(idx < (uint64_t) tbl->arr_size_ && tbl->arr_[idx].type_ != VAR_NIL), 1)) {
            tbl->arr_[idx].type_ = VAR_BOOL;
            tbl->arr_[idx].flag_ = 0;
            tbl->arr_[idx].data_.b = b;
            return;
        }
    }
    CVar cv;
    cv.type_ = VAR_BOOL;
    cv.flag_ = 0;
    cv.data_.b = b;
    FlSetTableIntImpl(t, k, cv , __fl_hint);
    if (__builtin_expect(!!(t.type_ == VAR_TABLE), 1)) {
        FlSeqNoteIntSet(t.data_.t, k, false);
    }
}


static inline CVar FlGetTableStrId(CVar t, int64_t str_id , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ != VAR_TABLE), 0)) {
        FlRaise(_S, "attempt to index a non-table value", __fl_hint);
    }
    VarTable *tbl = t.data_.t;
    if (__builtin_expect(!!(tbl->spec_get), 0)) {
        CVar k;
        k.type_ = VAR_STRINGID;
        k.flag_ = 0;
        k.data_.i = str_id;
        bool __finish = false;
        CVar __r = tbl->spec_get(tbl, k, &__finish);
        if (__finish) return __r;
    }
    // hash fallback
    if (__builtin_expect(!!(tbl->count_ == 0), 0)) {
        return (CVar) {VAR_NIL};
    }
    VarString *vs = (VarString *) str_id;
    uint32_t h = __builtin_expect(!!(vs->hash_ != 0), 1) ? vs->hash_ : (vs->hash_ = FlHashString(vs->data_, vs->size_));
    if (__builtin_expect(!!(tbl->bucket_count_ == 0), 1)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h) {
                CVar ek = tbl->quick_data_[i].key;
                if (__builtin_expect(!!(ek.type_ == VAR_STRINGID), 1)) {
                    if (ek.data_.i == str_id) {
                        return tbl->quick_data_[i].val;
                    }
                    VarString *evs = (VarString *) ek.data_.i;
                    if (evs->size_ == vs->size_ && memcmp(evs->data_, vs->data_, vs->size_) == 0) {
                        return tbl->quick_data_[i].val;
                    }
                } else if (__builtin_expect(!!(ek.type_ == VAR_STRING), 0)) {
                    if (ek.data_.s->size_ == vs->size_ && memcmp(ek.data_.s->data_, vs->data_, vs->size_) == 0) {
                        return tbl->quick_data_[i].val;
                    }
                }
            }
        }
    } else {
        uint32_t mask = tbl->bucket_count_ - 1;
        uint32_t idx = h & mask;
        TableNode *curr = &tbl->nodes_[idx];
        if (__builtin_expect(!!(curr->entry.key.type_ == VAR_NIL), 0)) {
            return (CVar) {VAR_NIL};
        }
        while (1) {
            if (curr->entry.hash == h) {
                CVar ek = curr->entry.key;
                if (__builtin_expect(!!(ek.type_ == VAR_STRINGID), 1)) {
                    if (ek.data_.i == str_id) {
                        return curr->entry.val;
                    }
                    VarString *evs = (VarString *) ek.data_.i;
                    if (evs->size_ == vs->size_ && memcmp(evs->data_, vs->data_, vs->size_) == 0) {
                        return curr->entry.val;
                    }
                } else if (__builtin_expect(!!(ek.type_ == VAR_STRING), 0)) {
                    if (ek.data_.s->size_ == vs->size_ && memcmp(ek.data_.s->data_, vs->data_, vs->size_) == 0) {
                        return curr->entry.val;
                    }
                }
            }
            uint32_t next = curr->next;
            if (next == 0xFFFFFFFF) {
                break;
            }
            curr = &tbl->nodes_[next];
        }
    }
    return (CVar) {VAR_NIL};
}


static inline void FlSetTableStrId(CVar t, int64_t str_id, CVar v , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(t.type_ != VAR_TABLE), 0)) {
        FlRaise(_S, "attempt to index a non-table value", __fl_hint);
    }
    FlCheckConstTable(t, __fl_hint);
    VarTable *tbl = t.data_.t;
    if (__builtin_expect(!!(tbl->spec_set), 0)) {
        CVar k;
        k.type_ = VAR_STRINGID;
        k.flag_ = 0;
        k.data_.i = str_id;
        bool __finish = false;
        tbl->spec_set(tbl, k, v, &__finish);
        if (__finish) return;
    }
    // hash fallback
    VarString *vs = (VarString *) str_id;
    uint32_t h = __builtin_expect(!!(vs->hash_ != 0), 1) ? vs->hash_ : (vs->hash_ = FlHashString(vs->data_, vs->size_));
    CVar key_cvar;
    key_cvar.type_ = VAR_STRINGID;
    key_cvar.flag_ = 0;
    key_cvar.data_.i = str_id;
    if (__builtin_expect(!!(v.type_ == VAR_NIL), 0)) {
        FlSetTable((CVar) {.type_ = VAR_TABLE, .data_.t = tbl}, key_cvar, v , __fl_hint);
        return;
    }
    if (__builtin_expect(!!(tbl->bucket_count_ == 0), 1)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h) {
                CVar ek = tbl->quick_data_[i].key;
                if (__builtin_expect(!!(ek.type_ == VAR_STRINGID), 1)) {
                    if (ek.data_.i == str_id) {
                        tbl->quick_data_[i].val = v;
                        return;
                    }
                    VarString *evs = (VarString *) ek.data_.i;
                    if (evs->size_ == vs->size_ && memcmp(evs->data_, vs->data_, vs->size_) == 0) {
                        tbl->quick_data_[i].val = v;
                        return;
                    }
                } else if (__builtin_expect(!!(ek.type_ == VAR_STRING), 0)) {
                    if (ek.data_.s->size_ == vs->size_ && memcmp(ek.data_.s->data_, vs->data_, vs->size_) == 0) {
                        tbl->quick_data_[i].val = v;
                        return;
                    }
                }
            }
        }
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = key_cvar;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return;
        }
        FlTableRehash(tbl);
    }
    if (__builtin_expect(!!(tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == 0xFFFFFFFF), 0)) {
        FlTableRehash(tbl);
    }
    FlTableInsertRaw(tbl, key_cvar, v, h);
}


static inline void FlTableExpandMulti(CVar t, int64_t start_idx, CVar v , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(v.type_ != VAR_MULTI), 1)) {
        FlSetTableInt(t, start_idx, v , __fl_hint);
    } else {
        VarMulti *m = v.data_.m;
        for (uint32_t i = 0; i < m->count; ++i) {
            FlSetTableInt(t, start_idx + i, m->vars[i] , __fl_hint);
        }
    }
}


static inline void FlCheckNum(CVar v, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(v.type_ != VAR_INT && v.type_ != VAR_FLOAT), 0)) {
        FlRaise(_S, "attempt to perform arithmetic on non-numeric value", __fl_hint);
    }
}

static inline int64_t FlCheckInt(CVar v, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(v.type_ == VAR_INT), 1)) {
        return v.data_.i;
    }
    if (v.type_ == VAR_FLOAT) {
        int64_t iv;
        if (FlDoubleFitsInt64(v.data_.f, &iv)) {
            return iv;
        }
        FlRaise(_S, "number has no integer representation", __fl_hint);
    }
    FlRaise(_S, "attempt to perform bitwise operation on non-numeric value", __fl_hint);
    return 0;
}

static inline double FlCVarToDouble(CVar v) {
    return v.type_ == VAR_INT ? (double) v.data_.i : v.data_.f;
}

static inline CVar FlOpAdd(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) a.data_.i + (uint64_t) b.data_.i)};
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(a) + FlCVarToDouble(b)};
}

static inline CVar FlOpSub(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) a.data_.i - (uint64_t) b.data_.i)};
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(a) - FlCVarToDouble(b)};
}

static inline CVar FlOpMul(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) a.data_.i * (uint64_t) b.data_.i)};
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(a) * FlCVarToDouble(b)};
}

static inline CVar FlOpDiv(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(a) / FlCVarToDouble(b)};
}

static inline CVar FlOpFloorDiv(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        int64_t ai = a.data_.i;
        int64_t bi = b.data_.i;
        if (__builtin_expect(!!(bi == 0), 0)) {
            FlRaise(_S, "floor division by zero", __fl_hint);
        }
        if (bi == -1) {
            return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) (0ULL - (uint64_t) ai)};
        }
        int64_t q = ai / bi;
        int64_t r = ai % bi;
        if (r != 0 && ((r ^ bi) < 0)) {
            q -= 1;
        }
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = q};
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = floor(FlCVarToDouble(a) / FlCVarToDouble(b))};
}

static inline CVar FlOpPow(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = pow(FlCVarToDouble(a), FlCVarToDouble(b))};
}

static inline CVar FlOpMod(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        int64_t ai = a.data_.i;
        int64_t bi = b.data_.i;
        if (__builtin_expect(!!(bi == 0), 0)) {
            FlRaise(_S, "modulo by zero", __fl_hint);
        }
        if (bi == -1) {
            return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = 0};
        }
        int64_t r = ai % bi;
        if (r != 0 && ((r ^ bi) < 0)) {
            r += bi;
        }
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = r};
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    double af = FlCVarToDouble(a);
    double bf = FlCVarToDouble(b);
    double m = af - bf * floor(af / bf);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = m};
}

static inline CVar FlOpBitAnd(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    int64_t ai = FlCheckInt(a, __fl_hint);
    int64_t bi = FlCheckInt(b, __fl_hint);
    return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) ai & (uint64_t) bi)};
}

static inline CVar FlOpBitXor(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    int64_t ai = FlCheckInt(a, __fl_hint);
    int64_t bi = FlCheckInt(b, __fl_hint);
    return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) ai ^ (uint64_t) bi)};
}

static inline CVar FlOpBitOr(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    int64_t ai = FlCheckInt(a, __fl_hint);
    int64_t bi = FlCheckInt(b, __fl_hint);
    return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) ai | (uint64_t) bi)};
}

static inline CVar FlOpShift(CVar a, CVar b, int is_right, const FlSpecHint *__fl_hint) {
    int64_t ai = FlCheckInt(a, __fl_hint);
    int64_t bi = FlCheckInt(b, __fl_hint);
    uint64_t ua = (uint64_t) ai;
    int64_t r;
    if (is_right) {
        if (bi < 0) {
            uint64_t nb = 0ULL - (uint64_t) bi;
            r = (nb >= 64ULL) ? 0 : (int64_t) (ua << nb);
        } else {
            r = ((uint64_t) bi >= 64ULL) ? 0 : (int64_t) (ua >> (uint64_t) bi);
        }
    } else {
        if (bi < 0) {
            uint64_t nb = 0ULL - (uint64_t) bi;
            r = (nb >= 64ULL) ? 0 : (int64_t) (ua >> nb);
        } else {
            r = ((uint64_t) bi >= 64ULL) ? 0 : (int64_t) (ua << (uint64_t) bi);
        }
    }
    return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = r};
}

static inline CVar FlOpRightShift(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    return FlOpShift(a, b, 1, __fl_hint);
}

static inline CVar FlOpLeftShift(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    return FlOpShift(a, b, 0, __fl_hint);
}



static inline bool IsTrue(CVar v) {
    return FlIsTrue(v);
}

static inline int FlCompareIntDouble(int64_t integer, double floating) {
    if (isnan(floating)) return 0;
    if (floating >= 9223372036854775808.0) return -1;
    if (floating < -9223372036854775808.0) return 1;
    int64_t truncated = (int64_t) floating;
    if (integer < truncated) return -1;
    if (integer > truncated) return 1;
    double truncated_as_double = (double) truncated;
    if (floating > truncated_as_double) return -1;
    if (floating < truncated_as_double) return 1;
    return 0;
}

static inline bool FlCmpLt(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        return a.data_.i < b.data_.i;
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) < 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 < FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f < b.data_.f;
    }
}

static inline bool FlCmpGt(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        return a.data_.i > b.data_.i;
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) > 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 > FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f > b.data_.f;
    }
}

static inline bool FlCmpLe(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        return a.data_.i <= b.data_.i;
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) <= 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 <= FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f <= b.data_.f;
    }
}

static inline bool FlCmpGe(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT && b.type_ == VAR_INT), 1)) {
        return a.data_.i >= b.data_.i;
    }
    FlCheckNum(a, __fl_hint);
    FlCheckNum(b, __fl_hint);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) >= 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 >= FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f >= b.data_.f;
    }
}

static inline bool FlCmpEq(CVar a, CVar b) {
    return FlVarEqual(a, b);
}

static inline bool FlCmpNe(CVar a, CVar b) {
    return !FlVarEqual(a, b);
}

static inline CVar FlOpLt(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    return (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = FlCmpLt(a, b, __fl_hint)};
}
static inline CVar FlOpGt(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    return (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = FlCmpGt(a, b, __fl_hint)};
}
static inline CVar FlOpLe(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    return (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = FlCmpLe(a, b, __fl_hint)};
}
static inline CVar FlOpGe(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    return (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = FlCmpGe(a, b, __fl_hint)};
}

static inline CVar FlOpEq(CVar a, CVar b) {
    return (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = FlVarEqual(a, b)};
}

static inline CVar FlOpNe(CVar a, CVar b) {
    return (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = !FlVarEqual(a, b)};
}

static inline CVar FlOpNot(CVar a) {
    return (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = !FlIsTrue(a)};
}

static inline CVar FlOpUnaryMinus(CVar a, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_INT), 1)) {
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) (0ULL - (uint64_t) a.data_.i)};
    }
    FlCheckNum(a, __fl_hint);
    return (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = -a.data_.f};
}

static inline CVar FlOpBitNot(CVar a, const FlSpecHint *__fl_hint) {
    int64_t ai = FlCheckInt(a, __fl_hint);
    return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) (~(uint64_t) ai)};
}

static inline CVar FlOpLen(CVar a, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(a.type_ == VAR_STRING), 1)) {
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) a.data_.s->size_};
    } else if (a.type_ == VAR_STRINGID) {
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((VarString *) a.data_.i)->size_};
    } else if (a.type_ == VAR_TABLE) {
        return (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = FlGetTableSeqLen(a.data_.t)};
    }
    FlRaise(_S, "attempt to get length of a non-string/table value", __fl_hint);
    return (CVar){.type_ = VAR_NIL, .flag_ = 0, .data_.i = 0};
}

static inline int FlFastItoA(int64_t v, char *buf) {
    if (v == 0) {
        buf[0] = '0';
        return 1;
    }
    char tmp[24];
    int i = 0;
    bool neg = false;
    uint64_t u;
    if (v < 0) {
        neg = true;
        u = 0ULL - (uint64_t) v;
    } else {
        u = (uint64_t) v;
    }
    while (u > 0) {
        tmp[i++] = (char) ('0' + (u % 10));
        u /= 10;
    }
    int len = 0;
    if (neg) {
        buf[len++] = '-';
    }
    while (i > 0) {
        buf[len++] = tmp[--i];
    }
    return len;
}

static inline int FlVarToStr(CVar v, char *buf, int buf_size , const FlSpecHint *__fl_hint) {
    switch (v.type_) {
        case VAR_NIL:
            memcpy(buf, "nil", 3);
            buf[3] = '\0';
            return 3;
        case VAR_BOOL:
            if (v.data_.b) {
                memcpy(buf, "true", 4);
                buf[4] = '\0';
                return 4;
            } else {
                memcpy(buf, "false", 5);
                buf[5] = '\0';
                return 5;
            }
        case VAR_INT:
            return FlFastItoA(v.data_.i, buf);
        case VAR_FLOAT: {
            /* Lua 5.4 tostringbuff: %.14g，结果只含数字和符号时补 .0 */
            int flen = snprintf(buf, buf_size, "%.14g", v.data_.f);
            int fi = 0;
            if (flen > 0 && flen < buf_size) {
                if (buf[fi] == '-') fi++;
                for (; fi < flen; fi++) {
                    if (buf[fi] < '0' || buf[fi] > '9') break;
                }
                if (fi == flen && flen + 2 < buf_size) {
                    buf[flen] = '.';
                    buf[flen + 1] = '0';
                    flen += 2;
                }
            }
            return flen;
        }
        case VAR_STRING:
        case VAR_STRINGID:
            FlRaise(_S, "FlVarToStr: string type should be handled by caller", __fl_hint);
            return 0;
        case VAR_TABLE: {
            int __n = snprintf(buf, buf_size - 1, "table(0x%llx", (unsigned long long) (uintptr_t) v.data_.t);
            if (__n > 0 && __n < buf_size - 1) {
                buf[__n] = ')';
                buf[__n + 1] = '\0';
                return __n + 1;
            }
            return __n;
        }
        case VAR_CLOSURE: {
            int __n = snprintf(buf, buf_size - 1, "function(0x%llx", (unsigned long long) (uintptr_t) v.data_.cl);
            if (__n > 0 && __n < buf_size - 1) {
                buf[__n] = ')';
                buf[__n + 1] = '\0';
                return __n + 1;
            }
            return __n;
        }
        default:
            return 0;
    }
}

// Lua 的 .. 只接受字符串和数字，nil / bool / table / function 一律报错。
// 检查放在非字符串分支里，字符串拼接的快路径不受影响。
static inline CVar FlConcat(CVar a, CVar b , const FlSpecHint *__fl_hint) {
    char buf_a[64], buf_b[64];
    const char *sa = buf_a;
    int la;
    const char *sb = buf_b;
    int lb;
    if (__builtin_expect(!!(a.type_ == VAR_STRING), 1)) {
        sa = (a.data_.s)->data_;
        la = (a.data_.s)->size_;
    } else if (a.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) a.data_.i;
        sa = (vs)->data_;
        la = (vs)->size_;
    } else if (a.type_ == VAR_INT) {
        la = FlFastItoA(a.data_.i, buf_a);
    } else if (a.type_ == VAR_FLOAT) {
        la = FlVarToStr(a, buf_a, sizeof(buf_a) , __fl_hint);
    } else {
        FlRaise(_S, "attempt to concatenate a non-string value", __fl_hint);
        return (CVar) {VAR_NIL};
    }

    if (__builtin_expect(!!(b.type_ == VAR_STRING), 1)) {
        sb = (b.data_.s)->data_;
        lb = (b.data_.s)->size_;
    } else if (b.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) b.data_.i;
        sb = (vs)->data_;
        lb = (vs)->size_;
    } else if (b.type_ == VAR_INT) {
        lb = FlFastItoA(b.data_.i, buf_b);
    } else if (b.type_ == VAR_FLOAT) {
        lb = FlVarToStr(b, buf_b, sizeof(buf_b) , __fl_hint);
    } else {
        FlRaise(_S, "attempt to concatenate a non-string value", __fl_hint);
        return (CVar) {VAR_NIL};
    }

    int total = la + lb;
    if (__builtin_expect(!!(total < la || total < lb), 0)) {
        FlRaise(_S, "string concatenation result too long", __fl_hint);
    }
    VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + total, FlInConstInit());
    vs->size_ = total;
    vs->hash_ = 0;
    memcpy(vs->data_, sa, la);
    memcpy(vs->data_ + la, sb, lb);
    CVar result;
    result.type_ = VAR_STRING;
    result.flag_ = 0;
    result.data_.s = vs;
    return result;
}


// string.char(c) 单字节快路径
static inline CVar FlOpConcat(CVar a, CVar b, const FlSpecHint *__fl_hint) {
    return FlConcat(a, b, __fl_hint);
}

static inline CVar FlStringChar1(int64_t c , const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(c < 0 || c > 255), 0)) {
        FlRaise(_S, "bad argument to string.char: value out of range", __fl_hint);
    }
    VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + 1, FlInConstInit());
    vs->size_ = 1;
    vs->hash_ = 0;
    vs->data_[0] = (char) c;
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = vs;
    return r;
}


// string.lower / upper：ASCII 单遍 + 一次 arena 分配
static inline CVar FlStringLower(CVar s) {
    const char *src = 0;
    int len = 0;
    if (__builtin_expect(!!(s.type_ == VAR_STRING), 1)) {
        src = (s.data_.s)->data_;
        len = (s.data_.s)->size_;
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = (vs)->data_;
        len = (vs)->size_;
    } else {
        return FakeluaCallByName(_S, kFlJitType, "string.lower", 1, s);
    }
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + len, FlInConstInit());
    out->size_ = len;
    out->hash_ = 0;
    FlStringLowerBytes(out->data_, src, len);
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

static inline CVar FlStringUpper(CVar s) {
    const char *src = 0;
    int len = 0;
    if (__builtin_expect(!!(s.type_ == VAR_STRING), 1)) {
        src = (s.data_.s)->data_;
        len = (s.data_.s)->size_;
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = (vs)->data_;
        len = (vs)->size_;
    } else {
        return FakeluaCallByName(_S, kFlJitType, "string.upper", 1, s);
    }
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + len, FlInConstInit());
    out->size_ = len;
    out->hash_ = 0;
    FlStringUpperBytes(out->data_, src, len);
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

// string.byte(s, i) 单位置；越界返回 nil
static inline CVar FlStringByte1(CVar s, int64_t i) {
    const char *src = 0;
    int len = 0;
    if (__builtin_expect(!!(s.type_ == VAR_STRING), 1)) {
        src = (s.data_.s)->data_;
        len = (s.data_.s)->size_;
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = (vs)->data_;
        len = (vs)->size_;
    } else {
        return FakeluaCallByName(_S, kFlJitType, "string.byte", 2, s, (CVar) {.type_ = VAR_INT, .data_.i = i});
    }
    if (i < 0) i = len + i + 1;
    if (__builtin_expect(!!(i < 1 || i > len), 0)) return FlAllocMulti(_S, 0);
    return (CVar) {.type_ = VAR_INT, .data_.i = (unsigned char) src[i - 1]};
}

// string.rep(s, n)：s 重复 n 次（无分隔符，最常见形式）
static inline CVar FlStringRep(CVar s, int64_t n) {
    const char *src = 0;
    int len = 0;
    if (__builtin_expect(!!(s.type_ == VAR_STRING), 1)) {
        src = (s.data_.s)->data_;
        len = (s.data_.s)->size_;
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = (vs)->data_;
        len = (vs)->size_;
    } else {
        return FakeluaCallByName(_S, kFlJitType, "string.rep", 2, s, (CVar) {.type_ = VAR_INT, .data_.i = n});
    }
    if (n <= 0 || len == 0) {
        VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + 1, FlInConstInit());
        vs->size_ = 0;
        vs->hash_ = 0;
        vs->data_[0] = '\0';
        CVar r;
        r.type_ = VAR_STRING;
        r.flag_ = 0;
        r.data_.s = vs;
        return r;
    }
    // 防溢出：总长度超过 1G 回退 native。(n, len) 均转为 uint64_t 避免截断
    if ((uint64_t) n > (1073741824ULL / (uint64_t) len)) {
        return FakeluaCallByName(_S, kFlJitType, "string.rep", 2, s, (CVar) {.type_ = VAR_INT, .data_.i = n});
    }
    int64_t total = (int64_t) len * n;
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + total, FlInConstInit());
    out->size_ = total;
    out->hash_ = 0;
    char *dst = out->data_;
    for (int64_t i = 0; i < n; ++i) {
        memcpy(dst, src, len);
        dst += len;
    }
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

// string.reverse(s)：字符串反转
static inline CVar FlStringReverse(CVar s) {
    const char *src = 0;
    int len = 0;
    if (__builtin_expect(!!(s.type_ == VAR_STRING), 1)) {
        src = (s.data_.s)->data_;
        len = (s.data_.s)->size_;
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = (vs)->data_;
        len = (vs)->size_;
    } else {
        return FakeluaCallByName(_S, kFlJitType, "string.reverse", 1, s);
    }
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + len, FlInConstInit());
    out->size_ = len;
    out->hash_ = 0;
    FlStringReverseBytes(out->data_, src, len);
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

// string.find(s, pattern, 1, true) 纯文本子串搜索（plain=true，从位置 1 开始）
static inline CVar FlStringFindPlain(CVar s, CVar pat) {
    const char *src = 0;
    int slen = 0;
    if (__builtin_expect(!!(s.type_ == VAR_STRING), 1)) {
        src = (s.data_.s)->data_;
        slen = (s.data_.s)->size_;
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = (vs)->data_;
        slen = (vs)->size_;
    } else {
        return FakeluaCallByName(_S, kFlJitType, "string.find", 4, s, pat, (CVar) {.type_ = VAR_INT, .data_.i = 1}, (CVar) {.type_ = VAR_BOOL, .data_.b = true});
    }
    const char *psrc = 0;
    int plen = 0;
    if (__builtin_expect(!!(pat.type_ == VAR_STRING), 1)) {
        psrc = (pat.data_.s)->data_;
        plen = (pat.data_.s)->size_;
    } else if (pat.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) pat.data_.i;
        psrc = (vs)->data_;
        plen = (vs)->size_;
    } else {
        return FakeluaCallByName(_S, kFlJitType, "string.find", 4, s, pat, (CVar) {.type_ = VAR_INT, .data_.i = 1}, (CVar) {.type_ = VAR_BOOL, .data_.b = true});
    }
    if (plen == 0) return (CVar) {.type_ = VAR_INT, .data_.i = 1};
    if (plen > slen) return (CVar) {VAR_NIL};
    /* memchr + memcmp，与 lua_pattern::Search 的字面量前缀扫描一致。 */
    const char *const last = src + (slen - plen);
    const char *cur = src;
    while (cur <= last) {
        const void *hit = memchr(cur, psrc[0], (size_t) (last + 1 - cur));
        if (hit == 0) return (CVar) {VAR_NIL};
        const char *cand = (const char *) hit;
        if (plen == 1 || memcmp(cand, psrc, (size_t) plen) == 0) {
            return (CVar) {.type_ = VAR_INT, .data_.i = (int64_t) (cand - src) + 1};
        }
        cur = cand + 1;
    }
    return (CVar) {VAR_NIL};
}

// string.format("%d", int)
static inline CVar FlFormatInt(int64_t v) {
    char buf[32];
    int n = FlFastItoA(v, buf);
    VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + n, FlInConstInit());
    vs->size_ = n;
    vs->hash_ = 0;
    memcpy(vs->data_, buf, (size_t) n);
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = vs;
    return r;
}

// select("#", multi) / select(i, multi) 的内联辅助。
// 空 Multi（含空指针）是 0 个值。编译器把没有实参的 ... 传成 nil，所以 nil 也是 0。
// 其它单个值是 1 个值。
static inline CVar FlSelectHash(CVar vararg) {
    if (vararg.type_ == VAR_MULTI) {
        if (vararg.data_.m == 0) return (CVar) {.type_ = VAR_INT, .data_.i = 0};
        return (CVar) {.type_ = VAR_INT, .data_.i = (int64_t) vararg.data_.m->count};
    }
    if (vararg.type_ == VAR_NIL) return (CVar) {.type_ = VAR_INT, .data_.i = 0};
    return (CVar) {.type_ = VAR_INT, .data_.i = 1};
}

static inline CVar FlSelectIndex(int64_t idx, CVar vararg , const FlSpecHint *__fl_hint) {
    if (vararg.type_ == VAR_MULTI) {
        VarMulti *m = vararg.data_.m;
        int64_t count = (m != 0) ? (int64_t) m->count : 0;
        if (idx < 0) {
            if (idx < -count - 1) FlRaise(_S, "bad argument #1 to 'select': index out of range", __fl_hint);
            idx = count + idx + 1;
        }
        if (idx < 1) FlRaise(_S, "bad argument #1 to 'select': index out of range", __fl_hint);
        if (idx > count || m == 0) return FlAllocMulti(_S, 0);
        uint32_t start = (uint32_t) (idx - 1);
        uint32_t nret = m->count - start;
        if (nret == 1) return m->vars[start];
        return FlSliceMulti(_S, vararg, start);
    }
    // 没有实参的 ... 传进来是 nil，和空 Multi 一样是 0 个值。
    // 正下标返回空，0 和负数都越界。Multi 在上面已经返回，这里碰不到热路径。
    if (vararg.type_ == VAR_NIL) {
        if (idx < 1) FlRaise(_S, "bad argument #1 to 'select': index out of range", __fl_hint);
        return FlAllocMulti(_S, 0);
    }
    /* 其它单个实参是 1 个值。越界下标报错；超过末尾返回 0 个值。 */
    if (idx < 0) {
        if (idx < -2) FlRaise(_S, "bad argument #1 to 'select': index out of range", __fl_hint);
        idx = idx + 2;
    }
    if (idx < 1) FlRaise(_S, "bad argument #1 to 'select': index out of range", __fl_hint);
    if (idx > 1) return FlAllocMulti(_S, 0);
    return vararg;
}


// tonumber 热路径：数字直通；纯十进制整数字符串本地解析；其余回退 native
static inline int FlIsSpaceByte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static inline CVar FlTonumber(CVar v) {
    if (__builtin_expect(!!(v.type_ == VAR_INT || v.type_ == VAR_FLOAT), 1)) return v;
    const char *p = 0;
    int len = 0;
    if (__builtin_expect(!!(v.type_ == VAR_STRING), 1)) {
        p = (v.data_.s)->data_;
        len = (v.data_.s)->size_;
    } else if (v.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) v.data_.i;
        p = (vs)->data_;
        len = (vs)->size_;
    } else {
        return (CVar) {VAR_NIL};
    }
    while (len > 0 && FlIsSpaceByte((unsigned char) p[0])) {
        ++p;
        --len;
    }
    while (len > 0 && FlIsSpaceByte((unsigned char) p[len - 1])) {
        --len;
    }
    if (len <= 0) return (CVar) {VAR_NIL};
    // 0x 十六进制等复杂形式走 native
    if (len >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        return FakeluaCallByName(_S, kFlJitType, "tonumber", 1, v);
    }
    if (len >= 3 && (p[0] == '+' || p[0] == '-') && p[1] == '0' && (p[2] == 'x' || p[2] == 'X')) {
        return FakeluaCallByName(_S, kFlJitType, "tonumber", 1, v);
    }
    int neg = 0;
    int i = 0;
    if (p[0] == '+') {
        i = 1;
    } else if (p[0] == '-') {
        neg = 1;
        i = 1;
    }
    if (i >= len) return (CVar) {VAR_NIL};
    // 含小数点/指数 → native
    {
        int j;
        for (j = i; j < len; ++j) {
            unsigned char c = (unsigned char) p[j];
            if (c == '.' || c == 'e' || c == 'E') {
                return FakeluaCallByName(_S, kFlJitType, "tonumber", 1, v);
            }
            if (c < '0' || c > '9') return (CVar) {VAR_NIL};
        }
    }
    int64_t val = 0;
    for (; i < len; ++i) {
        // 溢出检查：val * 10 + digit > FL_INT64_MAX 时回退到 native（返回 float）
        // 阈值: (FL_INT64_MAX - digit) / 10，等价于 val > (FL_INT64_MAX - digit) / 10
        int digit = p[i] - '0';
        if (val > (FL_INT64_MAX - digit) / 10) {
            return FakeluaCallByName(_S, kFlJitType, "tonumber", 1, v);
        }
        val = val * 10 + digit;
    }
    if (neg) val = -val;
    return (CVar) {.type_ = VAR_INT, .data_.i = val};
}

// 空表预扩到至少 need 个桶（反复 FlTableRehash，空表拷贝成本可忽略）
static inline void FlEnsureTableBuckets(VarTable *tbl, uint32_t need) {
    if (need < 1) need = 1;
    uint32_t target = need - 1;
    target |= target >> 1;
    target |= target >> 2;
    target |= target >> 4;
    target |= target >> 8;
    target |= target >> 16;
    target += 1;
    while (tbl->bucket_count_ < target) {
        FlTableRehash(tbl);
        if (__builtin_expect(!!(tbl->bucket_count_ == 0), 0)) break;
    }
}

// 空表预扩容的节点数组必须能一次分配出来（与 native_table.cpp 的 MovePresizeFits 一致）。
static inline int FlMovePresizeFits(uint64_t count) {
    if (count == 0 || count > 0xFFFFFFFFULL) return 0;
    uint32_t min_buckets = (uint32_t) count;
    uint32_t buckets = min_buckets - 1;
    buckets |= buckets >> 1;
    buckets |= buckets >> 2;
    buckets |= buckets >> 4;
    buckets |= buckets >> 8;
    buckets |= buckets >> 16;
    buckets += 1;
    if (buckets < min_buckets) return 0;
    uint64_t total = (uint64_t) buckets + (uint64_t) (buckets / 2);
    uint64_t bytes = total * sizeof(TableNode) + total * sizeof(uint32_t);
    return bytes <= (1024ULL * 1024ULL);
}

// table.move 内联实现（完整对齐 Lua 5.4 边界/回绕检查与同表重叠后向拷贝）
static inline CVar FlTableMove(CVar src, int64_t f, int64_t e, int64_t t, CVar dst , const FlSpecHint *__fl_hint) {
    if (dst.type_ == VAR_NIL) dst = src;
    if (__builtin_expect(!!(src.type_ != VAR_TABLE || !src.data_.t || dst.type_ != VAR_TABLE || !dst.data_.t), 0)) {
        FlRaise(_S, "bad argument to 'table.move' (table expected)", __fl_hint);
    }
    FlCheckConstTable(dst, __fl_hint);
    if (e >= f) {
        uint64_t count = (uint64_t) e - (uint64_t) f + 1;
        if (__builtin_expect(!!(count == 0 || count > (uint64_t) FL_INT64_MAX), 0)) {
            FlRaise(_S, "bad argument #3 to 'table.move' (too many elements to move)", __fl_hint);
        }
        uint64_t last_off = count - 1;
        if (__builtin_expect(!!(t > 0 && (uint64_t) t > (uint64_t) FL_INT64_MAX - last_off), 0)) {
            FlRaise(_S, "bad argument #4 to 'table.move' (destination wrap around)", __fl_hint);
        }
        int64_t icount = (int64_t) count;
        int same = (src.data_.t == dst.data_.t);
        if (!same && dst.data_.t->count_ == 0 && icount > 8 && t != (int64_t) dst.data_.t->arr_size_ + 1 && FlMovePresizeFits(count)) {
            FlEnsureTableBuckets(dst.data_.t, (uint32_t) icount);
        }
        if (!same || t <= f || t > e) {
            int64_t i;
            for (i = 0; i < icount; ++i) {
                CVar val = FlGetTableInt(src, (int64_t) ((uint64_t) f + (uint64_t) i) , __fl_hint);
                FlSetTableInt(dst, (int64_t) ((uint64_t) t + (uint64_t) i), val , __fl_hint);
            }
        } else {
            int64_t i;
            for (i = icount - 1; i >= 0; --i) {
                CVar val = FlGetTableInt(src, (int64_t) ((uint64_t) f + (uint64_t) i) , __fl_hint);
                FlSetTableInt(dst, (int64_t) ((uint64_t) t + (uint64_t) i), val , __fl_hint);
            }
        }
    }
    return dst;
}


// table.unpack 内联实现（完整对齐 Lua 5.4 区间回绕与单块分配上限检查）
static inline CVar FlTableUnpack(CVar tbl, int64_t start_i, int64_t end_j , const FlSpecHint *__fl_hint) {
    if (start_i > end_j) return FlAllocMulti(_S, 0);
    uint64_t count64 = (uint64_t) end_j - (uint64_t) start_i + 1;
    uint64_t max_unpack = (1024ULL * 1024ULL - sizeof(VarMulti)) / sizeof(CVar);
    if (__builtin_expect(!!(count64 == 0 || count64 > 2147483647ULL || count64 > max_unpack), 0)) {
        FlRaise(_S, "too many results to unpack", __fl_hint);
    }
    uint32_t count = (uint32_t) count64;
    CVar multi = FlAllocMulti(_S, count);
    uint32_t i;
    for (i = 0; i < count; ++i) {
        multi.data_.m->vars[i] = FlGetTableInt(tbl, (int64_t) ((uint64_t) start_i + (uint64_t) i) , __fl_hint);
    }
    return multi;
}


static inline void FlGetTableEntry(CVar tbl, uint32_t idx, CVar *out_k, CVar *out_v) {
    VarTable *gt = tbl.data_.t;
    uint32_t gi = idx;
    uint32_t spec_cnt = gt->spec_count;
    if (__builtin_expect(!!(gi < spec_cnt), 1)) {
        *out_k = gt->spec_keys[gi];
        *out_v = gt->spec_vals[gi];
    } else {
        gi -= spec_cnt;
        if (gi < gt->arr_size_) {
            out_k->type_ = VAR_INT;
            out_k->flag_ = 0;
            out_k->data_.i = (int64_t) gi + 1;
            *out_v = gt->arr_[gi];
        } else {
            gi -= gt->arr_size_;
            if (__builtin_expect(!!(gi >= gt->count_), 0)) {
                out_k->type_ = VAR_NIL;
                out_v->type_ = VAR_NIL;
            } else if (__builtin_expect(!!(gt->bucket_count_ == 0), 1)) {
                *out_k = gt->quick_data_[gi].key;
                *out_v = gt->quick_data_[gi].val;
            } else {
                uint32_t node_idx = gt->active_list_[gi];
                *out_k = gt->nodes_[node_idx].entry.key;
                *out_v = gt->nodes_[node_idx].entry.val;
            }
        }
    }
}

static inline int64_t FlFloorDivQuotient(int64_t a, int64_t b) {
    if (__builtin_expect(!!(b == -1), 0)) {
        return (int64_t) (0ULL - (uint64_t) a);
    }
    int64_t q = a / b;
    int64_t r = a % b;
    if (r != 0 && ((r ^ b) < 0)) {
        q -= 1;
    }
    return q;
}

static inline int64_t FlFloorDivInt(int64_t a, int64_t b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(b == 0), 0)) {
        FlRaise(_S, "floor division by zero", __fl_hint);
    }
    return FlFloorDivQuotient(a, b);
}

static inline int64_t FlModInt(int64_t a, int64_t b, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(b == 0), 0)) {
        FlRaise(_S, "modulo by zero", __fl_hint);
    }
    if (__builtin_expect(!!(b == -1), 0)) {
        return 0;
    }
    int64_t r = a % b;
    if (r != 0 && ((r ^ b) < 0)) {
        r += b;
    }
    return r;
}

static inline double FlModFloat(double a, double b) {
    return a - b * floor(a / b);
}

static inline CVar FlPushNumInt(double d) {
    CVar r;
    if (isfinite(d) && d >= -9223372036854775808.0 && d < 9223372036854775808.0) {
        r.type_ = VAR_INT;
        r.data_.i = (int64_t) d;
    } else {
        r.type_ = VAR_FLOAT;
        r.data_.f = d;
    }
    return r;
}

static inline CVar FlMathFloor(CVar v) {
    if (v.type_ == VAR_INT) return v;
    return FlPushNumInt(floor((double) v.data_.f));
}

static inline CVar FlMathCeil(CVar v) {
    if (v.type_ == VAR_INT) return v;
    return FlPushNumInt(ceil((double) v.data_.f));
}

// Lua 5.4 math.fmod：两整数走整数取模（0 报错、-1 特判为 0 避开溢出），
// 任一浮点恒返回 float（浮点除零是 NaN，不报错）。
static inline CVar FlMathFmod(CVar a, CVar b , const FlSpecHint *__fl_hint) {
    CVar r;
    if (a.type_ == VAR_INT && b.type_ == VAR_INT) {
        int64_t d = b.data_.i;
        if (d == 0) {
            // 错误串结尾不能紧贴右圆括号：本头文件整体以 R 圆括号原始串内嵌进 c_gen，
            // 右圆括号紧跟双引号会提前终止原始串。
            FlRaise(_S, "bad argument #2 to 'fmod': zero divisor", __fl_hint);
        }
        r.type_ = VAR_INT;
        r.data_.i = (d == -1) ? 0 : a.data_.i % d;
        return r;
    }
    r.type_ = VAR_FLOAT;
    r.data_.f = fmod(FlCVarToDouble(a), FlCVarToDouble(b));
    return r;
}


// Lua 5.4 math.modf：整数部分向零取整并按 pushnumint 决定 int/float，
// 无小数部分（整数值或 inf）时小数部分为 +0.0。
static inline CVar FlMathModf(CVar v) {
    double n;
    double ip;
    double fp;
    CVar r;
    r = FlAllocMulti(_S, 2);
    if (v.type_ == VAR_INT) {
        r.data_.m->vars[0] = v;
        r.data_.m->vars[1] = (CVar) {.type_ = VAR_FLOAT, .data_.f = 0.0};
        return r;
    }
    n = (double) v.data_.f;
    ip = (n < 0) ? ceil(n) : floor(n);
    fp = (n == ip) ? 0.0 : n - ip;
    r.data_.m->vars[0] = FlPushNumInt(ip);
    r.data_.m->vars[1] = (CVar) {.type_ = VAR_FLOAT, .data_.f = fp};
    return r;
}

static inline double FlMathLdexp(double value, int64_t exponent) {
    if (exponent > 2147483647LL) exponent = 2147483647LL;
    if (exponent < (-2147483647LL - 1)) exponent = (-2147483647LL - 1);
    return ldexp(value, (int) exponent);
}

static inline int64_t FlRandomInt64(void) {
    uint64_t value = 0;
    for (int i = 0; i < 5; ++i) {
        value = (value << 15) | (uint64_t) (rand() & 0x7fff);
    }
    return (int64_t) value;
}

// 整数 for 步进：用无符号加法探测有符号溢出。溢出返回 0 且不改 *ctrl
//（避免 maxinteger++ 变成 mininteger 后死循环）。continue 仍走 for 的 incr 子句。
static inline int FlForIntAdvance(int64_t *ctrl, int64_t step) {
    int64_t cur = *ctrl;
    int64_t next = (int64_t) ((uint64_t) cur + (uint64_t) step);
    if ((cur ^ step) >= 0 && (next ^ cur) < 0) return 0;
    *ctrl = next;
    return 1;
}

// Lua 5.4 forlimit：无法落入 int64 时按符号裁成 min/max integer；NaN 与负无穷同样处理。
// 返回 1 表示整段跳过。
static inline int FlForLimitToInt(double flim, int64_t step, int64_t *out) {
    int64_t p = 0;
    if (FlDoubleFitsInt64(flim, &p)) {
        *out = p;
        return 0;
    }
    if (!isfinite(flim)) {
        if (flim > 0.0) {
            if (step < 0) return 1;
            *out = FL_INT64_MAX;
            return 0;
        }
        if (step > 0) return 1;
        *out = FL_INT64_MIN;
        return 0;
    }
    if (flim >= FL_INT64_FLOAT_EXCL) {
        if (step < 0) return 1;
        *out = FL_INT64_MAX;
        return 0;
    }
    if (flim < (double) FL_INT64_MIN) {
        if (step > 0) return 1;
        *out = FL_INT64_MIN;
        return 0;
    }
    *out = step > 0 ? (int64_t) floor(flim) : (int64_t) ceil(flim);
    return 0;
}

static inline int64_t FlToIntChecked(double v, const FlSpecHint *__fl_hint) {
    int64_t iv;
    if (__builtin_expect(!!(!FlDoubleFitsInt64(v, &iv)), 0)) {
        FlRaise(_S, "number has no integer representation", __fl_hint);
    }
    return iv;
}

static inline int64_t FlLShiftInt(int64_t a, int64_t b) {
    uint64_t ua = (uint64_t) a;
    if (b < 0) {
        uint64_t nb = 0ULL - (uint64_t) b;
        return (nb >= 64ULL) ? 0 : (int64_t) (ua >> nb);
    }
    return ((uint64_t) b >= 64ULL) ? 0 : (int64_t) (ua << (uint64_t) b);
}

static inline int64_t FlRShiftInt(int64_t a, int64_t b) {
    uint64_t ua = (uint64_t) a;
    if (b < 0) {
        uint64_t nb = 0ULL - (uint64_t) b;
        return (nb >= 64ULL) ? 0 : (int64_t) (ua << nb);
    }
    return ((uint64_t) b >= 64ULL) ? 0 : (int64_t) (ua >> (uint64_t) b);
}

static inline int64_t FlLenInt(CVar v, const FlSpecHint *__fl_hint) {
    if (__builtin_expect(!!(v.type_ == VAR_STRING), 1)) {
        return (int64_t) v.data_.s->size_;
    } else if (v.type_ == VAR_STRINGID) {
        return (int64_t) ((VarString *) v.data_.i)->size_;
    } else if (v.type_ == VAR_TABLE) {
        return FlGetTableSeqLen(v.data_.t);
    }
    FlRaise(_S, "attempt to get length of a non-string/table value", __fl_hint);
    return 0;
}

enum {
    FAKELUA_LOGLEVEL_TRACE = 0,
    FAKELUA_LOGLEVEL_DEBUG = 1,
    FAKELUA_LOGLEVEL_INFO = 2,
    FAKELUA_LOGLEVEL_WARN = 3,
    FAKELUA_LOGLEVEL_ERROR = 4,
    FAKELUA_LOGLEVEL_CRITICAL = 5,
    FAKELUA_LOGLEVEL_OFF = 6
};

static inline void FlLogAt(int level, CVar msg, const char *file, int line, const char *fname) {
    if (level >= GetLogLevel(_S)) {
        FakeluaLogLua(_S, level, msg, file, line, fname);
    }
}

static inline void FlLogTrace(CVar msg, const char *file, int line, const char *fname, const FlSpecHint *__fl_hint) { (void) __fl_hint; FlLogAt(FAKELUA_LOGLEVEL_TRACE, msg, file, line, fname); }
static inline void FlLogDebug(CVar msg, const char *file, int line, const char *fname, const FlSpecHint *__fl_hint) { (void) __fl_hint; FlLogAt(FAKELUA_LOGLEVEL_DEBUG, msg, file, line, fname); }
static inline void FlLogInfo(CVar msg, const char *file, int line, const char *fname, const FlSpecHint *__fl_hint) { (void) __fl_hint; FlLogAt(FAKELUA_LOGLEVEL_INFO, msg, file, line, fname); }
static inline void FlLogWarn(CVar msg, const char *file, int line, const char *fname, const FlSpecHint *__fl_hint) { (void) __fl_hint; FlLogAt(FAKELUA_LOGLEVEL_WARN, msg, file, line, fname); }
static inline void FlLogError(CVar msg, const char *file, int line, const char *fname, const FlSpecHint *__fl_hint) { (void) __fl_hint; FlLogAt(FAKELUA_LOGLEVEL_ERROR, msg, file, line, fname); }
static inline void FlLogCritical(CVar msg, const char *file, int line, const char *fname, const FlSpecHint *__fl_hint) { (void) __fl_hint; FlLogAt(FAKELUA_LOGLEVEL_CRITICAL, msg, file, line, fname); }
