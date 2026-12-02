#include "native/table/native_table.h"
#include "compile/c_runtime_header.h"
#include "interp/func_proto.h"
#include "native/native_common.h"
#include "native/object/native_object.h"
#include "native/string/native_string.h"
#include "state/state.h"
#include "util/exception.h"
#include "util/number_util.h"
#include "var/var.h"
#include "var/var_closure.h"
#include "var/var_multi.h"
#include "var/var_string.h"
#include "var/var_table.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace fakelua::table {

using string::GetStringArgView;

// 宿主侧 VarTable 操作核心。
// 这些辅助函数必须与 c_runtime_header.h 中对应的 Fl* 运行时函数保持一致的哈希
// 计算、桶布局与 rehash 策略。JIT 生成的代码和宿主 C++ 会读写同一批 VarTable，
// 只要两侧对「键落在哪个桶」的判断出现分歧，一侧写入的键在另一侧就会查不到。
namespace {

constexpr int kNilType = static_cast<int>(VarType::Nil);
constexpr int kIntType = static_cast<int>(VarType::Int);
constexpr int kFloatType = static_cast<int>(VarType::Float);
constexpr int kStringType = static_cast<int>(VarType::String);
constexpr int kStringIdType = static_cast<int>(VarType::StringId);

uint32_t IntKeyHash(int64_t k) {
    return static_cast<uint32_t>(k ^ (k >> 32));
}

// 与 c_runtime_header.h 的 VarHash 宏对应。
uint32_t VarKeyHash(CVar k) {
    switch (k.type_) {
        case kNilType:
            return 0;
        case static_cast<int>(VarType::Bool):
            return k.data_.b ? 1 : 0;
        case kIntType:
            return IntKeyHash(k.data_.i);
        case kFloatType: {
            uint64_t bits = 0;
            std::memcpy(&bits, &k.data_.f, sizeof(bits));
            return static_cast<uint32_t>(bits ^ (bits >> 32));
        }
        case kStringType:
            return k.data_.s->Hash();
        case kStringIdType:
            return reinterpret_cast<const VarString *>(k.data_.i)->Hash();
        case static_cast<int>(VarType::Table):
            return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(k.data_.t) ^ (reinterpret_cast<uintptr_t>(k.data_.t) >> 32));
        case static_cast<int>(VarType::Closure):
            return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(k.data_.cl) ^ (reinterpret_cast<uintptr_t>(k.data_.cl) >> 32));
        default:
            return 0;
    }
}

// 与 c_runtime_header.h 的 VarEqual 宏对应。
bool VarKeyEqual(CVar a, CVar b) {
    const bool a_str = (a.type_ == kStringType || a.type_ == kStringIdType);
    const bool b_str = (b.type_ == kStringType || b.type_ == kStringIdType);
    if (a_str && b_str) {
        return KeyToStringView(a) == KeyToStringView(b);
    }
    if (a.type_ == kIntType && b.type_ == kFloatType) {
        return Int64DoubleEqual(a.data_.i, b.data_.f);
    }
    if (a.type_ == kFloatType && b.type_ == kIntType) {
        return Int64DoubleEqual(b.data_.i, a.data_.f);
    }
    if (a.type_ != b.type_) return false;
    switch (a.type_) {
        case kNilType:
            return true;
        case static_cast<int>(VarType::Bool):
            return a.data_.b == b.data_.b;
        case kIntType:
            return a.data_.i == b.data_.i;
        case kFloatType:
            return a.data_.f == b.data_.f;
        case static_cast<int>(VarType::Table):
            return a.data_.t == b.data_.t;
        case static_cast<int>(VarType::Closure):
            return a.data_.cl == b.data_.cl;
        default:
            return false;
    }
}

// 与 c_runtime_header.h 的 FlTableHasIntKey 对应。必须查 spec，否则特化表的 # 会把
// spec_count（含 a=1 这种字符串键）当成数组长度。
bool TableHasIntKey(const VarTable *t, int64_t k) {
    if (t->spec_get) {
        using SpecGetFn = CVar (*)(VarTable *, CVar, bool *);
        auto get_fn = reinterpret_cast<SpecGetFn>(t->spec_get);
        CVar key_cvar{kIntType};
        key_cvar.data_.i = k;
        bool finish = false;
        CVar r = get_fn(const_cast<VarTable *>(t), key_cvar, &finish);
        if (finish) return r.type_ != kNilType;
    }
    if (static_cast<uint64_t>(k) - 1 < t->arr_size_) return t->arr_[k - 1].type_ != kNilType;
    if (t->spec_count > 0 && t->spec_keys && t->spec_vals) {
        for (uint32_t i = 0; i < t->spec_count; ++i) {
            if (TableHelper::VarKeyEqualInt(t->spec_keys[i], k) && t->spec_vals[i].type_ != kNilType) return true;
        }
    }
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            const auto &qd = t->quick_data_[i];
            if (qd.key.type_ == kIntType && qd.key.data_.i == k && qd.val.type_ != kNilType) return true;
        }
        return false;
    }
    const uint32_t mask = t->bucket_count_ - 1;
    const auto *curr = &t->nodes_[IntKeyHash(k) & mask];
    while (true) {
        if (curr->entry.key.type_ == kIntType && curr->entry.key.data_.i == k && curr->entry.val.type_ != kNilType) return true;
        if (curr->next == VarTable::INVALID_INDEX) return false;
        curr = &t->nodes_[curr->next];
    }
}

int64_t SeqScanFrom(const VarTable *t, int64_t base) {
    while (base < INT64_MAX && TableHasIntKey(t, base + 1)) {
        base++;
    }
    return base;
}

bool SeqCacheable(const VarTable *t) {
    return t->spec == nullptr && t->spec_count == 0;
}

// 与 c_runtime_header.h 的 FlSeqNoteIntSet 对应；对同一次写入重复调用是幂等的。
void SeqNoteIntSet(VarTable *t, int64_t k, bool is_nil) {
    if (!t || t->seq_len_valid_ == 0) return;
    if (!SeqCacheable(t)) {
        t->seq_len_valid_ = 0;
        return;
    }
    if (is_nil) {
        if (k >= 1 && k <= t->seq_len_) t->seq_len_ = k - 1;
        return;
    }
    if (t->seq_len_ < INT64_MAX && k == t->seq_len_ + 1) t->seq_len_ = SeqScanFrom(t, k);
}

// 与 c_runtime_header.h 的 NORMALIZE_TABLE_KEY 对应：整数值的浮点键归一化为整数键，
// 使 t[2.0] 与 t[2] 命中同一个槽。
CVar NormalizeTableKey(CVar k) {
    if (k.type_ == kFloatType) {
        int64_t iv = 0;
        if (DoubleFitsInt64(k.data_.f, &iv)) {
            k.type_ = kIntType;
            k.data_.i = iv;
        }
    }
    return k;
}

uint32_t NextPowerOfTwo(uint32_t v) {
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return v + 1;
}

// 与 HeapAllocator::BLOCK_SIZE 一致：一次 Alloc 不能超过一块。
constexpr uint64_t kEngineAllocBlock = 1024ULL * 1024ULL;

// table.unpack 的多返回值必须落在一块临时内存里（VarMulti 头 + count 个 CVar）。
constexpr uint64_t kMaxUnpackResults = (kEngineAllocBlock - sizeof(VarMulti)) / sizeof(CVar);

// base + delta 的数学结果已证明落在 int64 内。用无符号加法避免有符号溢出。
int64_t OffsetIndex(int64_t base, int64_t delta) {
    return static_cast<int64_t>(static_cast<uint64_t>(base) + static_cast<uint64_t>(delta));
}

// 空表预扩容的节点数组必须能一次分配出来。装不下就跳过预扩，改由逐元素插入。
// count 超出 uint32 时桶数本身无法表示，同样不能预扩。
bool MovePresizeFits(uint64_t count) {
    if (count == 0 || count > std::numeric_limits<uint32_t>::max()) return false;
    const uint32_t min_buckets = static_cast<uint32_t>(count);
    const uint32_t buckets = NextPowerOfTwo(min_buckets);
    if (buckets < min_buckets) return false;
    const uint64_t total = static_cast<uint64_t>(buckets) + static_cast<uint64_t>(buckets / 2);
    const uint64_t bytes = total * sizeof(VarTable::TableNode) + total * sizeof(uint32_t);
    return bytes <= kEngineAllocBlock;
}

void TableRehashTo(State *s, VarTable *tbl, uint32_t min_buckets);

// 与 c_runtime_header.h 的 FlTableInsertRaw 对应。溢出节点耗尽时返回 false，
// 由调用方扩容后重试。
bool TableInsertRaw(VarTable *tbl, CVar key, CVar val, uint32_t hash) {
    const uint32_t mask = tbl->bucket_count_ - 1;
    const uint32_t idx = hash & mask;
    auto *main_node = &tbl->nodes_[idx];
    if (main_node->entry.key.type_ == kNilType) {
        static_cast<CVar &>(main_node->entry.key) = key;
        static_cast<CVar &>(main_node->entry.val) = val;
        main_node->entry.hash = hash;
        main_node->next = VarTable::INVALID_INDEX;
        main_node->active_pos = tbl->count_;
        tbl->active_list_[tbl->count_] = idx;
        tbl->count_++;
        return true;
    }
    uint32_t curr_idx = idx;
    while (true) {
        auto *curr = &tbl->nodes_[curr_idx];
        if (curr->entry.hash == hash && VarKeyEqual(curr->entry.key, key)) {
            static_cast<CVar &>(curr->entry.val) = val;
            return true;
        }
        if (curr->next == VarTable::INVALID_INDEX) break;
        curr_idx = curr->next;
    }
    if (tbl->free_list_idx_ == VarTable::INVALID_INDEX) return false;
    const uint32_t new_node_idx = tbl->free_list_idx_;
    auto *new_node = &tbl->nodes_[new_node_idx];
    tbl->free_list_idx_ = new_node->next;
    static_cast<CVar &>(new_node->entry.key) = key;
    static_cast<CVar &>(new_node->entry.val) = val;
    new_node->entry.hash = hash;
    new_node->next = main_node->next;
    main_node->next = new_node_idx;
    new_node->active_pos = tbl->count_;
    tbl->active_list_[tbl->count_] = new_node_idx;
    tbl->count_++;
    return true;
}

// 与 c_runtime_header.h 的 FlTableRehash 对应。内容不变，故序列长度缓存无需失效。
void TableRehash(State *s, VarTable *tbl) {
    TableRehashTo(s, tbl, 0);
}

// min_buckets>0 时至少扩到该容量（用于 table.move 预扩空目标表，避免逐次翻倍 rehash）。
void TableRehashTo(State *s, VarTable *tbl, uint32_t min_buckets) {
    const uint32_t old_count = tbl->count_;
    const uint32_t old_bucket_count = tbl->bucket_count_;
    auto *old_nodes = tbl->nodes_;

    uint32_t new_bucket_count = NextPowerOfTwo(old_count + 1);
    if (new_bucket_count <= old_bucket_count) new_bucket_count = old_bucket_count * 2;
    if (min_buckets > new_bucket_count) new_bucket_count = NextPowerOfTwo(min_buckets);
    if (new_bucket_count < 1) new_bucket_count = 1;

    auto &alloc = s->GetValueAllocator();
    while (true) {
        const uint32_t overflow_count = new_bucket_count / 2;
        const uint32_t total_nodes = new_bucket_count + overflow_count;
        const size_t nodes_size = total_nodes * sizeof(VarTable::TableNode);
        auto *buffer = static_cast<char *>(alloc.Alloc(nodes_size + total_nodes * sizeof(uint32_t)));
        auto *new_nodes = reinterpret_cast<VarTable::TableNode *>(buffer);
        auto *new_active_list = reinterpret_cast<uint32_t *>(buffer + nodes_size);
        for (uint32_t i = 0; i < total_nodes; ++i) {
            new_nodes[i].entry.key.type_ = kNilType;
            new_nodes[i].next = VarTable::INVALID_INDEX;
            new_nodes[i].active_pos = VarTable::INVALID_INDEX;
        }

        auto *prev_nodes = tbl->nodes_;
        auto *prev_active_list = tbl->active_list_;
        const uint32_t prev_bucket_count = tbl->bucket_count_;
        const uint32_t prev_count = tbl->count_;
        const uint32_t prev_free_list_idx = tbl->free_list_idx_;

        tbl->nodes_ = new_nodes;
        tbl->active_list_ = new_active_list;
        tbl->bucket_count_ = new_bucket_count;
        tbl->count_ = 0;
        if (overflow_count > 0) {
            for (uint32_t i = 0; i + 1 < overflow_count; ++i) {
                tbl->nodes_[new_bucket_count + i].next = new_bucket_count + i + 1;
            }
            tbl->nodes_[new_bucket_count + overflow_count - 1].next = VarTable::INVALID_INDEX;
            tbl->free_list_idx_ = new_bucket_count;
        } else {
            tbl->free_list_idx_ = VarTable::INVALID_INDEX;
        }

        bool success = true;
        if (old_bucket_count == 0) {
            for (uint32_t i = 0; i < old_count; ++i) {
                const auto &qd = tbl->quick_data_[i];
                if (!TableInsertRaw(tbl, qd.key, qd.val, qd.hash)) {
                    success = false;
                    break;
                }
            }
        } else {
            for (uint32_t i = 0; i < old_bucket_count && success; ++i) {
                uint32_t curr_idx = i;
                while (curr_idx != VarTable::INVALID_INDEX) {
                    const auto *old_node = &old_nodes[curr_idx];
                    if (old_node->entry.key.type_ != kNilType) {
                        if (!TableInsertRaw(tbl, old_node->entry.key, old_node->entry.val, old_node->entry.hash)) {
                            success = false;
                            break;
                        }
                    }
                    curr_idx = old_node->next;
                }
            }
        }
        if (success) return;

        tbl->nodes_ = prev_nodes;
        tbl->active_list_ = prev_active_list;
        tbl->bucket_count_ = prev_bucket_count;
        tbl->count_ = prev_count;
        tbl->free_list_idx_ = prev_free_list_idx;
        new_bucket_count *= 2;
    }
}

bool TableArrResizeInsert(State *s, VarTable *tbl, int64_t k, CVar v);

// 通用的键写入，与 FlSetTableImpl 的插入路径对应（不含 nil 删除）。
void TableSetNonNil(State *s, VarTable *tbl, CVar key, CVar val, uint32_t hash) {
    if (tbl->bucket_count_ == 0) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            auto &qd = tbl->quick_data_[i];
            if (qd.hash == hash && VarKeyEqual(qd.key, key)) {
                static_cast<CVar &>(qd.val) = val;
                return;
            }
        }
        if (tbl->count_ < VarTable::QUICK_DATA_SIZE) {
            auto &qd = tbl->quick_data_[tbl->count_];
            static_cast<CVar &>(qd.key) = key;
            static_cast<CVar &>(qd.val) = val;
            qd.hash = hash;
            tbl->count_++;
            return;
        }
        if (key.type_ == kIntType && TableArrResizeInsert(s, tbl, key.data_.i, val)) return;
        TableRehash(s, tbl);
    }
    if (tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == VarTable::INVALID_INDEX) {
        if (key.type_ == kIntType && TableArrResizeInsert(s, tbl, key.data_.i, val)) return;
        TableRehash(s, tbl);
    }
    TableInsertRaw(tbl, key, val, hash);
}

// nil 删除：从 quick_data_ 或桶链中摘除键，与 FlSetTableImpl 的删除路径对应。
void TableDelete(VarTable *tbl, CVar key, uint32_t hash) {
    if (tbl->count_ == 0) return;
    if (tbl->bucket_count_ == 0) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            auto &qd = tbl->quick_data_[i];
            if (qd.hash == hash && VarKeyEqual(qd.key, key)) {
                if (i + 1 < tbl->count_) tbl->quick_data_[i] = tbl->quick_data_[tbl->count_ - 1];
                tbl->count_--;
                return;
            }
        }
        return;
    }
    const uint32_t mask = tbl->bucket_count_ - 1;
    const uint32_t idx = hash & mask;
    auto *curr = &tbl->nodes_[idx];
    if (curr->entry.key.type_ == kNilType) return;

    const auto unlink_from_active = [&](uint32_t node_idx, uint32_t pos) {
        const uint32_t last_node_idx = tbl->active_list_[tbl->count_ - 1];
        if (node_idx != last_node_idx) {
            tbl->active_list_[pos] = last_node_idx;
            tbl->nodes_[last_node_idx].active_pos = pos;
        }
    };

    if (curr->entry.hash == hash && VarKeyEqual(curr->entry.key, key)) {
        if (curr->next != VarTable::INVALID_INDEX) {
            // 主位置被删除且存在冲突链：把链上下一个节点提升到主位置，
            // 这样「主位置为 nil 即整条链为空」的不变式得以保持。
            const uint32_t next_idx = curr->next;
            auto *next_node = &tbl->nodes_[next_idx];
            unlink_from_active(next_idx, next_node->active_pos);
            next_node->active_pos = VarTable::INVALID_INDEX;
            curr->entry = next_node->entry;
            curr->next = next_node->next;
            next_node->next = tbl->free_list_idx_;
            tbl->free_list_idx_ = next_idx;
        } else {
            unlink_from_active(idx, curr->active_pos);
            curr->active_pos = VarTable::INVALID_INDEX;
            curr->entry.key.type_ = kNilType;
        }
        tbl->count_--;
        return;
    }

    uint32_t prev_idx = idx;
    uint32_t curr_idx = curr->next;
    while (curr_idx != VarTable::INVALID_INDEX) {
        auto *node = &tbl->nodes_[curr_idx];
        if (node->entry.hash == hash && VarKeyEqual(node->entry.key, key)) {
            unlink_from_active(curr_idx, node->active_pos);
            node->active_pos = VarTable::INVALID_INDEX;
            tbl->nodes_[prev_idx].next = node->next;
            node->next = tbl->free_list_idx_;
            tbl->free_list_idx_ = curr_idx;
            tbl->count_--;
            return;
        }
        prev_idx = curr_idx;
        curr_idx = node->next;
    }
}

// 仅查哈希部分的整数键（不含 spec 与数组部分）。
CVar TableHashGetInt(const VarTable *t, int64_t k) {
    const CVar nil{kNilType};
    if (t->count_ == 0) return nil;
    const uint32_t hash = IntKeyHash(k);
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            const auto &qd = t->quick_data_[i];
            if (qd.hash == hash && qd.key.type_ == kIntType && qd.key.data_.i == k) return qd.val;
        }
        return nil;
    }
    const auto *curr = &t->nodes_[hash & (t->bucket_count_ - 1)];
    while (true) {
        if (curr->entry.hash == hash && curr->entry.key.type_ == kIntType && curr->entry.key.data_.i == k) return curr->entry.val;
        if (curr->next == VarTable::INVALID_INDEX) return nil;
        curr = &t->nodes_[curr->next];
    }
}

void TableArrGrow(State *s, VarTable *tbl) {
    const uint32_t cap = tbl->arr_cap_ ? tbl->arr_cap_ * 2 : 4;
    auto *na = static_cast<CVar *>(s->GetValueAllocator().Alloc(static_cast<size_t>(cap) * sizeof(CVar)));
    if (tbl->arr_size_ > 0) std::memcpy(na, tbl->arr_, static_cast<size_t>(tbl->arr_size_) * sizeof(CVar));
    tbl->arr_ = na;
    tbl->arr_cap_ = cap;
}

// 与 c_runtime_header.h 的 FlArrSetInt 对应：数组末尾追加后把哈希部分紧随其后的整数键迁入数组。
bool TableArrSetInt(State *s, VarTable *tbl, int64_t k, CVar v) {
    const uint64_t idx = static_cast<uint64_t>(k) - 1;
    if (idx < tbl->arr_size_) {
        tbl->arr_[idx] = v;
        return true;
    }
    if (idx != tbl->arr_size_ || v.type_ == kNilType || tbl->spec_set) return false;
    if (tbl->arr_size_ == tbl->arr_cap_) TableArrGrow(s, tbl);
    tbl->arr_[tbl->arr_size_++] = v;
    while (tbl->count_ != 0) {
        const int64_t nk = static_cast<int64_t>(tbl->arr_size_) + 1;
        const CVar hv = TableHashGetInt(tbl, nk);
        if (hv.type_ == kNilType) break;
        CVar key{kIntType};
        key.data_.i = nk;
        TableDelete(tbl, key, IntKeyHash(nk));
        if (tbl->arr_size_ == tbl->arr_cap_) TableArrGrow(s, tbl);
        tbl->arr_[tbl->arr_size_++] = hv;
    }
    return true;
}

// 与 c_runtime_header.h 的 FlArrTryResize 对应（Lua computesizes 规则）。
bool TableArrTryResize(State *s, VarTable *tbl, int64_t nk) {
    uint32_t nums[32] = {};
    uint64_t total = 0;
    const auto count_key = [&](int64_t kk) {
        if (kk >= 1 && kk <= (int64_t{1} << 30)) {
            nums[kk == 1 ? 0 : 64 - __builtin_clzll(static_cast<uint64_t>(kk) - 1)]++;
            total++;
        }
    };
    for (uint32_t i = 0; i < tbl->arr_size_; ++i) {
        if (tbl->arr_[i].type_ != kNilType) count_key(static_cast<int64_t>(i) + 1);
    }
    for (uint32_t i = 0; i < tbl->count_; ++i) {
        const auto &e = tbl->bucket_count_ == 0 ? tbl->quick_data_[i] : tbl->nodes_[tbl->active_list_[i]].entry;
        if (e.key.type_ == kIntType) count_key(e.key.data_.i);
    }
    count_key(nk);
    uint64_t a = 0, optimal = 0, two = 1;
    for (uint32_t i = 0; i < 31 && total > two / 2; ++i, two <<= 1) {
        a += nums[i];
        if (a > two / 2) optimal = two;
    }
    if (optimal <= tbl->arr_size_) return false;

    const uint32_t old_size = tbl->arr_size_;
    auto *na = static_cast<CVar *>(s->GetValueAllocator().Alloc(static_cast<size_t>(optimal) * sizeof(CVar)));
    if (old_size > 0) std::memcpy(na, tbl->arr_, static_cast<size_t>(old_size) * sizeof(CVar));
    std::memset(static_cast<void *>(na + old_size), 0, static_cast<size_t>(optimal - old_size) * sizeof(CVar));
    tbl->arr_ = na;
    tbl->arr_cap_ = static_cast<uint32_t>(optimal);
    tbl->arr_size_ = static_cast<uint32_t>(optimal);
    for (uint64_t j = old_size + 1; j <= optimal && tbl->count_ != 0; ++j) {
        const CVar hv = TableHashGetInt(tbl, static_cast<int64_t>(j));
        if (hv.type_ == kNilType) continue;
        CVar key{kIntType};
        key.data_.i = static_cast<int64_t>(j);
        TableDelete(tbl, key, IntKeyHash(static_cast<int64_t>(j)));
        tbl->arr_[j - 1] = hv;
    }
    while (tbl->count_ != 0) {
        const int64_t nk2 = static_cast<int64_t>(tbl->arr_size_) + 1;
        const CVar hv = TableHashGetInt(tbl, nk2);
        if (hv.type_ == kNilType) break;
        CVar key{kIntType};
        key.data_.i = nk2;
        TableDelete(tbl, key, IntKeyHash(nk2));
        if (tbl->arr_size_ == tbl->arr_cap_) TableArrGrow(s, tbl);
        tbl->arr_[tbl->arr_size_++] = hv;
    }
    return true;
}

// 整数键 k 要插入已写满的哈希部分前调用；返回 true 表示 k 已写入数组或哈希空位。
bool TableArrResizeInsert(State *s, VarTable *tbl, int64_t k, CVar v) {
    if (tbl->spec_set) return false;
    const bool full = tbl->bucket_count_ == 0 ? tbl->count_ >= VarTable::QUICK_DATA_SIZE : (tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == VarTable::INVALID_INDEX);
    if (!full) return false;
    if (!TableArrTryResize(s, tbl, k)) return false;
    if (TableArrSetInt(s, tbl, k, v)) return true;
    CVar key{kIntType};
    key.data_.i = k;
    const uint32_t hash = IntKeyHash(k);
    if (tbl->bucket_count_ == 0) {
        if (tbl->count_ < VarTable::QUICK_DATA_SIZE) {
            auto &qd = tbl->quick_data_[tbl->count_];
            static_cast<CVar &>(qd.key) = key;
            static_cast<CVar &>(qd.val) = v;
            qd.hash = hash;
            tbl->count_++;
            return true;
        }
    } else {
        if (tbl->count_ < tbl->bucket_count_ && tbl->free_list_idx_ != VarTable::INVALID_INDEX) {
            TableInsertRaw(tbl, key, v, hash);
            return true;
        }
    }
    return false;
}

constexpr int kConstFlag = 0x1;

void CheckConstTable(State *s, CVar tbl) {
    if ((tbl.flag_ & kConstFlag) && (!s || !s->InterpConstAlloc())) {
        ThrowFakeluaException("attempt to modify a const table");
    }
}

template<typename Comp>
void SafeMergeSort(std::vector<CVar> &vec, Comp &&comp) {
    const size_t n = vec.size();
    if (n <= 1) return;
    std::vector<CVar> tmp(n);
    for (size_t width = 1; width < n; width *= 2) {
        for (size_t left = 0; left < n; left += 2 * width) {
            const size_t mid = std::min(left + width, n);
            const size_t right = std::min(left + 2 * width, n);
            size_t i = left;
            size_t j = mid;
            size_t k = left;
            while (i < mid && j < right) {
                if (comp(vec[j], vec[i])) {
                    tmp[k++] = vec[j++];
                } else {
                    tmp[k++] = vec[i++];
                }
            }
            while (i < mid) tmp[k++] = vec[i++];
            while (j < right) tmp[k++] = vec[j++];
            for (size_t p = left; p < right; ++p) {
                vec[p] = tmp[p];
            }
        }
    }
}

}// namespace

bool TableHelper::VarKeyEqualInt(CVar k, int64_t idx) {
    if (k.type_ == static_cast<int>(VarType::Int)) {
        return k.data_.i == idx;
    }
    if (k.type_ == static_cast<int>(VarType::Float)) {
        return Int64DoubleEqual(idx, k.data_.f);
    }
    return false;
}

// 返回连续整数键前缀长度，与 # 运算符（FlGetTableSeqLen）语义一致。此前这里返回的是
// 「最大整数键」，与 JIT 内联的 table.insert 用的 # 语义不同，同一段脚本会因为调用点
// 是否被内联而得到不同结果。
void TableHelper::ForEachKV(CVar tbl, const std::function<void(CVar key, CVar val)> &fn) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t || !fn) return;
    VarTable *t = tbl.data_.t;
    // NativeObject 壳可能尚未填充 spec_keys；pairs/next 遍历前按需建快照。
    EnsureNativeSpecSnapshot(t);

    if (t->spec_keys && t->spec_vals && t->spec_count > 0) {
        for (uint32_t i = 0; i < t->spec_count; ++i) {
            if (t->spec_keys[i].type_ == static_cast<int>(VarType::Nil)) continue;
            if (t->spec_vals[i].type_ == static_cast<int>(VarType::Nil)) continue;
            fn(t->spec_keys[i], t->spec_vals[i]);
        }
    }

    for (uint32_t i = 0; i < t->arr_size_; ++i) {
        if (t->arr_[i].type_ == static_cast<int>(VarType::Nil)) continue;
        CVar key{static_cast<int>(VarType::Int)};
        key.data_.i = static_cast<int64_t>(i) + 1;
        fn(key, t->arr_[i]);
    }

    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            const auto &qd = t->quick_data_[i];
            if (qd.key.type_ == static_cast<int>(VarType::Nil)) continue;
            if (qd.val.type_ == static_cast<int>(VarType::Nil)) continue;
            fn(qd.key, qd.val);
        }
    } else if (t->nodes_ && t->active_list_) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            uint32_t node_idx = t->active_list_[i];
            const auto &entry = t->nodes_[node_idx].entry;
            if (entry.key.type_ == static_cast<int>(VarType::Nil)) continue;
            if (entry.val.type_ == static_cast<int>(VarType::Nil)) continue;
            fn(entry.key, entry.val);
        }
    }
}

std::vector<TableKV> TableHelper::CollectKVPairs(CVar tbl) {
    std::vector<TableKV> result;
    ForEachKV(tbl, [&](CVar k, CVar v) { result.push_back({k, v}); });
    return result;
}

TableHelper::NextKVStatus TableHelper::NextKV(CVar tbl, CVar key, CVar &out_key, CVar &out_val) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return NextKVStatus::kEnd;
    VarTable *t = tbl.data_.t;
    EnsureNativeSpecSnapshot(t);

    auto advance_from = [&](int region, uint32_t pos) -> NextKVStatus {
        if (region == 0) {
            if (t->spec_keys && t->spec_vals && t->spec_count > 0) {
                for (uint32_t i = pos; i < t->spec_count; ++i) {
                    if (t->spec_keys[i].type_ != kNilType && t->spec_vals[i].type_ != kNilType) {
                        out_key = t->spec_keys[i];
                        out_val = t->spec_vals[i];
                        return NextKVStatus::kFound;
                    }
                }
            }
            region = 1;
            pos = 0;
        }
        if (region == 1) {
            for (uint32_t i = pos; i < t->arr_size_; ++i) {
                if (t->arr_[i].type_ != kNilType) {
                    out_key = CVar{kIntType};
                    out_key.data_.i = static_cast<int64_t>(i) + 1;
                    out_val = t->arr_[i];
                    return NextKVStatus::kFound;
                }
            }
            region = 2;
            pos = 0;
        }
        if (region == 2) {
            if (t->bucket_count_ == 0) {
                for (uint32_t i = pos; i < t->count_; ++i) {
                    const auto &qd = t->quick_data_[i];
                    if (qd.key.type_ != kNilType && qd.val.type_ != kNilType) {
                        out_key = qd.key;
                        out_val = qd.val;
                        return NextKVStatus::kFound;
                    }
                }
            } else if (t->nodes_ && t->active_list_) {
                for (uint32_t i = pos; i < t->count_; ++i) {
                    const auto &entry = t->nodes_[t->active_list_[i]].entry;
                    if (entry.key.type_ != kNilType && entry.val.type_ != kNilType) {
                        out_key = entry.key;
                        out_val = entry.val;
                        return NextKVStatus::kFound;
                    }
                }
            }
        }
        return NextKVStatus::kEnd;
    };

    if (key.type_ == kNilType) {
        return advance_from(0, 0);
    }
    if (key.type_ == kFloatType && std::isnan(key.data_.f)) {
        return NextKVStatus::kInvalidKey;
    }
    key = NormalizeTableKey(key);

    if (t->spec_keys && t->spec_vals && t->spec_count > 0) {
        for (uint32_t i = 0; i < t->spec_count; ++i) {
            if (t->spec_keys[i].type_ != kNilType && t->spec_vals[i].type_ != kNilType && VarKeyEqual(t->spec_keys[i], key)) {
                return advance_from(0, i + 1);
            }
        }
    }

    if (key.type_ == kIntType && static_cast<uint64_t>(key.data_.i) - 1 < t->arr_size_) {
        const uint32_t arr_idx = static_cast<uint32_t>(key.data_.i - 1);
        if (t->arr_[arr_idx].type_ != kNilType) {
            return advance_from(1, arr_idx + 1);
        }
        return NextKVStatus::kInvalidKey;
    }

    if (t->count_ > 0) {
        const uint32_t hash = VarKeyHash(key);
        if (t->bucket_count_ == 0) {
            for (uint32_t i = 0; i < t->count_; ++i) {
                const auto &qd = t->quick_data_[i];
                if (qd.hash == hash && qd.key.type_ != kNilType && qd.val.type_ != kNilType && VarKeyEqual(qd.key, key)) {
                    return advance_from(2, i + 1);
                }
            }
        } else if (t->nodes_ && t->active_list_) {
            const uint32_t mask = t->bucket_count_ - 1;
            uint32_t curr_idx = hash & mask;
            if (t->nodes_[curr_idx].entry.key.type_ != kNilType) {
                while (true) {
                    const auto &node = t->nodes_[curr_idx];
                    if (node.entry.hash == hash && node.entry.val.type_ != kNilType && VarKeyEqual(node.entry.key, key)) {
                        return advance_from(2, node.active_pos + 1);
                    }
                    if (node.next == VarTable::INVALID_INDEX) break;
                    curr_idx = node.next;
                }
            }
        }
    }

    return NextKVStatus::kInvalidKey;
}

int64_t TableHelper::GetTableLen(CVar tbl) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return 0;
    VarTable *t = tbl.data_.t;
    if (!SeqCacheable(t)) {
        return SeqScanFrom(t, 0);
    }
    if (t->seq_len_valid_ != 0) {
        return t->seq_len_;
    }
    t->seq_len_ = SeqScanFrom(t, 0);
    t->seq_len_valid_ = 1;
    return t->seq_len_;
}

CVar TableHelper::GetTableInt(State *s, CVar tbl, int64_t idx) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return CVar{static_cast<int>(VarType::Nil)};
    VarTable *t = tbl.data_.t;
    if (static_cast<uint64_t>(idx) - 1 < t->arr_size_) return t->arr_[idx - 1];

    if (t->spec_get) {
        using SpecGetFn = CVar (*)(VarTable *, CVar, bool *);
        auto get_fn = reinterpret_cast<SpecGetFn>(t->spec_get);
        CVar key_cvar{static_cast<int>(VarType::Int)};
        key_cvar.data_.i = idx;
        bool finish = false;
        CVar r = get_fn(t, key_cvar, &finish);
        if (finish) return r;
    }

    if (t->spec_count > 0 && t->spec_vals && t->spec_keys) {
        for (uint32_t i = 0; i < t->spec_count; ++i) {
            if (VarKeyEqualInt(t->spec_keys[i], idx)) {
                return t->spec_vals[i];
            }
        }
    }

    // 按哈希定位，而非遍历整张表。此前这里是 O(表大小) 的全量扫描，使得
    // table.concat/move/sort/unpack 这些逐元素读取的标准库函数整体退化为 O(n²)。
    const uint32_t hash = IntKeyHash(idx);
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            const auto &qd = t->quick_data_[i];
            if (qd.hash == hash && VarKeyEqualInt(qd.key, idx)) return qd.val;
        }
        return CVar{static_cast<int>(VarType::Nil)};
    }
    if (!t->nodes_) return CVar{static_cast<int>(VarType::Nil)};
    const uint32_t mask = t->bucket_count_ - 1;
    const auto *curr = &t->nodes_[hash & mask];
    while (true) {
        if (curr->entry.hash == hash && VarKeyEqualInt(curr->entry.key, idx)) return curr->entry.val;
        if (curr->next == VarTable::INVALID_INDEX) break;
        curr = &t->nodes_[curr->next];
    }
    return CVar{static_cast<int>(VarType::Nil)};
}

CVar TableHelper::GetTable(State *s, CVar tbl, CVar key) {
    (void) s;
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return CVar{kNilType};
    if (key.type_ == kNilType) {
        return CVar{kNilType};
    }
    if (UNLIKELY(key.type_ == kFloatType && std::isnan(key.data_.f))) {
        ThrowFakeluaException("table index is NaN");
    }
    VarTable *t = tbl.data_.t;
    key = NormalizeTableKey(key);

    if (t->spec_get) {
        using SpecGetFn = CVar (*)(VarTable *, CVar, bool *);
        auto get_fn = reinterpret_cast<SpecGetFn>(t->spec_get);
        bool finish = false;
        CVar r = get_fn(t, key, &finish);
        if (finish) return r;
    }

    if (key.type_ == kIntType && static_cast<uint64_t>(key.data_.i) - 1 < t->arr_size_) return t->arr_[key.data_.i - 1];

    if (t->spec_count > 0 && t->spec_vals && t->spec_keys) {
        for (uint32_t i = 0; i < t->spec_count; ++i) {
            if (VarKeyEqual(t->spec_keys[i], key)) return t->spec_vals[i];
        }
    }

    const uint32_t hash = VarKeyHash(key);
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            const auto &qd = t->quick_data_[i];
            if (qd.hash == hash && VarKeyEqual(qd.key, key)) return qd.val;
        }
        return CVar{kNilType};
    }
    if (!t->nodes_) return CVar{kNilType};
    const uint32_t mask = t->bucket_count_ - 1;
    const auto *curr = &t->nodes_[hash & mask];
    if (curr->entry.key.type_ == kNilType) return CVar{kNilType};
    while (true) {
        if (curr->entry.hash == hash && VarKeyEqual(curr->entry.key, key)) return curr->entry.val;
        if (curr->next == VarTable::INVALID_INDEX) break;
        curr = &t->nodes_[curr->next];
    }
    return CVar{kNilType};
}

CVar TableHelper::GetTableStrId(State *s, CVar tbl, const char *str_key) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t || !str_key) return CVar{static_cast<int>(VarType::Nil)};
    VarTable *t = tbl.data_.t;
    std::string_view target_key(str_key);

    auto var_key_match_str = [](CVar k, std::string_view target) -> bool {
        if (k.type_ == static_cast<int>(VarType::StringId)) {
            if (!k.data_.i) return false;
            const char *ptr = reinterpret_cast<const char *>(k.data_.i);
            int sz = *reinterpret_cast<const int *>(ptr);
            return static_cast<size_t>(sz) == target.size() && std::memcmp(ptr + 8, target.data(), target.size()) == 0;
        }
        if (k.type_ == static_cast<int>(VarType::String)) {
            if (!k.data_.s) return false;
            return k.data_.s->Str() == target;
        }
        return false;
    };

    if (t->spec_get) {
        using SpecGetFn = CVar (*)(VarTable *, CVar, bool *);
        auto get_fn = reinterpret_cast<SpecGetFn>(t->spec_get);
        CVar key_cvar = inter::NativeToFakeluaString(s, std::string(target_key));
        bool finish = false;
        CVar r = get_fn(t, key_cvar, &finish);
        if (finish && r.type_ != static_cast<int>(VarType::Nil)) return r;
    }

    if (t->spec_count > 0 && t->spec_vals && t->spec_keys) {
        for (uint32_t i = 0; i < t->spec_count; ++i) {
            if (var_key_match_str(t->spec_keys[i], target_key)) {
                return t->spec_vals[i];
            }
        }
    }

    // 按哈希定位，而非遍历整张表。
    const uint32_t hash = VarString::HashOf(target_key);
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            const auto &qd = t->quick_data_[i];
            if (qd.hash == hash && var_key_match_str(qd.key, target_key)) return qd.val;
        }
        return CVar{static_cast<int>(VarType::Nil)};
    }
    if (!t->nodes_) return CVar{static_cast<int>(VarType::Nil)};
    const uint32_t mask = t->bucket_count_ - 1;
    const auto *curr = &t->nodes_[hash & mask];
    while (true) {
        if (curr->entry.hash == hash && var_key_match_str(curr->entry.key, target_key)) return curr->entry.val;
        if (curr->next == VarTable::INVALID_INDEX) break;
        curr = &t->nodes_[curr->next];
    }
    return CVar{static_cast<int>(VarType::Nil)};
}

void TableHelper::SetTableInt(State *s, CVar tbl, int64_t idx, CVar val) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return;
    CheckConstTable(s, tbl);
    VarTable *t = tbl.data_.t;

    if (t->spec_set) {
        using SpecSetFn = void (*)(VarTable *, CVar, CVar, bool *);
        auto set_fn = reinterpret_cast<SpecSetFn>(t->spec_set);
        CVar key_cvar{static_cast<int>(VarType::Int)};
        key_cvar.data_.i = idx;
        bool finish = false;
        set_fn(t, key_cvar, val, &finish);
        if (finish) return;
    }

    if (t->spec_count > 0 && t->spec_vals && t->spec_keys) {
        for (uint32_t i = 0; i < t->spec_count; ++i) {
            if (VarKeyEqualInt(t->spec_keys[i], idx)) {
                t->spec_vals[i] = val;
                return;
            }
        }
    }

    // 走与 JIT 侧 FlSetTableInt 相同的哈希插入与扩容路径。此前 quick_data_ 的 8 个槽用满后
    // 会把整数键 std::to_string 成十进制字符串再按 StringId 存入：JIT 侧按 VAR_INT 键查找
    // 时永远匹配不上，于是 table.move 等原生函数写入的第 9 个及之后的元素全部丢失。
    if (TableArrSetInt(s, t, idx, val)) {
        SeqNoteIntSet(t, idx, val.type_ == kNilType);
        return;
    }
    CVar key{static_cast<int>(VarType::Int)};
    key.data_.i = idx;
    const uint32_t hash = IntKeyHash(idx);
    if (val.type_ == kNilType) {
        TableDelete(t, key, hash);
    } else {
        TableSetNonNil(s, t, key, val, hash);
    }
    SeqNoteIntSet(t, idx, val.type_ == kNilType);
}

void TableHelper::SetTable(State *s, CVar tbl, CVar key, CVar val) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return;
    VarTable *t = tbl.data_.t;

    key = NormalizeTableKey(key);
    if (key.type_ == kNilType) {
        ThrowFakeluaException("table index is nil");
    }
    if (key.type_ == kFloatType && std::isnan(key.data_.f)) {
        ThrowFakeluaException("table index is NaN");
    }
    CheckConstTable(s, tbl);

    if (t->spec_set) {
        using SpecSetFn = void (*)(VarTable *, CVar, CVar, bool *);
        auto set_fn = reinterpret_cast<SpecSetFn>(t->spec_set);
        bool finish = false;
        set_fn(t, key, val, &finish);
        if (finish) return;
    }

    if (key.type_ == kIntType && TableArrSetInt(s, t, key.data_.i, val)) {
        SeqNoteIntSet(t, key.data_.i, val.type_ == kNilType);
        return;
    }
    const uint32_t hash = VarKeyHash(key);
    if (val.type_ == kNilType) {
        TableDelete(t, key, hash);
    } else {
        TableSetNonNil(s, t, key, val, hash);
    }
    if (key.type_ == kIntType) SeqNoteIntSet(t, key.data_.i, val.type_ == kNilType);
}

void TableHelper::SetTableStrId(State *s, CVar tbl, std::string_view str_key, CVar val) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return;
    CheckConstTable(s, tbl);
    VarTable *t = tbl.data_.t;
    const int64_t id = s->GetConstString().Alloc(str_key);

    CVar key{static_cast<int>(VarType::StringId)};
    key.data_.i = id;

    if (t->spec_set) {
        using SpecSetFn = void (*)(VarTable *, CVar, CVar, bool *);
        auto set_fn = reinterpret_cast<SpecSetFn>(t->spec_set);
        bool finish = false;
        set_fn(t, key, val, &finish);
        if (finish) return;
    }

    const auto *vs = reinterpret_cast<const VarString *>(id);
    const uint32_t hash = vs->Hash();

    if (val.type_ == kNilType) {
        TableDelete(t, key, hash);
    } else {
        TableSetNonNil(s, t, key, val, hash);
    }
}

void TableHelper::SetTableStrId(State *s, CVar tbl, const char *str_key, CVar val) {
    SetTableStrId(s, tbl, std::string_view(str_key ? str_key : ""), val);
}

void TableHelper::SetTableTempStr(State *s, CVar tbl, std::string_view key, CVar val) {
    if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) return;
    CVar key_cvar{kStringType};
    key_cvar.data_.s = VarString::AllocTemp(s, key);
    SetTable(s, tbl, key_cvar, val);
}

// Use shared CheckNumberArg from native_common.h

CVar TableHelper::CreateTable(State *state) {
    const bool is_const = state && state->InterpConstAlloc();
    VarTable *vtbl = static_cast<VarTable *>(FakeluaAlloc(state, sizeof(VarTable), is_const));
    *vtbl = VarTable{};
    for (auto &qd: vtbl->quick_data_) {
        qd.key.type_ = static_cast<int>(VarType::Nil);
        qd.val.type_ = static_cast<int>(VarType::Nil);
    }
    vtbl->free_list_idx_ = VarTable::INVALID_INDEX;
    // 空表的连续整数键前缀长度确定为 0，可直接标记缓存有效。
    vtbl->seq_len_ = 0;
    vtbl->seq_len_valid_ = 1;
    CVar tbl_cvar{};
    tbl_cvar.type_ = static_cast<int>(VarType::Table);
    tbl_cvar.flag_ = is_const ? kConstFlag : 0;
    tbl_cvar.data_.t = vtbl;
    return tbl_cvar;
}

static CVar CreateEmptyTable(State *state) {
    return TableHelper::CreateTable(state);
}

void RegisterTableLibraryApi(State *s) {
    if (!s) return;

    RegisterNativeFunction(s, "table.insert", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "table.insert", "table expected");
        CVar tbl = inter::GetNativeArg(state, args, n, 0);
        if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) {
            ThrowFakeluaException("bad argument #1 to 'table.insert' (table expected)");
        }
        int64_t len = TableHelper::GetTableLen(tbl);

        // Lua 5.4 tinsert：恰好 2 个参数（追加）或 3 个参数（按位置插入）。
        if (n != 2 && n != 3) {
            ThrowFakeluaException("wrong number of arguments to 'insert'");
        }
        if (n == 2) {
            CVar val = inter::GetNativeArg(state, args, n, 1);
            TableHelper::SetTableInt(state, tbl, len + 1, val);
        } else {
            CVar pos_var = inter::GetNativeArg(state, args, n, 1);
            CVar val = inter::GetNativeArg(state, args, n, 2);
            // 2^63 / NaN 经 CVarToInteger 会落到默认 pos=1，插错位置。
            int64_t pos = CheckIntegerArg(pos_var, 2, "insert");
            // Lua：pos 必须落在 [1, #t+1]，否则报 position out of bounds
            if (pos < 1 || pos > len + 1) {
                ThrowFakeluaException("bad argument #2 to 'insert' (position out of bounds)");
            }
            for (int64_t i = len; i >= pos; --i) {
                CVar item = TableHelper::GetTableInt(state, tbl, i);
                TableHelper::SetTableInt(state, tbl, i + 1, item);
            }
            TableHelper::SetTableInt(state, tbl, pos, val);
        }
        return inter::NativeToFakeluaNil(state);
    });

    RegisterNativeFunction(s, "table.remove", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "table.remove", "table expected");
        CVar tbl = inter::GetNativeArg(state, args, n, 0);
        if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) {
            ThrowFakeluaException("bad argument #1 to 'table.remove' (table expected)");
        }
        CheckConstTable(state, tbl);
        int64_t len = TableHelper::GetTableLen(tbl);
        int64_t pos = len;
        bool has_explicit_pos = false;
        if (n >= 2) {
            CVar pos_var = inter::GetNativeArg(state, args, n, 1);
            if (pos_var.type_ != static_cast<int>(VarType::Nil)) {
                // 2^63 经 CVarToInteger 会落到默认 #t，误删最后一个元素。
                pos = CheckIntegerArg(pos_var, 2, "table.remove");
                has_explicit_pos = true;
            }
        }
        // Lua 只对显式位置做边界校验（且区间是 [1, #t+1]）：
        // 默认位置（省略/nil，即 #t）不校验，空表 remove 因此合法返回 nil。
        // pos==#t+1 时取不到元素（返回 nil）；超出区间或非正数才报错。
        if (has_explicit_pos && (pos < 1 || pos > len + 1)) {
            ThrowFakeluaException("bad argument #2 to 'remove' (position out of bounds)");
        }

        CVar removed = TableHelper::GetTableInt(state, tbl, pos);
        int64_t i = pos;
        for (; i < len; ++i) {
            CVar next_val = TableHelper::GetTableInt(state, tbl, i + 1);
            TableHelper::SetTableInt(state, tbl, i, next_val);
        }
        // 循环结束位置：pos<=len 时 i==len（删掉真正的末位）；
        // pos==len+1 时 i==len+1（边界位，本就是 nil，不影响 t[len]）
        TableHelper::SetTableInt(state, tbl, i, inter::NativeToFakeluaNil(state));
        return removed;
    });

    RegisterNativeFunction(s, "table.concat", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "table.concat", "table expected");
        CVar tbl = inter::GetNativeArg(state, args, n, 0);
        // 标准 Lua：table.concat 第一个参数必须是 table，否则抛出异常
        if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) {
            ThrowFakeluaException("bad argument #1 to 'table.concat' (table expected)");
        }
        std::string sep = "";
        if (n >= 2) {
            CVar sep_var = inter::GetNativeArg(state, args, n, 1);
            // Lua 5.4 tconcat：sep 是 luaL_optlstring，显式 nil 与省略等价，默认 ""
            if (sep_var.type_ != static_cast<int>(VarType::Nil)) {
                // 标准 Lua：table.concat 的 sep 必须是 string（数字会被转换为字符串，这是标准行为）
                CheckStringArg(sep_var, 2, "table.concat");
                std::string temp_sep;
                sep = std::string(GetStringArgView(sep_var, temp_sep));
            }
        }
        // Lua 5.4 tconcat 的 i/j 是 luaL_optinteger：显式 nil 与省略等价，取默认值
        // （i 默认 1，j 默认 #t）。包装函数转发（f(t, sep, i, j) 少传实参）会传入显式
        // nil，此处必须与 table.remove 的 pos 同等对待，否则误报 number expected。
        int64_t start_i = 1;
        if (n >= 3) {
            CVar start_var = inter::GetNativeArg(state, args, n, 2);
            if (start_var.type_ != static_cast<int>(VarType::Nil)) {
                start_i = CheckIntegerArg(start_var, 3, "table.concat");
            }
        }
        int64_t end_j = TableHelper::GetTableLen(tbl);
        if (n >= 4) {
            CVar end_var = inter::GetNativeArg(state, args, n, 3);
            if (end_var.type_ != static_cast<int>(VarType::Nil)) {
                end_j = CheckIntegerArg(end_var, 4, "table.concat");
            }
        }

        if (end_j < start_i) {
            return inter::NativeToFakeluaStringView(state, "");
        }
        uint64_t nparts64 = static_cast<uint64_t>(end_j) - static_cast<uint64_t>(start_i) + 1;
        // end>=start 时 count 为 0 只会发生在 mininteger..maxinteger 这种 2^64 回绕
        if (nparts64 == 0 || nparts64 > 10000000ULL) {
            ThrowFakeluaException("table.concat: too many items");
        }
        const size_t nparts = static_cast<size_t>(nparts64);

        // 两遍扫描：先算总长再一次写入 arena，避免 std::string 增长 + NativeToFakelua 二次拷贝
        std::vector<std::string> owned;// Int/Float 转字符串的临时缓冲
        std::vector<std::string_view> parts;
        parts.reserve(nparts + (sep.empty() ? 0 : nparts));
        // parts 保存指向 owned 元素的 view，必须预留足够容量：一旦扩容，
        // SSO 短字符串的数据随对象一起搬走，已保存的 view 会全部悬空。
        owned.reserve(nparts);
        size_t total = 0;
        for (uint64_t i = 0; i < nparts64; ++i) {
            int64_t idx = static_cast<int64_t>(static_cast<uint64_t>(start_i) + i);
            if (i > 0 && !sep.empty()) {
                parts.push_back(sep);
                total += sep.size();
            }
            CVar item = TableHelper::GetTableInt(state, tbl, idx);
            if (item.type_ == static_cast<int>(VarType::Int)) {
                owned.push_back(std::to_string(item.data_.i));
                parts.push_back(owned.back());
                total += owned.back().size();
            } else if (item.type_ == static_cast<int>(VarType::Float)) {
                owned.push_back(FormatLuaFloat(item.data_.f));
                parts.push_back(owned.back());
                total += owned.back().size();
            } else if (item.type_ == static_cast<int>(VarType::String) || item.type_ == static_cast<int>(VarType::StringId)) {
                auto sv = KeyToStringView(item);
                parts.push_back(sv);
                total += sv.size();
            } else {
                ThrowFakeluaException("invalid value in table for 'concat'");
            }
        }
        VarString *vs = VarString::AllocTempRaw(state, total);
        char *dst = vs->MutableData();
        for (const auto &p: parts) {
            if (!p.empty()) {
                std::memcpy(dst, p.data(), p.size());
                dst += p.size();
            }
        }
        CVar ret{static_cast<int>(VarType::String)};
        ret.data_.s = vs;
        return ret;
    });

    RegisterNativeFunction(s, "table.unpack", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "table.unpack", "table expected");
        CVar tbl = inter::GetNativeArg(state, args, n, 0);
        if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) {
            ThrowFakeluaException("bad argument #1 to 'unpack' (table expected)");
        }
        // Lua 5.4 tunpack 的 i/j 是 luaL_optinteger：显式 nil 与省略等价，取默认值
        // （i 默认 1，j 默认 #t）。与 table.concat / table.remove 的 nil 处理一致。
        int64_t start_i = 1;
        if (n >= 2) {
            CVar start_var = inter::GetNativeArg(state, args, n, 1);
            if (start_var.type_ != static_cast<int>(VarType::Nil)) {
                start_i = CheckIntegerArg(start_var, 2, "table.unpack");
            }
        }
        int64_t end_j = TableHelper::GetTableLen(tbl);
        if (n >= 3) {
            CVar end_var = inter::GetNativeArg(state, args, n, 2);
            if (end_var.type_ != static_cast<int>(VarType::Nil)) {
                end_j = CheckIntegerArg(end_var, 3, "table.unpack");
            }
        }

        if (start_i > end_j) return inter::AllocMultiCVar(state, 0);
        // 先用无符号宽度判断区间是否回绕，再决定能不能装进多返回值。
        // mininteger..maxinteger 的个数是 2^64，无符号减法会变成 0。
        const uint64_t count64 = static_cast<uint64_t>(end_j) - static_cast<uint64_t>(start_i) + 1;
        if (count64 == 0 || count64 > static_cast<uint64_t>(std::numeric_limits<int>::max()) || count64 > kMaxUnpackResults) {
            ThrowFakeluaException("too many results to unpack");
        }
        const int count = static_cast<int>(count64);
        CVar multi = inter::AllocMultiCVar(state, count);
        for (int i = 0; i < count; ++i) {
            CVar item = TableHelper::GetTableInt(state, tbl, OffsetIndex(start_i, i));
            inter::SetMultiCVarElement(multi, i, item);
        }
        return multi;
    });

    RegisterNativeFunction(s, "table.pack", 0, true, [](State *state, CVar *args, int n) -> CVar {
        CVar tbl_cvar = CreateEmptyTable(state);

        for (int i = 0; i < n; ++i) {
            CVar arg_i = inter::GetNativeArg(state, args, n, i);
            TableHelper::SetTableInt(state, tbl_cvar, i + 1, arg_i);
        }

        TableHelper::SetTableStrId(state, tbl_cvar, "n", inter::NativeToFakeluaInt(state, n));
        return tbl_cvar;
    });

    RegisterNativeFunction(s, "table.move", 4, true, [](State *state, CVar *args, int n) -> CVar {
        // a1/f/e/t 四个都必填
        if (n < 1) ThrowBadArgument(1, "table.move", "table expected");
        if (n < 2) ThrowBadArgument(2, "table.move", "number expected");
        if (n < 3) ThrowBadArgument(3, "table.move", "number expected");
        if (n < 4) ThrowBadArgument(4, "table.move", "number expected");
        CVar a1 = inter::GetNativeArg(state, args, n, 0);
        CVar f_var = inter::GetNativeArg(state, args, n, 1);
        CVar e_var = inter::GetNativeArg(state, args, n, 2);
        CVar t_var = inter::GetNativeArg(state, args, n, 3);
        CVar a2 = (n >= 5) ? inter::GetNativeArg(state, args, n, 4) : a1;
        if (a2.type_ == static_cast<int>(VarType::Nil)) {
            a2 = a1;
        }
        if (a1.type_ != static_cast<int>(VarType::Table) || !a1.data_.t || a2.type_ != static_cast<int>(VarType::Table) || !a2.data_.t) {
            ThrowFakeluaException("bad argument to 'table.move' (table expected)");
        }
        int64_t f = CheckIntegerArg(f_var, 2, "table.move");
        int64_t e = CheckIntegerArg(e_var, 3, "table.move");
        int64_t t = CheckIntegerArg(t_var, 4, "table.move");
        CheckConstTable(state, a2);

        if (e >= f) {
            // 源区间个数 e - f + 1。e>=f 时用无符号减法，2^64 个元素会回绕成 0。
            // 必须在 f+i / t+i 之前拦住，否则有符号加法是未定义行为。
            const uint64_t count = static_cast<uint64_t>(e) - static_cast<uint64_t>(f) + 1;
            if (count == 0 || count > static_cast<uint64_t>(INT64_MAX)) {
                ThrowFakeluaException("bad argument #3 to 'table.move' (too many elements to move)");
            }
            const uint64_t last_off = count - 1;
            if (t > 0 && static_cast<uint64_t>(t) > static_cast<uint64_t>(INT64_MAX) - last_off) {
                ThrowFakeluaException("bad argument #4 to 'table.move' (destination wrap around)");
            }
            const int64_t icount = static_cast<int64_t>(count);
            const bool same_table = (a1.type_ == static_cast<int>(VarType::Table) && a2.type_ == static_cast<int>(VarType::Table) && a1.data_.t == a2.data_.t);
            // 空目标表预扩容：避免 1→2→4→… 反复 rehash。桶数或节点数组装不进引擎限制时
            // 不预扩，改走逐元素插入；插入本身分配失败会抛明确错误，而不是静默跳过。
            if (!same_table && !(a2.flag_ & kConstFlag) && a2.data_.t->count_ == 0 && icount > 8 && t != static_cast<int64_t>(a2.data_.t->arr_size_) + 1 && MovePresizeFits(count)) {
                TableRehashTo(state, a2.data_.t, static_cast<uint32_t>(count));
            }
            if (!same_table || t <= f || t > e) {
                for (int64_t i = 0; i < icount; ++i) {
                    CVar val = TableHelper::GetTableInt(state, a1, OffsetIndex(f, i));
                    TableHelper::SetTableInt(state, a2, OffsetIndex(t, i), val);
                }
            } else {
                for (int64_t i = icount - 1; i >= 0; --i) {
                    CVar val = TableHelper::GetTableInt(state, a1, OffsetIndex(f, i));
                    TableHelper::SetTableInt(state, a2, OffsetIndex(t, i), val);
                }
            }
        }
        return a2;
    });

    RegisterNativeFunction(s, "table.sort", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "table.sort", "table expected");
        CVar tbl = inter::GetNativeArg(state, args, n, 0);
        if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) {
            ThrowFakeluaException("bad argument #1 to 'table.sort' (table expected)");
        }
        CheckConstTable(state, tbl);
        int64_t len = TableHelper::GetTableLen(tbl);
        if (len <= 1) return inter::NativeToFakeluaNil(state);

        std::vector<CVar> vec(len);
        for (int64_t i = 0; i < len; ++i) {
            vec[i] = TableHelper::GetTableInt(state, tbl, i + 1);
        }

        CVar comp = (n >= 2) ? inter::GetNativeArg(state, args, n, 1) : CVar{static_cast<int>(VarType::Nil)};
        if (comp.type_ != static_cast<int>(VarType::Nil) && comp.type_ != static_cast<int>(VarType::Closure)) {
            ThrowBadArgument(2, "table.sort", "function expected");
        }

        if (comp.type_ == static_cast<int>(VarType::Closure)) {
            VarClosure *cl = comp.data_.cl;
            if (!cl) {
                ThrowFakeluaException("closure has no code");
            }
            auto call_comp = [&](const CVar &a, const CVar &b) -> bool {
                CVar res{kNilType};
                if (cl->func_ptr) {
                    CVar cmp_args[2] = {a, b};
                    res = inter::DispatchCallClosure(state, cl, cmp_args, 2, state->CurrentJit());
                } else if (IsSourceLoadClosure(cl)) {
                    CVar args_arr[2] = {a, b};
                    res = FlEvalLoadClosure(state, cl, 2, args_arr);
                } else {
                    ThrowFakeluaException("closure has no code");
                }
                while (res.type_ == static_cast<int>(VarType::Multi)) {
                    res = (res.data_.m && res.data_.m->GetCount() > 0) ? res.data_.m->GetVars()[0] : CVar{kNilType};
                }
                return !(res.type_ == kNilType || (res.type_ == static_cast<int>(VarType::Bool) && !res.data_.b));
            };
            if (call_comp(vec.front(), vec.front()) || call_comp(vec.back(), vec.back())) {
                ThrowFakeluaException("invalid order function for sorting");
            }
            auto comp_func = [&](const CVar &a, const CVar &b) -> bool {
                if (call_comp(a, b)) {
                    if (call_comp(b, a)) {
                        ThrowFakeluaException("invalid order function for sorting");
                    }
                    return true;
                }
                return false;
            };
            SafeMergeSort(vec, comp_func);
        } else {
            auto default_comp = [](const CVar &a, const CVar &b) -> bool {
                if ((a.type_ == kFloatType && std::isnan(a.data_.f)) || (b.type_ == kFloatType && std::isnan(b.data_.f))) {
                    ThrowFakeluaException("invalid order function for sorting");
                }
                const bool a_is_num = (a.type_ == kIntType || a.type_ == kFloatType);
                const bool b_is_num = (b.type_ == kIntType || b.type_ == kFloatType);
                const bool a_is_str = (a.type_ == kStringType || a.type_ == kStringIdType);
                const bool b_is_str = (b.type_ == kStringType || b.type_ == kStringIdType);
                if ((!a_is_num && !a_is_str) || (!b_is_num && !b_is_str)) {
                    ThrowFakeluaException("attempt to compare two values");
                }
                if (a_is_num && b_is_num) {
                    if (a.type_ == kIntType && b.type_ == kIntType) {
                        return a.data_.i < b.data_.i;
                    }
                    if (a.type_ == kFloatType && b.type_ == kFloatType) {
                        return a.data_.f < b.data_.f;
                    }
                    if (a.type_ == kIntType) {
                        return CompareInt64Double(a.data_.i, b.data_.f) < 0;
                    }
                    return CompareInt64Double(b.data_.i, a.data_.f) > 0;
                }
                if (a_is_str && b_is_str) {
                    return KeyToStringView(a) < KeyToStringView(b);
                }
                // Deterministic strict weak ordering across mixed numbers and strings: numbers < strings.
                return a_is_num;
            };
            SafeMergeSort(vec, default_comp);
        }

        for (int64_t i = 0; i < len; ++i) {
            TableHelper::SetTableInt(state, tbl, i + 1, vec[i]);
        }
        return inter::NativeToFakeluaNil(state);
    });

    RegisterNativeFunction(s, "table.create", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) return CreateEmptyTable(state);
        CVar seq_var = inter::GetNativeArg(state, args, n, 0);
        int64_t count = CheckIntegerArg(seq_var, 1, "table.create");
        if (count < 0) count = 0;

        CVar val = (n >= 2) ? inter::GetNativeArg(state, args, n, 1) : CVar{static_cast<int>(VarType::Nil)};
        CVar tbl_cvar = CreateEmptyTable(state);
        if (val.type_ != static_cast<int>(VarType::Nil)) {
            if (static_cast<uint64_t>(count) > 10000000ULL) {
                ThrowFakeluaException("table.create: too many items");
            }
            for (int64_t i = 1; i <= count; ++i) {
                TableHelper::SetTableInt(state, tbl_cvar, i, val);
            }
        }
        return tbl_cvar;
    });
}

}// namespace fakelua::table
