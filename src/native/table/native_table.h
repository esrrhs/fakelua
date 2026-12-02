#pragma once

#include "fakelua.h"

#include <functional>
#include <string_view>
#include <vector>

namespace fakelua::table {

struct TableKV {
    CVar key;
    CVar val;
};

class TableHelper {
public:
    static bool VarKeyEqualInt(CVar k, int64_t idx);
    static int64_t GetTableLen(CVar tbl);
    static CVar GetTableInt(State *s, CVar tbl, int64_t idx);
    static CVar GetTableStrId(State *s, CVar tbl, const char *str_key);
    // 任意类型键的读取，键先做浮点归一化，查找逻辑与 JIT 侧 FlGetTable 一致。
    static CVar GetTable(State *s, CVar tbl, CVar key);
    static void SetTableInt(State *s, CVar tbl, int64_t idx, CVar val);
    static void SetTableStrId(State *s, CVar tbl, const char *str_key, CVar val);
    static void SetTableStrId(State *s, CVar tbl, std::string_view str_key, CVar val);
    static void SetTableTempStr(State *s, CVar tbl, std::string_view key, CVar val);
    // 任意类型键的写入。键会先做浮点归一化，再按与 JIT 侧一致的哈希布局落槽。
    static void SetTable(State *s, CVar tbl, CVar key, CVar val);
    // 分配一张空表（init 期间走 const arena 并打 CONST_FLAG，其余时候走 temp arena）。
    static CVar CreateTable(State *s);
    // 与 GET_TABLE_ENTRY 一致：spec + (quick XOR buckets)，互斥遍历。
    static void ForEachKV(CVar tbl, const std::function<void(CVar key, CVar val)> &fn);
    enum class NextKVStatus {
        kFound,
        kEnd,
        kInvalidKey,
    };
    // 按与 ForEachKV 相同的顺序 O(1) 定位 key 并返回其后继；key 为 nil 时返回首个条目。
    static NextKVStatus NextKV(CVar tbl, CVar key, CVar &out_key, CVar &out_val);
    static std::vector<TableKV> CollectKVPairs(CVar tbl);
};

void RegisterTableLibraryApi(State *s);

}// namespace fakelua::table
