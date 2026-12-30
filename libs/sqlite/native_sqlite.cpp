#include "sqlite/native_sqlite.h"
#include "native/native_common.h"
#include "native/object/native_object.h"
#include "native/table/native_table.h"
#include "util/logging.h"
#include "var/var_table.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <sqlite3.h>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fakelua::sqlite {

// Object structs
struct DbObject {
    sqlite3 *db = nullptr;
};

struct StmtObject {
    sqlite3 *db = nullptr;// for error messages
    sqlite3_stmt *stmt = nullptr;
};

// Helpers
static DbObject *UnwrapDb(NativeObject *self) {
    if (!self) return nullptr;
    return reinterpret_cast<DbObject *>(self->GetInt("__sqlite_db__", 0));
}

static StmtObject *UnwrapStmt(NativeObject *self) {
    if (!self) return nullptr;
    return reinterpret_cast<StmtObject *>(self->GetInt("__sqlite_stmt__", 0));
}

// 存在 State 上而不是这里的 static map：后者是全进程一份，多个线程各跑自己的 State 时
// 会并发改同一个容器。
struct SqliteWrappers {
    std::vector<NativeObject *> list;
};

static void RegisterSqliteWrapper(State *s, NativeObject *nat) {
    if (!s || !nat) return;
    nat->SetInt("__sqlite_state__", reinterpret_cast<int64_t>(s));
    s->GetModuleState<SqliteWrappers>().list.push_back(nat);
}

static void UnregisterSqliteWrapper(NativeObject *nat) {
    if (!nat) return;
    auto *st = reinterpret_cast<State *>(nat->GetInt("__sqlite_state__", 0));
    nat->SetInt("__sqlite_state__", 0);
    if (!st) return;
    auto &v = st->GetModuleState<SqliteWrappers>().list;
    v.erase(std::remove(v.begin(), v.end(), nat), v.end());
}

void OnStateDeleted(State *s) {
    if (!s) return;
    auto *ws = s->TryGetModuleState<SqliteWrappers>();
    if (!ws) return;
    auto wrappers = std::move(ws->list);
    for (auto *nat: wrappers) {
        if (!nat) continue;
        nat->SetInt("__sqlite_state__", 0);
        s->GetNativeObjectManager().DestroyGroup(nat->GetGroupId());
    }
}

[[noreturn]] static void error(const std::string &msg) {
    ThrowFakeluaException("sqlite: " + msg);
}

static CVar SqliteColumnToCVar(State *s, sqlite3_stmt *stmt, int i) {
    switch (sqlite3_column_type(stmt, i)) {
        case SQLITE_INTEGER:
            return inter::NativeToFakeluaLonglong(s, sqlite3_column_int64(stmt, i));
        case SQLITE_FLOAT:
            return inter::NativeToFakeluaDouble(s, sqlite3_column_double(stmt, i));
        case SQLITE_TEXT: {
            const unsigned char *p = sqlite3_column_text(stmt, i);
            int n = sqlite3_column_bytes(stmt, i);
            if (!p || n <= 0) return inter::NativeToFakeluaString(s, "");
            return inter::NativeToFakeluaStringView(s, std::string_view(reinterpret_cast<const char *>(p), static_cast<size_t>(n)));
        }
        case SQLITE_BLOB: {
            const void *p = sqlite3_column_blob(stmt, i);
            int n = sqlite3_column_bytes(stmt, i);
            if (!p || n <= 0) return inter::NativeToFakeluaString(s, "");
            return inter::NativeToFakeluaStringView(s, std::string_view(static_cast<const char *>(p), static_cast<size_t>(n)));
        }
        case SQLITE_NULL:
        default:
            return inter::NativeToFakeluaNil(s);
    }
}

// Forward declarations for stmt methods (used in db_prepare)
CVar StmtBind(NativeObject *self, State *s, CVar *args, int n);
CVar StmtStep(NativeObject *self, State *s, CVar *args, int n);
CVar StmtReset(NativeObject *self, State *s, CVar *args, int n);
CVar StmtColumns(NativeObject *self, State *s, CVar *args, int n);
CVar StmtClose(NativeObject *self, State *s, CVar *args, int n);

// db:exec(sql) → table or nil
// Uses sqlite3_prepare_v2 so we can distinguish empty SELECT from non-SELECT.

CVar DbExec(NativeObject *self, State *s, CVar *args, int n) {
    if (n < 1) ThrowBadArgument(1, "db:exec", "sql expected");
    CVar a0 = inter::GetNativeArg(s, args, n, 0);
    std::string sql = inter::FakeluaToNativeString(s, a0);

    auto *obj = UnwrapDb(self);
    if (!obj || !obj->db) error("db:exec: database is closed");

    const char *sqlp = sql.data();
    const char *sql_end = sqlp + sql.size();
    CVar last_tbl = inter::NativeToFakeluaNil(s);
    bool have_rows = false;

    while (sqlp < sql_end) {
        while (sqlp < sql_end && (*sqlp == ' ' || *sqlp == '\t' || *sqlp == '\n' || *sqlp == '\r' || *sqlp == ';')) {
            ++sqlp;
        }
        if (sqlp >= sql_end) break;

        sqlite3_stmt *stmt = nullptr;
        const char *tail = nullptr;
        const int nbyte = static_cast<int>(std::min(static_cast<size_t>(sql_end - sqlp), static_cast<size_t>(std::numeric_limits<int>::max())));
        int rc = sqlite3_prepare_v2(obj->db, sqlp, nbyte, &stmt, &tail);
        if (rc != SQLITE_OK) {
            const char *err = sqlite3_errmsg(obj->db);
            if (stmt) sqlite3_finalize(stmt);
            LOG_ERROR(s, "sqlite", "db:exec prepare failed: err={}", err ? err : "unknown error");
            error("db:exec: " + std::string(err ? err : "unknown error"));
        }
        if (!stmt) {
            // prepare 成功但 stmt 为空：空语句 / 开头 NUL。tail 不前进时必须推进，否则死循环。
            const char *nextp = (tail && tail > sqlp) ? tail : sqlp + 1;
            if (nextp > sql_end) nextp = sql_end;
            sqlp = nextp;
            continue;
        }
        struct SqliteStmtGuard {
            sqlite3_stmt *s;
            ~SqliteStmtGuard() {
                if (s) sqlite3_finalize(s);
            }
        } stmt_guard{stmt};

        LOG_DEBUG(s, "sqlite", "db:exec: sql={}", sql);
        int col_count = sqlite3_column_count(stmt);
        CVar tbl = table::TableHelper::CreateTable(s);

        if (col_count > 0) {
            std::vector<std::string> col_names;
            col_names.reserve(col_count);
            for (int i = 0; i < col_count; i++) {
                const char *name = sqlite3_column_name(stmt, i);
                col_names.push_back(name ? name : "");
            }

            int64_t row_idx = 1;
            while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
                CVar row_tbl = table::TableHelper::CreateTable(s);
                for (int i = 0; i < col_count; i++) {
                    CVar val = SqliteColumnToCVar(s, stmt, i);
                    table::TableHelper::SetTableStrId(s, row_tbl, col_names[i].c_str(), val);
                }
                table::TableHelper::SetTableInt(s, tbl, row_idx++, row_tbl);
            }
            if (rc != SQLITE_DONE) {
                const char *err = sqlite3_errmsg(obj->db);
                error("db:exec: " + std::string(err ? err : "unknown error"));
            }
            last_tbl = tbl;
            have_rows = true;
        } else {
            rc = sqlite3_step(stmt);
            if (rc != SQLITE_DONE) {
                const char *err = sqlite3_errmsg(obj->db);
                error("db:exec: " + std::string(err ? err : "unknown error"));
            }
        }
        if (!tail || tail <= sqlp) break;
        sqlp = tail;
    }

    if (have_rows) {
        return last_tbl;
    }
    return inter::NativeToFakeluaNil(s);
}

// db:prepare(sql) → stmt object
CVar DbPrepare(NativeObject *self, State *s, CVar *args, int n) {
    if (n < 1) ThrowBadArgument(1, "db:prepare", "sql expected");
    CVar a0 = inter::GetNativeArg(s, args, n, 0);
    std::string sql = inter::FakeluaToNativeString(s, a0);

    auto *obj = UnwrapDb(self);
    if (!obj || !obj->db) error("db:prepare: database is closed");

    sqlite3_stmt *stmt = nullptr;
    const int nbyte = sql.size() > static_cast<size_t>(std::numeric_limits<int>::max()) ? std::numeric_limits<int>::max() : static_cast<int>(sql.size());
    int rc = sqlite3_prepare_v2(obj->db, sql.c_str(), nbyte, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        const char *err = sqlite3_errmsg(obj->db);
        if (stmt) sqlite3_finalize(stmt);
        error("db:prepare: " + std::string(err ? err : "unknown error"));
    }
    if (!stmt) {
        error("db:prepare: empty SQL statement");
    }

    // Create stmt NativeObject
    int64_t gid = s->GetNativeObjectManager().CreateGroup();
    auto *nat = s->GetNativeObjectManager().Create(gid, "sqlite_stmt");
    auto *stmt_obj = new StmtObject();
    stmt_obj->db = obj->db;
    stmt_obj->stmt = stmt;
    nat->SetFinalizer([](NativeObject *self) {
        UnregisterSqliteWrapper(self);
        auto *obj = UnwrapStmt(self);
        if (obj) {
            if (obj->stmt) {
                sqlite3_finalize(obj->stmt);
            }
            delete obj;
            self->SetInt("__sqlite_stmt__", 0);
        }
    });
    nat->RegisterMethod("bind", StmtBind);
    nat->RegisterMethod("step", StmtStep);
    nat->RegisterMethod("reset", StmtReset);
    nat->RegisterMethod("columns", StmtColumns);
    nat->RegisterMethod("close", StmtClose);
    nat->SetInt("__sqlite_stmt__", reinterpret_cast<int64_t>(stmt_obj));
    RegisterSqliteWrapper(s, nat);

    return inter::NativeToFakeluaNativeObject(s, nat);
}

// stmt:bind(...) — bind positional parameters
CVar StmtBind(NativeObject *self, State *s, CVar *args, int n) {
    auto *obj = UnwrapStmt(self);
    if (!obj || !obj->stmt) error("stmt:bind: statement is closed");

    // Clear existing bindings
    sqlite3_clear_bindings(obj->stmt);

    // Bind each argument positionally
    for (int i = 0; i < n; i++) {
        CVar arg = inter::GetNativeArg(s, args, n, i);
        int rc;
        if (arg.type_ == static_cast<int>(VarType::Nil)) {
            rc = sqlite3_bind_null(obj->stmt, i + 1);
        } else if (arg.type_ == static_cast<int>(VarType::Int)) {
            rc = sqlite3_bind_int64(obj->stmt, i + 1, arg.data_.i);
        } else if (arg.type_ == static_cast<int>(VarType::Float)) {
            rc = sqlite3_bind_double(obj->stmt, i + 1, arg.data_.f);
        } else if (arg.type_ == static_cast<int>(VarType::Bool)) {
            rc = sqlite3_bind_int(obj->stmt, i + 1, arg.data_.b ? 1 : 0);
        } else if (arg.type_ == static_cast<int>(VarType::String) || arg.type_ == static_cast<int>(VarType::StringId)) {
            std::string str = inter::FakeluaToNativeString(s, arg);
            if (str.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
                error("stmt:bind: string too large at position " + std::to_string(i + 1));
            }
            rc = sqlite3_bind_text(obj->stmt, i + 1, str.data(), static_cast<int>(str.size()), SQLITE_TRANSIENT);
        } else {
            error("stmt:bind: unsupported type at position " + std::to_string(i + 1));
        }
        if (rc != SQLITE_OK) {
            error("stmt:bind: " + std::string(sqlite3_errmsg(obj->db)));
        }
    }

    return inter::NativeToFakeluaNil(s);
}

// stmt:step() → row table or nil
CVar StmtStep(NativeObject *self, State *s, CVar * /*args*/, int /*n*/) {
    auto *obj = UnwrapStmt(self);
    if (!obj || !obj->stmt) error("stmt:step: statement is closed");

    int rc = sqlite3_step(obj->stmt);
    if (rc == SQLITE_ROW) {
        LOG_DEBUG(s, "sqlite", "stmt:step: row ready");
        int col_count = sqlite3_column_count(obj->stmt);
        CVar row = table::TableHelper::CreateTable(s);
        for (int i = 0; i < col_count; i++) {
            const char *name = sqlite3_column_name(obj->stmt, i);
            CVar val = SqliteColumnToCVar(s, obj->stmt, i);
            table::TableHelper::SetTableStrId(s, row, name ? name : "", val);
        }
        return row;
    } else if (rc == SQLITE_DONE) {
        LOG_DEBUG(s, "sqlite", "stmt:step: done");
        return inter::NativeToFakeluaNil(s);
    } else {
        LOG_ERROR(s, "sqlite", "stmt:step failed: err={}", sqlite3_errmsg(obj->db));
        error("stmt:step: " + std::string(sqlite3_errmsg(obj->db)));
    }
}

// stmt:reset() — reset for re-execution
CVar StmtReset(NativeObject *self, State *s, CVar * /*args*/, int /*n*/) {
    auto *obj = UnwrapStmt(self);
    if (!obj || !obj->stmt) error("stmt:reset: statement is closed");

    int rc = sqlite3_reset(obj->stmt);
    if (rc != SQLITE_OK) {
        error("stmt:reset: " + std::string(sqlite3_errmsg(obj->db)));
    }
    return inter::NativeToFakeluaNil(s);
}

// stmt:columns() → column names table
CVar StmtColumns(NativeObject *self, State *s, CVar * /*args*/, int /*n*/) {
    auto *obj = UnwrapStmt(self);
    if (!obj || !obj->stmt) error("stmt:columns: statement is closed");

    int col_count = sqlite3_column_count(obj->stmt);
    CVar tbl = table::TableHelper::CreateTable(s);
    for (int i = 0; i < col_count; i++) {
        const char *name = sqlite3_column_name(obj->stmt, i);
        table::TableHelper::SetTableInt(s, tbl, i + 1, inter::NativeToFakeluaString(s, name ? name : ""));
    }
    return tbl;
}

// stmt:close() — finalize the statement
CVar StmtClose(NativeObject *self, State *s, CVar * /*args*/, int /*n*/) {
    auto *obj = UnwrapStmt(self);
    if (!obj || !obj->stmt) return inter::NativeToFakeluaNil(s);

    int rc = sqlite3_finalize(obj->stmt);
    obj->stmt = nullptr;
    obj->db = nullptr;
    delete obj;
    self->SetInt("__sqlite_stmt__", 0);
    UnregisterSqliteWrapper(self);
    if (rc != SQLITE_OK) {
        error(std::string("stmt:close: ") + sqlite3_errstr(rc));
    }
    return inter::NativeToFakeluaNil(s);
}

// db:last_insert_rowid()
CVar DbLastInsertRowid(NativeObject *self, State *s, CVar * /*args*/, int /*n*/) {
    auto *obj = UnwrapDb(self);
    if (!obj || !obj->db) error("db:last_insert_rowid: database is closed");
    return inter::NativeToFakeluaLonglong(s, sqlite3_last_insert_rowid(obj->db));
}

// db:changes()
CVar DbChanges(NativeObject *self, State *s, CVar * /*args*/, int /*n*/) {
    auto *obj = UnwrapDb(self);
    if (!obj || !obj->db) error("db:changes: database is closed");
    return inter::NativeToFakeluaLonglong(s, sqlite3_changes64(obj->db));
}

// db:close()
CVar DbClose(NativeObject *self, State *s, CVar * /*args*/, int /*n*/) {
    auto *obj = UnwrapDb(self);
    if (obj) {
        if (obj->db) {
            sqlite3_close_v2(obj->db);
            obj->db = nullptr;
        }
        delete obj;
        self->SetInt("__sqlite_db__", 0);
        UnregisterSqliteWrapper(self);
    }
    return inter::NativeToFakeluaNil(s);
}

// sqlite.open(filename) → db object
static CVar SqliteOpen(State *s, CVar *args, int n) {
    if (n < 1) ThrowBadArgument(1, "sqlite.open", "filename expected");
    CVar a0 = inter::GetNativeArg(s, args, n, 0);
    std::string filename = inter::FakeluaToNativeString(s, a0);

    // 确保 SQLite 已初始化（某些平台需要）。sqlite3_initialize 自身幂等且线程安全，直接
    // 调即可，不用留一个进程级的 static 来记"已经初始化过了"。
    const int init_rc = sqlite3_initialize();
    if (init_rc != SQLITE_OK) {
        error(std::format("sqlite.open: sqlite3_initialize failed: {}", init_rc));
    }

    sqlite3 *db = nullptr;
    int rc = sqlite3_open_v2(filename.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        std::string err = db ? sqlite3_errmsg(db) : "unknown error";
        if (db) sqlite3_close(db);
        error("sqlite.open: cannot open database: " + err);
    }

    // Create NativeObject wrapper
    int64_t gid = s->GetNativeObjectManager().CreateGroup();
    auto *nat = s->GetNativeObjectManager().Create(gid, "sqlite_db");
    auto *db_obj = new DbObject();
    db_obj->db = db;
    nat->SetFinalizer([](NativeObject *self) {
        UnregisterSqliteWrapper(self);
        auto *obj = UnwrapDb(self);
        if (obj) {
            if (obj->db) {
                sqlite3_close_v2(obj->db);
            }
            delete obj;
            self->SetInt("__sqlite_db__", 0);
        }
    });
    nat->RegisterMethod("exec", DbExec);
    nat->RegisterMethod("prepare", DbPrepare);
    nat->RegisterMethod("last_insert_rowid", DbLastInsertRowid);
    nat->RegisterMethod("changes", DbChanges);
    nat->RegisterMethod("close", DbClose);
    nat->SetInt("__sqlite_db__", reinterpret_cast<int64_t>(db_obj));
    RegisterSqliteWrapper(s, nat);

    return inter::NativeToFakeluaNativeObject(s, nat);
}

// Registration
void RegisterSqliteLibraryApi(State *s) {
    if (!s) return;
    RegisterNativeFunction(s, "sqlite.open", 1, false, SqliteOpen);
}

}// namespace fakelua::sqlite
