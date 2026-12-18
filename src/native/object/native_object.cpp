#include "native/object/native_object.h"
#include "jit/jit_error_boundary.h"
#include "jit/vm.h"
#include "native/basic/native_basic.h"
#include "native/io/native_io.h"
#include "native/native_common.h"
#include "native/os/native_os.h"
#include "native/runtime/native_runtime.h"
#include "native/utf8/native_utf8.h"
#include "var/var_multi.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>

namespace fakelua {

namespace {

// ---- 对象级版本戳基础设施 ----
// 版本号使用全局单调时间戳（不是每对象的计数器）。语义是「对象自身」粒度：
// 只反映本对象自己的写入，不包含子树；需要子树粒度时由调用方自行聚合。
constexpr uint64_t kMaxVersionStamp = std::numeric_limits<uint64_t>::max();

// 全局时间戳：每次写入分配一个更大的值。饱和而不是回绕，保证单调性永不被破坏。
std::atomic<uint64_t> g_version_seq{0};

#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
// 调试自检开关（默认关闭，仅调试构建存在）。
std::atomic<bool> g_version_debug{false};
// 调试 epoch：每次切换调试开关都递增，使旧对象上记录的哈希失效。
std::atomic<uint64_t> g_debug_epoch{0};
#endif

uint64_t NextVersionStamp() {
    const uint64_t old = g_version_seq.fetch_add(1, std::memory_order_relaxed);
    if (old == kMaxVersionStamp) {
        // fetch_add 已把计数器回绕成 0，这里写回 MAX，之后每次调用都返回 MAX。
        g_version_seq.store(kMaxVersionStamp, std::memory_order_relaxed);
        return kMaxVersionStamp;
    }
    return old + 1;
}

#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
inline void FnvHashBytes(uint64_t &h, const void *data, size_t n) {
    const unsigned char *p = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
}

inline void FnvHashU64(uint64_t &h, uint64_t v) {
    FnvHashBytes(h, &v, sizeof(v));
}
#endif

}// namespace

// CVar ↔ NativeField 转换

CVar NativeFieldToCVar(const NativeField &field, State *s) {
    CVar r{};
    switch (field.kind) {
        case NativeField::Kind::Nil:
            r.type_ = static_cast<int>(VarType::Nil);
            break;
        case NativeField::Kind::Int:
            r.type_ = static_cast<int>(VarType::Int);
            r.data_.i = field.i;
            break;
        case NativeField::Kind::Float:
            r.type_ = static_cast<int>(VarType::Float);
            r.data_.f = field.f;
            break;
        case NativeField::Kind::Bool:
            r.type_ = static_cast<int>(VarType::Bool);
            r.data_.b = field.b;
            break;
        case NativeField::Kind::String:
            if (s != nullptr) {
                r = inter::NativeToFakeluaStringView(s, field.s);
            } else {
                r.type_ = static_cast<int>(VarType::String);
                r.data_.s = field.GetVarString();
            }
            break;
        case NativeField::Kind::Object:
            if (field.obj != nullptr && s != nullptr) {
                r = field.obj->Wrap(s);
            } else {
                r.type_ = static_cast<int>(VarType::Nil);
            }
            break;
        case NativeField::Kind::Table:
            if (field.t != nullptr && (field.table_epoch == 0 || (s != nullptr && s->ArenaEpoch() == field.table_epoch))) {
                r.type_ = static_cast<int>(VarType::Table);
                r.data_.t = field.t;
            } else {
                r.type_ = static_cast<int>(VarType::Nil);
            }
            break;
    }
    return r;
}

NativeField CVarToNativeField(CVar v, State *s) {
    NativeField f;
    const int t = v.type_;

    if (t == static_cast<int>(VarType::Nil)) {
        f.kind = NativeField::Kind::Nil;
    } else if (t == static_cast<int>(VarType::Bool)) {
        f.kind = NativeField::Kind::Bool;
        f.b = v.data_.b;
    } else if (t == static_cast<int>(VarType::Int)) {
        f.kind = NativeField::Kind::Int;
        f.i = v.data_.i;
    } else if (t == static_cast<int>(VarType::Float)) {
        f.kind = NativeField::Kind::Float;
        f.f = v.data_.f;
    } else if (t == static_cast<int>(VarType::String) || t == static_cast<int>(VarType::StringId)) {
        f.kind = NativeField::Kind::String;
        const VarString *vs = (t == static_cast<int>(VarType::String)) ? v.data_.s : reinterpret_cast<const VarString *>(v.data_.i);
        if (vs) {
            f.s = std::string(vs->Str());
            f.vs_dirty = true;
        } else {
            f.kind = NativeField::Kind::Nil;
        }
    } else if (t == static_cast<int>(VarType::Table)) {
        NativeObject *nested = NativeObject::Unwrap(v);
        if (nested) {
            f.kind = NativeField::Kind::Object;
            f.obj = nested;
        } else if (v.data_.t) {
            f.kind = NativeField::Kind::Table;
            f.t = v.data_.t;
            // CONST_FLAG (0x1) 表存在 const_heap 跨帧持久；其余临时表绑定当前帧 epoch，Reset 后自动失效返回 nil。
            f.table_epoch = (v.flag_ & 0x1) ? 0 : (s ? s->ArenaEpoch() : 1);
        }
    }
    // Multi / Closure 类型不做转换，保持 Nil
    return f;
}

// NativeObjectManager 实现

int64_t NativeObjectManager::CreateGroup() {
    int64_t gid = ++next_auto_group_id_;
    if (!group_objects_.contains(gid)) {
        group_objects_[gid] = {};
    }
    return gid;
}

NativeObject *NativeObjectManager::Create(int64_t group_id, const std::string &type_name, int64_t id) {
    if (group_id == 0) {
        ThrowFakeluaException("NativeObjectManager::Create failed: group_id must be specified and non-zero");
    }
    if (id == 0) {
        id = --next_auto_obj_id_;
    }
    auto key = std::make_pair(type_name, id);
    auto it = objects_.find(key);
    if (it != objects_.end()) {
        return it->second;
    }
    auto *obj = NativeObject::Create(group_id, type_name, id);
    obj->impl_->on_rebind_id = [this, obj](int64_t old_id, int64_t new_id) {
        auto old_key = std::make_pair(obj->GetTypeName(), old_id);
        if (auto oit = objects_.find(old_key); oit != objects_.end() && oit->second == obj) {
            objects_.erase(oit);
        }
        objects_[std::make_pair(obj->GetTypeName(), new_id)] = obj;
    };
    objects_[key] = obj;
    group_objects_[group_id].push_back(obj);
    return obj;
}

NativeObject *NativeObjectManager::Get(const std::string &type_name, int64_t id) const {
    auto key = std::make_pair(type_name, id);
    auto it = objects_.find(key);
    return (it != objects_.end()) ? it->second : nullptr;
}

bool NativeObjectManager::DestroySingle(const std::string &type_name, int64_t id) {
    auto key = std::make_pair(type_name, id);
    auto it = objects_.find(key);
    if (it != objects_.end()) {
        NativeObject *obj = it->second;
        int64_t gid = obj->GetGroupId();

        auto git = group_objects_.find(gid);
        if (git != group_objects_.end()) {
            std::erase(git->second, obj);
            if (git->second.empty()) {
                group_objects_.erase(git);
            }
        }

        // 全局对象也可能走 DestroySingle；必须在 Destroy 之前清索引
        for (auto gobj = global_objects_.begin(); gobj != global_objects_.end();) {
            if (gobj->second == obj) {
                gobj = global_objects_.erase(gobj);
            } else {
                ++gobj;
            }
        }

        NativeObject::Destroy(obj);
        zombies_.push_back(obj);
        objects_.erase(it);
        return true;
    }
    return false;
}

// 全局对象（group_id == 0，通过 string key 索引）
NativeObject *NativeObjectManager::GlobalCreate(const std::string &key, const std::string &type_name, int64_t id) {
    auto it = global_objects_.find(key);
    if (it != global_objects_.end()) {
        // key 已存在，直接返回已有对象（与 Create 的幂等语义一致）
        return it->second;
    }
    if (id == 0) {
        id = --next_auto_obj_id_;
    } else if (auto existing = objects_.find(std::make_pair(type_name, id)); existing != objects_.end()) {
        return existing->second;
    }
    // 全局对象 group_id = 0，不加入 group_objects_ 索引
    auto *obj = NativeObject::Create(0, type_name, id);
    obj->impl_->on_rebind_id = [this, obj](int64_t old_id, int64_t new_id) {
        auto old_key = std::make_pair(obj->GetTypeName(), old_id);
        if (auto oit = objects_.find(old_key); oit != objects_.end() && oit->second == obj) {
            objects_.erase(oit);
        }
        objects_[std::make_pair(obj->GetTypeName(), new_id)] = obj;
    };
    objects_[std::make_pair(type_name, id)] = obj;
    global_objects_[key] = obj;
    return obj;
}

NativeObject *NativeObjectManager::GlobalGet(const std::string &key) const {
    auto it = global_objects_.find(key);
    return (it != global_objects_.end()) ? it->second : nullptr;
}

bool NativeObjectManager::GlobalDestroy(const std::string &key) {
    auto it = global_objects_.find(key);
    if (it == global_objects_.end()) {
        return false;
    }
    NativeObject *obj = it->second;
    auto obj_key = std::make_pair(obj->GetTypeName(), obj->GetId());
    if (objects_.erase(obj_key) == 0) {
        std::erase_if(objects_, [obj](const auto &kv) { return kv.second == obj; });
    }
    global_objects_.erase(it);
    NativeObject::Destroy(obj);
    zombies_.push_back(obj);
    return true;
}

size_t NativeObjectManager::DestroyGroup(int64_t group_id) {
    auto git = group_objects_.find(group_id);
    if (git == group_objects_.end()) {
        return 0;
    }

    std::vector<NativeObject *> to_destroy = std::move(git->second);
    group_objects_.erase(git);

    size_t count = 0;
    for (auto *obj: to_destroy) {
        if (obj) {
            auto key = std::make_pair(obj->GetTypeName(), obj->GetId());
            if (objects_.erase(key) == 0) {
                std::erase_if(objects_, [obj](const auto &kv) { return kv.second == obj; });
            }
            NativeObject::Destroy(obj);
            zombies_.push_back(obj);
            count++;
        }
    }
    return count;
}

void NativeObjectManager::Clear() {
    // Purge io-layer caches first so that subsequent FakeluaDeleteState calls
    // (which invoke io::OnStateDeleted) no longer reference freed NativeObjects.
    io::OnNativeObjectManagerCleared(owner_);

    std::unordered_set<NativeObject *> deleted;
    for (auto &[k, v]: objects_) {
        if (v && deleted.insert(v).second) {
            NativeObject::Destroy(v);
            delete v;
        }
    }
    objects_.clear();
    group_objects_.clear();
    global_objects_.clear();
    for (auto *z: zombies_) {
        if (z && deleted.insert(z).second) {
            delete z;
        }
    }
    zombies_.clear();
}

// NativeMethodBridge — 宿主 C++ 成员回调的方法派发桥接

static CVar AllocSpecKeyCVar(State *s, std::string_view key);

CVar NativeMethodBridge(VarClosure *cl, CVar vararg_cvar) {
    if (!cl || cl->upvalue_count < 3 || !cl->upvalues[1]) {
        ThrowFakeluaException("NativeMethodBridge failed: invalid VarClosure metadata");
    }
    auto *state = reinterpret_cast<State *>(cl->upvalues[1]->data_.i);
    if (!state) {
        ThrowFakeluaException("NativeMethodBridge failed: state is null");
    }

    return GuardJitEntry(state, [&]() -> CVar {
        auto *obj = reinterpret_cast<NativeObject *>(cl->upvalues[0]->data_.i);
        if (!obj || !obj->impl_) {
            ThrowFakeluaException("native object is destroyed");
        }
        const std::string_view method_name = KeyToStringView(*cl->upvalues[2]);
        const auto mit = obj->impl_->methods.find(method_name);
        if (mit == obj->impl_->methods.end() || !mit->second) {
            ThrowFakeluaException("NativeMethodBridge failed: obj or method is null");
        }
        const NativeMethod method_copy = mit->second;

        CVar *all_args = nullptr;
        int total_arg_count = 0;
        if (vararg_cvar.type_ == static_cast<int>(VarType::Multi) && vararg_cvar.data_.m) {
            total_arg_count = static_cast<int>(vararg_cvar.data_.m->GetCount());
            all_args = vararg_cvar.data_.m->GetVars();
        }

        // 自动判断 self 传递 (冒号 player:method(...) / 点号 player.method(player, ...) vs fn(...))
        NativeObject *passed_self = (total_arg_count > 0) ? NativeObject::Unwrap(all_args[0]) : nullptr;
        NativeObject *actual_self = (passed_self != nullptr) ? passed_self : obj;

        CVar *call_args = nullptr;
        int call_n = 0;

        if (passed_self != nullptr) {
            call_args = all_args + 1;
            call_n = total_arg_count - 1;
        } else {
            call_args = all_args;
            call_n = total_arg_count;
        }

        return method_copy(actual_self, state, call_args, call_n);
    });
}

// spec_get / spec_set 实现

// 在 arena 中分配一份供 spec_keys 使用的字符串键 CVar。
static CVar AllocSpecKeyCVar(State *s, std::string_view key) {
    auto &alloc = s->GetValueAllocator();
    const size_t klen = key.size();
    auto *vs = static_cast<VarString *>(alloc.Alloc(sizeof(VarString) + klen + 1));
    *reinterpret_cast<int *>(vs) = static_cast<int>(klen);
    *reinterpret_cast<uint32_t *>(reinterpret_cast<char *>(vs) + sizeof(int)) = 0u;
    char *buf = reinterpret_cast<char *>(vs) + sizeof(VarString);
    if (klen > 0) {
        std::memcpy(buf, key.data(), klen);
    }
    buf[klen] = '\0';

    CVar ck{};
    ck.type_ = static_cast<int>(VarType::String);
    ck.flag_ = 0;
    ck.data_.s = vs;
    return ck;
}

// 在现有 spec_keys 快照中按字符串查找键下标；未找到返回 -1。
static int FindSpecKeyIndex(const VarTable *tbl, std::string_view key) {
    if (!tbl->spec_keys || tbl->spec_count == 0) return -1;
    for (uint32_t i = 0; i < tbl->spec_count; ++i) {
        const CVar &ck = tbl->spec_keys[i];
        if (ck.type_ != static_cast<int>(VarType::String) || !ck.data_.s) continue;
        if (ck.data_.s->Str() == key) return static_cast<int>(i);
    }
    return -1;
}

// 保证 spec_keys/spec_vals 至少能容纳 need 个槽；不足时按 2 倍扩容并拷贝旧内容。
// 旧数组留在 arena 中直到帧结束，与 RefreshSpecKeys 全量重建的分配策略一致，
// 但扩容后已有键的 VarString 可直接复用，不再逐键重分配。
static void EnsureSpecCapacity(VarTable *tbl, NativeObjectSpec *spec, State *s, uint32_t need) {
    if (need <= spec->spec_cap && tbl->spec_keys && tbl->spec_vals) return;

    uint32_t new_cap = spec->spec_cap == 0 ? 4u : spec->spec_cap;
    while (new_cap < need) {
        new_cap *= 2u;
    }

    auto &alloc = s->GetValueAllocator();
    auto *new_keys = static_cast<CVar *>(alloc.Alloc(sizeof(CVar) * new_cap));
    auto *new_vals = static_cast<CVar *>(alloc.Alloc(sizeof(CVar) * new_cap));
    if (tbl->spec_count > 0 && tbl->spec_keys && tbl->spec_vals) {
        std::memcpy(new_keys, tbl->spec_keys, sizeof(CVar) * tbl->spec_count);
        std::memcpy(new_vals, tbl->spec_vals, sizeof(CVar) * tbl->spec_count);
    }
    tbl->spec_keys = new_keys;
    tbl->spec_vals = new_vals;
    spec->spec_cap = new_cap;
}

// 依据 obj->impl_->kv 的当前内容，重建 tbl 的 spec_keys / spec_vals 快照数组，
// 使 pairs()/next() 迭代结果能反映最新字段集合。
// 嵌套 Object 字段经 NativeFieldToCVar → Wrap 只生成轻量壳（不再递归 RefreshSpecKeys）。
// 由 EnsureNativeSpecSnapshot 在首次遍历时调用；之后 NativeSpecSet 增量维护快照。
void RefreshSpecKeys(VarTable *tbl, const NativeObject *obj, State *s) {
    auto *spec = static_cast<NativeObjectSpec *>(tbl->spec);
    const auto &kv = obj->impl_->kv;
    const size_t n = kv.size();
    const uint64_t cur_epoch = (s && s->InterpConstAlloc()) ? 0 : (s ? s->ArenaEpoch() : 0);

    if (n == 0) {
        tbl->spec_keys = nullptr;
        tbl->spec_vals = nullptr;
        tbl->spec_count = 0;
        if (spec) {
            spec->spec_cap = 0;
            spec->snapshot_ready = true;
            spec->snapshot_epoch = cur_epoch;
        }
        return;
    }

    EnsureSpecCapacity(tbl, spec, s, static_cast<uint32_t>(n));
    tbl->spec_count = static_cast<uint32_t>(n);

    size_t i = 0;
    for (const auto &[k, v]: kv) {
        tbl->spec_keys[i] = AllocSpecKeyCVar(s, k);
        // NativeFieldToCVar 对 Object 调用 Wrap：此时 Wrap 不再建快照，故不会沿嵌套树爆炸。
        tbl->spec_vals[i] = NativeFieldToCVar(v, s);
        ++i;
    }
    if (spec) {
        spec->snapshot_ready = true;
        spec->snapshot_epoch = cur_epoch;
    }
}

void EnsureNativeSpecSnapshotSlow(VarTable *tbl) {
    if (!tbl || !tbl->spec || tbl->spec_get != reinterpret_cast<void *>(NativeSpecGet)) return;
    auto *spec = static_cast<NativeObjectSpec *>(tbl->spec);
    State *s = spec->state;
    if (spec->snapshot_ready) {
        if (spec->snapshot_epoch == 0 || (s && spec->snapshot_epoch == s->ArenaEpoch())) {
            return;
        }
        tbl->spec_keys = nullptr;
        tbl->spec_vals = nullptr;
        tbl->spec_count = 0;
        spec->spec_cap = 0;
        spec->snapshot_ready = false;
    }
    NativeObject *obj = spec->obj;
    if (!obj || !obj->Alive() || !s) {
        spec->snapshot_ready = true;
        spec->snapshot_epoch = s ? s->ArenaEpoch() : 0;
        return;
    }
    RefreshSpecKeys(tbl, obj, s);
}

// JIT / c_runtime_header 入口：在读取 spec_count 做 GET_TABLE_ENTRY 遍历前确保快照已建。
extern "C" void FlEnsureNativeSpecSnapshot(VarTable *tbl) {
    EnsureNativeSpecSnapshotSlow(tbl);
}

CVar NativeSpecGet(VarTable *tbl, CVar k, bool *finish) {
    auto *spec = static_cast<NativeObjectSpec *>(tbl->spec);
    NativeObject *obj = spec->obj;
    State *s = spec->state;

    if (!obj || !obj->impl_) {
        *finish = true;
        return {};
    }

    const std::string_view key = KeyToStringView(k);
    if (key.empty()) {
        // key 类型不是字符串，回退到 VarTable 哈希表
        *finish = false;
        return {};
    }

    *finish = true;

    // 1. 优先查找属性 KV 字段（透明哈希，避免每次构造 std::string）
    const auto &kv = obj->impl_->kv;
    const auto it = kv.find(key);
    if (it != kv.end()) {
        return NativeFieldToCVar(it->second, s);
    }

    // 2. 查找绑定的 C++ 成员方法 Methods
    const auto &methods = obj->impl_->methods;
    const auto mit = methods.find(key);
    if (mit != methods.end()) {
        auto &alloc = s->GetValueAllocator();

        auto *uv0 = static_cast<CVar *>(alloc.Alloc(sizeof(CVar)));
        uv0->type_ = static_cast<int>(VarType::Int);
        uv0->data_.i = reinterpret_cast<int64_t>(obj);

        auto *uv1 = static_cast<CVar *>(alloc.Alloc(sizeof(CVar)));
        uv1->type_ = static_cast<int>(VarType::Int);
        uv1->data_.i = reinterpret_cast<int64_t>(s);

        auto *uv2 = static_cast<CVar *>(alloc.Alloc(sizeof(CVar)));
        *uv2 = AllocSpecKeyCVar(s, key);

        auto *cl = static_cast<VarClosure *>(alloc.Alloc(sizeof(VarClosure) + 3 * sizeof(CVar *)));
        cl->func_ptr = reinterpret_cast<void *>(NativeMethodBridge);
        cl->upvalue_count = 3;
        cl->expected_arg_count = 1;
        cl->is_vararg = true;
        cl->code_str = nullptr;
        cl->upvalues[0] = uv0;
        cl->upvalues[1] = uv1;
        cl->upvalues[2] = uv2;

        CVar res{};
        res.type_ = static_cast<int>(VarType::Closure);
        res.data_.cl = cl;
        return res;
    }

    // 3. 字段与方法均未定义，默认返回 nil
    CVar nil_cvar{};
    nil_cvar.type_ = static_cast<int>(VarType::Nil);
    return nil_cvar;
}

void NativeSpecSet(VarTable *tbl, CVar k, CVar v, bool *finish) {
    auto *spec = static_cast<NativeObjectSpec *>(tbl->spec);
    NativeObject *obj = spec->obj;
    if (!obj || !obj->impl_) {
        *finish = true;
        return;
    }

    const std::string_view key = KeyToStringView(k);
    if (key.empty()) {
        *finish = false;
        return;
    }

    *finish = true;
    State *s = spec->state;

    if (spec->snapshot_ready) {
        const bool epoch_stale = (spec->snapshot_epoch != 0 && (!s || spec->snapshot_epoch != s->ArenaEpoch()));
        const bool const_snapshot_at_runtime = (spec->snapshot_epoch == 0 && (!s || !s->InterpConstAlloc()));
        if (epoch_stale || const_snapshot_at_runtime) {
            tbl->spec_keys = nullptr;
            tbl->spec_vals = nullptr;
            tbl->spec_count = 0;
            spec->spec_cap = 0;
            spec->snapshot_ready = false;
        }
    }

    // 快照尚未建立：只写 kv，保持惰性；首次 pairs/next/GET_TABLE_ENTRY 再 RefreshSpecKeys。
    if (!spec->snapshot_ready) {
        if (v.type_ == static_cast<int>(VarType::Nil)) {
            if (auto it = obj->impl_->kv.find(key); it != obj->impl_->kv.end()) {
                obj->impl_->kv.erase(it);
            }
        } else {
            auto new_field = CVarToNativeField(v, s);
            if (auto it = obj->impl_->kv.find(key); it != obj->impl_->kv.end()) {
                it->second = std::move(new_field);
            } else {
                obj->impl_->kv.emplace(std::string(key), std::move(new_field));
            }
            obj->TouchVersion();
            return;
        }
        obj->TouchVersion();
        return;
    }

    // 快照已存在：增量维护（更新已有键 / 追加 / swap-remove），避免每次 O(n) 全量重建。
    if (v.type_ == static_cast<int>(VarType::Nil)) {
        if (auto it = obj->impl_->kv.find(key); it != obj->impl_->kv.end()) {
            obj->impl_->kv.erase(it);
        }
        obj->TouchVersion();
        const int idx = FindSpecKeyIndex(tbl, key);
        if (idx >= 0 && tbl->spec_count > 0) {
            const uint32_t uidx = static_cast<uint32_t>(idx);
            const uint32_t last = tbl->spec_count - 1;
            if (uidx != last) {
                tbl->spec_keys[uidx] = tbl->spec_keys[last];
                tbl->spec_vals[uidx] = tbl->spec_vals[last];
            }
            tbl->spec_count = last;
        }
        return;
    }

    auto new_field = CVarToNativeField(v, s);
    auto it = obj->impl_->kv.find(key);
    if (it != obj->impl_->kv.end()) {
        it->second = std::move(new_field);
    } else {
        it = obj->impl_->kv.emplace(std::string(key), std::move(new_field)).first;
    }
    obj->TouchVersion();
    const CVar new_val = NativeFieldToCVar(it->second, s);

    const int idx = FindSpecKeyIndex(tbl, key);
    if (idx >= 0) {
        tbl->spec_vals[static_cast<uint32_t>(idx)] = new_val;
        return;
    }

    EnsureSpecCapacity(tbl, spec, s, tbl->spec_count + 1);
    const uint32_t i = tbl->spec_count;
    tbl->spec_keys[i] = AllocSpecKeyCVar(s, key);
    tbl->spec_vals[i] = new_val;
    tbl->spec_count = i + 1;
}

// NativeObject 公开实现

NativeObject::NativeObject(std::string type_name) : impl_(new Impl{std::move(type_name)}) {
    // 创建本身也是一次变化：分配一个全新的时间戳，保证新对象的版本号大于任何既有记录。
    version_ = NextVersionStamp();
#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
    if (g_version_debug.load(std::memory_order_relaxed)) RefreshDebugHash();
#endif
}

NativeObject::~NativeObject() {
    // 触发销毁回调，让拥有者释放关联的 C++ 资源（在 impl_ 仍有效时调用）。
    if (impl_ && impl_->finalizer) impl_->finalizer(this);
    delete impl_;
    impl_ = nullptr;
}

bool NativeObject::Alive() const {
    return impl_ != nullptr;
}

void NativeObject::SetFinalizer(const std::function<void(NativeObject *self)> &fn) {
    if (!impl_) return;
    impl_->finalizer = fn;
    TouchVersion();
}

NativeObject *NativeObject::Create(int64_t group_id, std::string type_name, int64_t id) {
    // group_id == 0 表示全局对象（不属于任何 group），由 NativeObjectManager::GlobalCreate 使用。
    auto *obj = new NativeObject(std::move(type_name));
    obj->impl_->id = id;
    obj->impl_->group_id = group_id;
    return obj;
}

void NativeObject::Destroy(NativeObject *obj) {
    if (!obj || !obj->impl_) return;
    if (obj->impl_->finalizer) {
        auto fn = std::move(obj->impl_->finalizer);
        obj->impl_->finalizer = nullptr;
        fn(obj);
    }
    // 不维护父子边索引：销毁前调用方必须已从所有父对象字段中移除该对象。
    delete obj->impl_;
    obj->impl_ = nullptr;
}

CVar NativeObject::Wrap(State *s) const {
    if (!impl_ || !s) {
        return inter::NativeToFakeluaNil(s);
    }
    auto &alloc = s->GetValueAllocator();

    // 分发 VarTable 壳（arena，帧内有效）
    auto *vtbl = static_cast<VarTable *>(alloc.Alloc(sizeof(VarTable)));
    *vtbl = VarTable{};
    for (auto &qd: vtbl->quick_data_) {
        qd.key.type_ = static_cast<int>(VarType::Nil);
        qd.val.type_ = static_cast<int>(VarType::Nil);
    }
    vtbl->free_list_idx_ = VarTable::INVALID_INDEX;

    // 分发 NativeObjectSpec（arena，帧内有效）
    auto *spec = static_cast<NativeObjectSpec *>(alloc.Alloc(sizeof(NativeObjectSpec)));
    spec->obj = const_cast<NativeObject *>(this);// C++ 堆，跨帧持久
    spec->state = s;
    spec->spec_cap = 0;
    spec->snapshot_ready = false;

    vtbl->spec = spec;
    vtbl->spec_get = reinterpret_cast<void *>(NativeSpecGet);
    vtbl->spec_set = reinterpret_cast<void *>(NativeSpecSet);

    // 惰性快照：不在 Wrap 时填充 spec_keys/spec_vals，也不递归 Wrap 嵌套对象。
    // pairs/next/GET_TABLE_ENTRY 首次遍历时 EnsureNativeSpecSnapshot 再建快照；
    // 嵌套对象以轻量壳形式出现在快照 vals 中，其自身快照仍保持惰性。
    vtbl->spec_keys = nullptr;
    vtbl->spec_vals = nullptr;
    vtbl->spec_count = 0;

    CVar r{};
    r.type_ = static_cast<int>(VarType::Table);
    r.data_.t = vtbl;
    return r;
}

NativeObject *NativeObject::Unwrap(CVar v) {
    if (v.type_ != static_cast<int>(VarType::Table)) return nullptr;
    const VarTable *tbl = v.data_.t;
    if (!tbl || tbl->spec_get != reinterpret_cast<void *>(NativeSpecGet)) return nullptr;
    auto *obj = static_cast<NativeObjectSpec *>(tbl->spec)->obj;
    if (!obj || !obj->impl_) return nullptr;
    return obj;
}

const std::string &NativeObject::GetTypeName() const {
    static const std::string kDead;
    if (!impl_) return kDead;
    return impl_->type_name;
}

bool NativeObject::Has(std::string_view key) const {
    if (!impl_) return false;
    return impl_->kv.find(key) != impl_->kv.end();
}

void NativeObject::Del(std::string_view key) {
    if (!impl_) return;
    auto it = impl_->kv.find(key);
    if (it == impl_->kv.end()) {
        // 删除不存在的 key 仍然算一次写，保持「任何写都 bump」的简单语义。
        TouchVersion();
        return;
    }
    impl_->kv.erase(it);
    TouchVersion();
}

void NativeObject::Clear() {
    if (!impl_) return;
    impl_->kv.clear();
    impl_->methods.clear();
    TouchVersion();
}

void NativeObject::RegisterMethod(std::string_view name, NativeMethod method) {
    if (!impl_) return;
    if (auto it = impl_->methods.find(name); it != impl_->methods.end()) {
        it->second = std::move(method);
    } else {
        impl_->methods.emplace(std::string(name), std::move(method));
    }
    TouchVersion();
}

bool NativeObject::HasMethod(std::string_view name) const {
    if (!impl_) return false;
    return impl_->methods.find(name) != impl_->methods.end();
}

void NativeObject::UnregisterMethod(std::string_view name) {
    if (!impl_) return;
    if (auto it = impl_->methods.find(name); it != impl_->methods.end()) {
        impl_->methods.erase(it);
    }
    TouchVersion();
}

size_t NativeObject::Size() const {
    return impl_ ? impl_->kv.size() : 0;
}

// Set 系列
void NativeObject::SetNil(std::string_view key) {
    if (!impl_) return;
    auto it = impl_->kv.find(key);
    if (it != impl_->kv.end()) {
        impl_->kv.erase(it);
    }
    TouchVersion();
}

template<typename Map>
static NativeField &FindOrCreateField(Map &kv, std::string_view key) {
    if (auto it = kv.find(key); it != kv.end()) {
        return it->second;
    }
    return kv.emplace(std::string(key), NativeField{}).first->second;
}

void NativeObject::SetInt(std::string_view key, int64_t val) {
    if (!impl_) return;
    auto &f = FindOrCreateField(impl_->kv, key);
    f.kind = NativeField::Kind::Int;
    f.i = val;
    f.obj = nullptr;
    TouchVersion();
}

void NativeObject::SetFloat(std::string_view key, double val) {
    if (!impl_) return;
    auto &f = FindOrCreateField(impl_->kv, key);
    f.kind = NativeField::Kind::Float;
    f.f = val;
    f.obj = nullptr;
    TouchVersion();
}

void NativeObject::SetBool(std::string_view key, bool val) {
    if (!impl_) return;
    auto &f = FindOrCreateField(impl_->kv, key);
    f.kind = NativeField::Kind::Bool;
    f.b = val;
    f.obj = nullptr;
    TouchVersion();
}

void NativeObject::SetString(std::string_view key, std::string_view val) {
    if (!impl_) return;
    auto &f = FindOrCreateField(impl_->kv, key);
    f.kind = NativeField::Kind::String;
    f.s.assign(val.data(), val.size());
    f.vs_dirty = true;
    f.obj = nullptr;
    TouchVersion();
}

void NativeObject::SetObject(std::string_view key, NativeObject *obj) {
    if (!impl_) return;
    auto &f = FindOrCreateField(impl_->kv, key);
    f.kind = NativeField::Kind::Object;
    f.obj = obj;
    TouchVersion();
}

void NativeObject::SetFromCVar(std::string_view key, CVar v) {
    if (!impl_) return;
    FindOrCreateField(impl_->kv, key) = CVarToNativeField(v);
    TouchVersion();
}

// Get 系列
int64_t NativeObject::GetInt(std::string_view key, int64_t def) const {
    if (!impl_) return def;
    const auto it = impl_->kv.find(key);
    if (it == impl_->kv.end()) return def;
    const auto &f = it->second;
    if (f.kind == NativeField::Kind::Int) return f.i;
    if (f.kind == NativeField::Kind::Float) {
        int64_t iv = 0;
        if (DoubleFitsInt64(f.f, &iv)) return iv;
        if (!std::isfinite(f.f) || f.f < static_cast<double>(INT64_MIN) || f.f >= static_cast<double>(INT64_MAX) + 1.0) {
            return def;
        }
        return static_cast<int64_t>(f.f);
    }
    return def;
}

double NativeObject::GetFloat(std::string_view key, double def) const {
    if (!impl_) return def;
    const auto it = impl_->kv.find(key);
    if (it == impl_->kv.end()) return def;
    const auto &f = it->second;
    if (f.kind == NativeField::Kind::Float) return f.f;
    if (f.kind == NativeField::Kind::Int) return static_cast<double>(f.i);
    return def;
}

bool NativeObject::GetBool(std::string_view key, bool def) const {
    if (!impl_) return def;
    const auto it = impl_->kv.find(key);
    if (it == impl_->kv.end()) return def;
    const auto &f = it->second;
    if (f.kind == NativeField::Kind::Bool) return f.b;
    return def;
}

std::string NativeObject::GetString(std::string_view key, std::string_view def) const {
    if (!impl_) return std::string(def);
    const auto it = impl_->kv.find(key);
    if (it == impl_->kv.end()) return std::string(def);
    const auto &f = it->second;
    if (f.kind == NativeField::Kind::String) return f.s;
    return std::string(def);
}

NativeObject *NativeObject::GetObject(std::string_view key) const {
    if (!impl_) return nullptr;
    const auto it = impl_->kv.find(key);
    if (it == impl_->kv.end()) return nullptr;
    const auto &f = it->second;
    if (f.kind == NativeField::Kind::Object) return f.obj;
    return nullptr;
}

CVar NativeObject::GetAsCVar(std::string_view key, State *s) const {
    if (!impl_) {
        CVar r{};
        r.type_ = static_cast<int>(VarType::Nil);
        return r;
    }
    const auto it = impl_->kv.find(key);
    if (it == impl_->kv.end()) {
        CVar r{};
        r.type_ = static_cast<int>(VarType::Nil);
        return r;
    }
    return NativeFieldToCVar(it->second, s);
}

int64_t NativeObject::GetId() const {
    return impl_ ? impl_->id : 0;
}

void NativeObject::SetId(int64_t id) {
    if (!impl_) return;
    const int64_t old_id = impl_->id;
    if (old_id == id) return;
    impl_->id = id;
    if (impl_->on_rebind_id) {
        impl_->on_rebind_id(old_id, id);
    }
    TouchVersion();
}

int64_t NativeObject::GetGroupId() const {
    return impl_ ? impl_->group_id : 0;
}

void NativeObject::SetGroupId(int64_t group_id) {
    if (!impl_) return;
    impl_->group_id = group_id;
    TouchVersion();
}

// Iterate（只读快照）
void NativeObject::ForEach(const std::function<void(std::string_view, NativeObject::FieldKind)> &fn) const {
    if (!impl_) return;
    for (const auto &[k, v]: impl_->kv) {
        fn(k, static_cast<NativeObject::FieldKind>(static_cast<int>(v.kind)));
    }
}

// RegisterNativeObjectApi — 自动注册内置原生对象 API：
//   - new_native_obj(type, id, [group_id]) -> NativeObject (Wrap 壳)
//   - get_native_obj(type, id) -> NativeObject (Wrap 壳) 或 nil
//   - del_native_obj(type, id) -> bool
//   - del_native_group(group_id) -> count (批处理销毁整个组空间的所有对象)

NativeObjectManager &GetNativeObjectManager(State *s) {
    return s->GetNativeObjectManager();
}

void RegisterNativeObjectApi(State *s) {
    // new_native_group() -> group_id (由系统统一自增分配唯一 group_id)
    RegisterNativeFunction(s, "new_native_group", 0, false, [](State *state, CVar * /*args*/, int /*n*/) -> CVar {
        int64_t gid = state->GetNativeObjectManager().CreateGroup();
        return inter::NativeToFakeluaInt(state, gid);
    });

    // new_native_obj(group_id, type, id) -> NativeObject (Wrap 壳)
    RegisterNativeFunction(s, "new_native_obj", 3, false, [](State *state, CVar *args, int n) -> CVar {
        CVar arg0 = inter::GetNativeArg(state, args, n, 0);
        CVar arg1 = inter::GetNativeArg(state, args, n, 1);
        CVar arg2 = inter::GetNativeArg(state, args, n, 2);

        if (arg0.type_ == static_cast<int>(VarType::Nil)) {
            ThrowFakeluaException("new_native_obj failed: group_id is required");
        }

        int64_t group_id = inter::FakeluaToNative<int64_t>(state, arg0);
        std::string type_name = inter::FakeluaToNative<std::string>(state, arg1);
        int64_t id = inter::FakeluaToNative<int64_t>(state, arg2);

        NativeObject *obj = state->GetNativeObjectManager().Create(group_id, type_name, id);
        return obj->Wrap(state);
    });

    // get_native_obj(type, id) -> NativeObject (Wrap 壳) 或 nil
    RegisterNativeFunction(s, "get_native_obj", 2, false, [](State *state, CVar *args, int n) -> CVar {
        CVar arg0 = inter::GetNativeArg(state, args, n, 0);
        CVar arg1 = inter::GetNativeArg(state, args, n, 1);

        if (arg0.type_ == static_cast<int>(VarType::Nil) || arg1.type_ == static_cast<int>(VarType::Nil)) {
            return inter::NativeToFakeluaNil(state);
        }

        std::string type_name = inter::FakeluaToNative<std::string>(state, arg0);
        int64_t id = inter::FakeluaToNative<int64_t>(state, arg1);

        NativeObject *obj = state->GetNativeObjectManager().Get(type_name, id);
        if (!obj) {
            return inter::NativeToFakeluaNil(state);
        }
        return obj->Wrap(state);
    });

    // del_native_group(group_id) -> count (批处理一口气注销释放整个 group_id 下的所有对象)
    RegisterNativeFunction(s, "del_native_group", 1, false, [](State *state, CVar *args, int n) -> CVar {
        CVar arg0 = inter::GetNativeArg(state, args, n, 0);
        int64_t group_id = (arg0.type_ != static_cast<int>(VarType::Nil)) ? inter::FakeluaToNative<int64_t>(state, arg0) : 0;

        size_t count = state->GetNativeObjectManager().DestroyGroup(group_id);
        return inter::NativeToFakeluaInt(state, static_cast<int64_t>(count));
    });

    // new_global_obj(key, type) -> NativeObject (通过 string key 创建全局对象，无需 group_id)
    RegisterNativeFunction(s, "new_global_obj", 2, false, [](State *state, CVar *args, int n) -> CVar {
        CVar arg0 = inter::GetNativeArg(state, args, n, 0);
        CVar arg1 = inter::GetNativeArg(state, args, n, 1);

        std::string key = inter::FakeluaToNative<std::string>(state, arg0);
        std::string type_name = inter::FakeluaToNative<std::string>(state, arg1);

        NativeObject *obj = state->GetNativeObjectManager().GlobalCreate(key, type_name);
        return obj->Wrap(state);
    });

    // get_global_obj(key) -> NativeObject (Wrap 壳) 或 nil (按 string key 查找全局对象)
    RegisterNativeFunction(s, "get_global_obj", 1, false, [](State *state, CVar *args, int n) -> CVar {
        CVar arg0 = inter::GetNativeArg(state, args, n, 0);
        std::string key = inter::FakeluaToNative<std::string>(state, arg0);

        NativeObject *obj = state->GetNativeObjectManager().GlobalGet(key);
        if (!obj) {
            return inter::NativeToFakeluaNil(state);
        }
        return obj->Wrap(state);
    });

    // del_global_obj(key) -> bool (按 string key 销毁单个全局对象)
    RegisterNativeFunction(s, "del_global_obj", 1, false, [](State *state, CVar *args, int n) -> CVar {
        CVar arg0 = inter::GetNativeArg(state, args, n, 0);
        std::string key = inter::FakeluaToNative<std::string>(state, arg0);

        bool ok = state->GetNativeObjectManager().GlobalDestroy(key);
        return inter::NativeToFakeluaBool(state, ok);
    });

    // 自动注册内置标准库 API
    math::RegisterMathLibraryApi(s);
    table::RegisterTableLibraryApi(s);
    string::RegisterStringLibraryApi(s);
    basic::RegisterBasicLibraryApi(s);
    os::RegisterOsLibraryApi(s);
    utf8::RegisterUtf8LibraryApi(s);
    io::RegisterIoLibraryApi(s);
    runtime::RegisterSelfhostRuntimeApi(s);
}

// ---- 对象级变更版本号实现 ----

uint64_t NativeObject::GetVersion() const {
    // Impl 释放后仍保留最后一次版本号，避免销毁后版本“归零”破坏单调性。
    return version_;
}

bool NativeObject::IsChangedSince(uint64_t version) const {
    return version_ > version;
}

void NativeObject::SetVersionDebugEnabled(bool enabled) {
#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
    g_version_debug.store(enabled, std::memory_order_relaxed);
    // 失效旧 epoch 的哈希：关闭期间发生的写入不会被误判为“漏标”。
    g_debug_epoch.fetch_add(1, std::memory_order_relaxed);
#else
    // 默认构建不含哈希字段，开关为空操作。
    (void) enabled;
#endif
}

void NativeObject::MarkModified() {
    if (!impl_) return;
    TouchVersion();
}

void NativeObject::TouchVersion() {
    if (!impl_) return;
    // 只提升本对象自己的版本号：不向父对象传播，也不影响子对象。
    // 不做任何父子边簿记，写入代价是 O(1)，与树的深度和子对象数量无关。
    const uint64_t stamp = NextVersionStamp();
    if (version_ < stamp) version_ = stamp;
#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
    if (g_version_debug.load(std::memory_order_relaxed)) RefreshDebugHash();
#endif
}

#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
void NativeObject::RefreshDebugHash() {
    if (!impl_) return;
    impl_->debug_hash = ComputeContentHash(this);
    impl_->debug_hash_epoch = g_debug_epoch.load(std::memory_order_relaxed);
}

uint64_t NativeObject::ComputeContentHash(const NativeObject *obj) {
    if (!obj || !obj->impl_) return 0;
    uint64_t h = 1469598103934665603ULL;

    // 字段：按 key 排序保证哈希与 unordered_map 的遍历顺序无关。
    std::vector<const std::pair<const std::string, NativeField> *> fields;
    fields.reserve(obj->impl_->kv.size());
    for (const auto &item: obj->impl_->kv) fields.push_back(&item);
    std::sort(fields.begin(), fields.end(), [](const auto *a, const auto *b) { return a->first < b->first; });
    FnvHashU64(h, fields.size());
    for (const auto *item: fields) {
        const auto &key = item->first;
        const auto &f = item->second;
        FnvHashU64(h, key.size());
        FnvHashBytes(h, key.data(), key.size());
        FnvHashU64(h, static_cast<uint64_t>(f.kind));
        switch (f.kind) {
            case NativeField::Kind::Nil:
                break;
            case NativeField::Kind::Int:
                FnvHashU64(h, static_cast<uint64_t>(f.i));
                break;
            case NativeField::Kind::Float: {
                // 用位模式哈希，避免 NaN/负值转整数的未定义行为。
                uint64_t bits = 0;
                std::memcpy(&bits, &f.f, sizeof(bits));
                FnvHashU64(h, bits);
                break;
            }
            case NativeField::Kind::Bool:
                FnvHashU64(h, static_cast<uint64_t>(f.b));
                break;
            case NativeField::Kind::String:
                FnvHashU64(h, f.s.size());
                FnvHashBytes(h, f.s.data(), f.s.size());
                break;
            case NativeField::Kind::Object:
                FnvHashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(f.obj)));
                break;
            case NativeField::Kind::Table:
                FnvHashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(f.t)));
                break;
        }
    }

    // 方法：只对名字排序哈希（std::function 无稳定内容表示）。
    std::vector<const std::string *> method_names;
    method_names.reserve(obj->impl_->methods.size());
    for (const auto &item: obj->impl_->methods) method_names.push_back(&item.first);
    std::sort(method_names.begin(), method_names.end(), [](const std::string *a, const std::string *b) { return *a < *b; });
    FnvHashU64(h, method_names.size());
    for (const auto *name: method_names) {
        FnvHashU64(h, name->size());
        FnvHashBytes(h, name->data(), name->size());
    }

    FnvHashU64(h, static_cast<uint64_t>(obj->impl_->id));
    FnvHashU64(h, static_cast<uint64_t>(obj->impl_->group_id));
    return h;
}
#endif

bool NativeObject::SelfCheck(const NativeObject *obj, bool recursive) {
#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
    if (obj && obj->impl_ && g_version_debug.load(std::memory_order_relaxed)) {
        // 内容哈希比对：若某次写入绕过了对象 API（因此没有 TouchVersion），
        // 记录下来的哈希会与真实内容不一致。
        const uint64_t debug_epoch = g_debug_epoch.load(std::memory_order_relaxed);
        if (obj->impl_->debug_hash_epoch != 0 && obj->impl_->debug_hash_epoch == debug_epoch && obj->impl_->debug_hash != ComputeContentHash(obj)) {
            return false;
        }
    }
#else
    (void) obj;
#endif
    // 不维护父子边，也不做子树递归：版本号是「对象自身」粒度。
    // recursive 参数为兼容保留，当前忽略。
    (void) recursive;
    return true;
}

}// namespace fakelua
