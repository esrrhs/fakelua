#include "native/utf8/native_utf8.h"
#include "jit/jit_error_boundary.h"
#include "native/native_common.h"
#include "native/object/native_object.h"
#include "native/string/native_string.h"
#include "var/var.h"
#include <cstdint>
#include <new>
#include <string>
#include <string_view>

namespace fakelua::utf8 {

using string::GetStringArgView;

// UTF-8 encoding/decoding helpers
// Encode a single Unicode code point into UTF-8 bytes, append to out.
// Returns true on success, false if the code point is invalid.
static bool EncodeUtf8(int64_t cp, std::string &out) {
    if (cp < 0 || cp > 0x10FFFF) return false;
    // Surrogate range is invalid for UTF-8
    if (cp >= 0xD800 && cp <= 0xDFFF) return false;

    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    return true;
}

// Decode one UTF-8 code point starting at s[pos].
// When lax is true (Lua 5.4), allows surrogates and extended UTF-8 up to 0x7FFFFFFF (5-6 bytes),
// while still rejecting overlong encodings, invalid continuation bytes, and 0xFE/0xFF.
// Returns the code point (or -1 on invalid byte) and advances pos.
static int64_t DecodeUtf8(const std::string_view &sv, size_t &pos, bool lax = false) {
    if (pos >= sv.size()) return -1;
    unsigned char c = static_cast<unsigned char>(sv[pos]);

    if (c <= 0x7F) {
        pos += 1;
        return c;
    }

    uint32_t cp = 0;
    size_t len = 0;
    uint32_t min_cp = 0;
    if ((c >> 5) == 0x06) {// 110xxxxx → 2 bytes
        cp = c & 0x1Fu;
        len = 2;
        min_cp = 0x80u;
    } else if ((c >> 4) == 0x0E) {// 1110xxxx → 3 bytes
        cp = c & 0x0Fu;
        len = 3;
        min_cp = 0x800u;
    } else if ((c >> 3) == 0x1E) {// 11110xxx → 4 bytes
        cp = c & 0x07u;
        len = 4;
        min_cp = 0x10000u;
    } else if (lax && (c >> 2) == 0x3E) {// 111110xx → 5 bytes (extended UTF-8, lax only)
        cp = c & 0x03u;
        len = 5;
        min_cp = 0x200000u;
    } else if (lax && (c >> 1) == 0x7E) {// 1111110x → 6 bytes (extended UTF-8, lax only)
        cp = c & 0x01u;
        len = 6;
        min_cp = 0x4000000u;
    } else {
        // Invalid leading byte
        pos += 1;
        return -1;
    }

    if (pos + len > sv.size()) {
        pos = sv.size();
        return -1;
    }

    for (size_t i = 1; i < len; ++i) {
        unsigned char next = static_cast<unsigned char>(sv[pos + i]);
        if ((next >> 6) != 0x02) {// must be 10xxxxxx
            pos += 1;
            return -1;
        }
        cp = (cp << 6) | static_cast<uint32_t>(next & 0x3Fu);
    }

    // Overlong encodings are always invalid, even in lax mode.
    if (cp < min_cp) {
        pos += 1;
        return -1;
    }
    if (!lax) {
        if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            pos += 1;
            return -1;
        }
    }

    pos += len;
    return static_cast<int64_t>(cp);
}

static bool IsLuaTruthy(const CVar &v) {
    return v.type_ != static_cast<int>(VarType::Nil) && !(v.type_ == static_cast<int>(VarType::Bool) && !v.data_.b);
}

// Count UTF-16 surrogate pairs needed for a code point (for offset calc)
static int Utf16Units(int64_t cp) {
    return (cp > 0xFFFF) ? 2 : 1;
}

// Use shared CheckNumberArg from native_common.h

// utf8.char(...)
// Takes zero or more integers, returns a UTF-8 string.
static CVar Utf8Char(State *state, CVar *args, int n) {
    std::string out;
    out.reserve(static_cast<size_t>(n) * 3);
    for (int i = 0; i < n; ++i) {
        CVar a = inter::GetNativeArg(state, args, n, i);
        CheckNumberArg(a, i + 1, "utf8.char");
        int64_t cp = CheckIntegerArg(a, i + 1, "utf8.char");
        if (cp < 0 || !EncodeUtf8(cp, out)) {
            ThrowFakeluaException("bad argument to 'utf8.char' (value out of range)");
        }
    }
    return inter::NativeToFakeluaString(state, out);
}

// utf8.codepoint(s [, i [, j [, lax]]])
// Returns code points for all characters between positions i and j (inclusive).
static CVar Utf8Codepoint(State *state, CVar *args, int n) {
    if (n < 1) ThrowBadArgument(1, "utf8.codepoint", "string expected");

    CVar a0 = inter::GetNativeArg(state, args, n, 0);
    CheckStringArg(a0, 1, "utf8.codepoint");
    std::string s_sv;
    std::string_view sv = GetStringArgView(a0, s_sv);

    int64_t len = static_cast<int64_t>(sv.size());

    // Parse i (default 1)。Lua 5.4 codepoint 的 i/j 是 luaL_optinteger：显式 nil 与省略等价。
    CVar i_var = (n >= 2) ? inter::GetNativeArg(state, args, n, 1) : CVar{static_cast<int>(VarType::Nil)};
    int64_t i = 1;
    if (n >= 2 && i_var.type_ != static_cast<int>(VarType::Nil)) {
        i = CheckIntegerArg(i_var, 2, "utf8.codepoint");
    }
    // Parse j (default i)
    CVar j_var = (n >= 3) ? inter::GetNativeArg(state, args, n, 2) : CVar{static_cast<int>(VarType::Nil)};
    int64_t j = i;
    if (n >= 3 && j_var.type_ != static_cast<int>(VarType::Nil)) {
        j = CheckIntegerArg(j_var, 3, "utf8.codepoint");
    }
    const bool lax = (n >= 4) && IsLuaTruthy(inter::GetNativeArg(state, args, n, 3));

    // Negative indices count from the end. Index 0 is not from-end (Lua u_posrelat).
    i = LuaPosRelat(i, len);
    j = LuaPosRelat(j, len);
    if (i < 1) {
        ThrowFakeluaException("bad argument #2 to 'utf8.codepoint' (out of bounds)");
    }
    if (j > len) {
        ThrowFakeluaException("bad argument #3 to 'utf8.codepoint' (out of bounds)");
    }
    if (i > j) return inter::AllocMultiCVar(state, 0);

    // Characters that start in [i, j]. A character may extend past j.
    std::vector<int64_t> codepoints;
    size_t pos = static_cast<size_t>(i - 1);
    const size_t limit = static_cast<size_t>(j);
    while (pos < limit) {
        int64_t cp = DecodeUtf8(sv, pos, lax);
        if (cp < 0) {
            ThrowFakeluaException("invalid UTF-8 code");
        }
        codepoints.push_back(cp);
    }

    if (codepoints.empty()) return inter::NativeToFakeluaNil(state);

    if (codepoints.size() == 1) {
        return inter::NativeToFakeluaLonglong(state, codepoints[0]);
    }

    CVar multi = inter::AllocMultiCVar(state, static_cast<int>(codepoints.size()));
    for (size_t k = 0; k < codepoints.size(); ++k) {
        inter::SetMultiCVarElement(multi, static_cast<int>(k), inter::NativeToFakeluaLonglong(state, codepoints[k]));
    }
    return multi;
}

struct Utf8CodesState {
    std::string text;
    size_t pos = 0;
    bool lax = false;
};

extern "C" CVar Utf8CodesIterator(VarClosure *cl, CVar /*s*/, CVar /*var*/) {
    if (!cl || cl->upvalue_count < 2) {
        return CVar{static_cast<int>(VarType::Nil)};
    }
    State *iter_state = reinterpret_cast<State *>(cl->upvalues[0]->data_.i);
    auto *gs = reinterpret_cast<Utf8CodesState *>(cl->upvalues[1]->data_.i);
    if (!iter_state || !gs) {
        return inter::NativeToFakeluaNil(iter_state);
    }
    // This closure is called directly by generated C, bypassing the native
    // function bridge. Do not unwind a C++ exception through a TCC frame.
    return GuardJitEntry(iter_state, [&]() -> CVar {
        if (gs->pos >= gs->text.size()) {
            return inter::NativeToFakeluaNil(iter_state);
        }
        const size_t start = gs->pos;
        std::string_view sv = gs->text;
        int64_t cp = DecodeUtf8(sv, gs->pos, gs->lax);
        if (cp < 0) {
            ThrowFakeluaException("invalid UTF-8 code");
        }
        CVar multi = inter::AllocMultiCVar(iter_state, 2);
        inter::SetMultiCVarElement(multi, 0, inter::NativeToFakeluaLonglong(iter_state, static_cast<int64_t>(start + 1)));
        inter::SetMultiCVarElement(multi, 1, inter::NativeToFakeluaLonglong(iter_state, cp));
        return multi;
    });
}

// utf8.codes(s [, lax])
static CVar Utf8Codes(State *state, CVar *args, int n) {
    if (n < 1) ThrowBadArgument(1, "utf8.codes", "string expected");

    CVar a0 = inter::GetNativeArg(state, args, n, 0);
    CheckStringArg(a0, 1, "utf8.codes");
    std::string temp;
    std::string text(GetStringArgView(a0, temp));
    const bool lax = (n >= 2) && IsLuaTruthy(inter::GetNativeArg(state, args, n, 1));

    auto &alloc = state->GetValueAllocator();
    auto *gs = alloc.New<Utf8CodesState>(std::move(text), 0, lax);
    return MakeIteratorClosure(state, reinterpret_cast<void *>(Utf8CodesIterator), gs);
}

// utf8.len(s [, i [, j [, lax]]])
// Returns the number of UTF-8 characters in s between positions i and j.
// If it finds an invalid byte, returns nil + position of the invalid byte.
static CVar Utf8Len(State *state, CVar *args, int n) {
    if (n < 1) ThrowBadArgument(1, "utf8.len", "string expected");

    CVar a0 = inter::GetNativeArg(state, args, n, 0);
    CheckStringArg(a0, 1, "utf8.len");
    std::string s_sv;
    std::string_view sv = GetStringArgView(a0, s_sv);

    int64_t byte_len = static_cast<int64_t>(sv.size());

    // Parse i (default 1)。Lua 5.4 utflen 的 i/j 是 luaL_optinteger：显式 nil 与省略等价。
    CVar i_var = (n >= 2) ? inter::GetNativeArg(state, args, n, 1) : CVar{static_cast<int>(VarType::Nil)};
    int64_t i = 1;
    if (n >= 2 && i_var.type_ != static_cast<int>(VarType::Nil)) {
        i = CheckIntegerArg(i_var, 2, "utf8.len");
    }
    // Parse j (default -1, meaning end of string)
    CVar j_var = (n >= 3) ? inter::GetNativeArg(state, args, n, 2) : CVar{static_cast<int>(VarType::Nil)};
    int64_t j = -1;
    if (n >= 3 && j_var.type_ != static_cast<int>(VarType::Nil)) {
        j = CheckIntegerArg(j_var, 3, "utf8.len");
    }
    const bool lax = (n >= 4) && IsLuaTruthy(inter::GetNativeArg(state, args, n, 3));

    // Negative indices count from the end. Index 0 is not from-end (Lua u_posrelat).
    i = LuaPosRelat(i, byte_len);
    j = LuaPosRelat(j, byte_len);

    // Lua 5.4：越界是参数错误。非法字节序列才返回 nil + 出错位置。
    if (i < 1 || i > byte_len + 1) {
        ThrowFakeluaException("bad argument #2 to 'utf8.len' (initial position out of bounds)");
    }
    if (j > byte_len) {
        ThrowFakeluaException("bad argument #3 to 'utf8.len' (final position out of bounds)");
    }

    if (i > j) {
        return inter::NativeToFakeluaInt(state, 0);
    }

    int64_t count = 0;
    size_t pos = static_cast<size_t>(i - 1);
    size_t end_pos = static_cast<size_t>(j);

    while (pos < end_pos) {
        size_t start = pos;
        int64_t cp = DecodeUtf8(sv, pos, lax);
        if (cp < 0) {
            // Invalid byte sequence - return nil + byte position
            CVar multi = inter::AllocMultiCVar(state, 2);
            inter::SetMultiCVarElement(multi, 0, inter::NativeToFakeluaNil(state));
            inter::SetMultiCVarElement(multi, 1, inter::NativeToFakeluaLonglong(state, static_cast<int64_t>(start + 1)));
            return multi;
        }
        if (static_cast<int64_t>(start + 1) >= i) {
            count++;
        }
    }

    return inter::NativeToFakeluaLonglong(state, count);
}

// utf8.offset(s, n [, i])
// Returns the byte position of the n-th character in s, starting at position i.
// n can be negative (count backward from i, matching Lua 5.4).
static CVar Utf8Offset(State *state, CVar *args, int n) {
    // s 与 n 都必填（i 可选，默认 1）
    if (n < 1) ThrowBadArgument(1, "utf8.offset", "string expected");
    if (n < 2) ThrowBadArgument(2, "utf8.offset", "number expected");

    CVar a0 = inter::GetNativeArg(state, args, n, 0);
    CheckStringArg(a0, 1, "utf8.offset");
    std::string s_sv;
    std::string_view sv = GetStringArgView(a0, s_sv);

    int64_t byte_len = static_cast<int64_t>(sv.size());

    // Parse n (which character)
    CVar target_n_var = inter::GetNativeArg(state, args, n, 1);
    int64_t target_n = CheckIntegerArg(target_n_var, 2, "utf8.offset");

    // Parse i (starting byte position, default 1 if n>=0, len+1 if n<0)。
    // Lua 5.4 byteoffset 的 i 是 luaL_optinteger：显式 nil 与省略等价；n 是 checkinteger。
    CVar i_var = (n >= 3) ? inter::GetNativeArg(state, args, n, 2) : CVar{static_cast<int>(VarType::Nil)};
    int64_t start_i = (target_n >= 0) ? 1 : byte_len + 1;
    if (n >= 3 && i_var.type_ != static_cast<int>(VarType::Nil)) {
        start_i = CheckIntegerArg(i_var, 3, "utf8.offset");
    }

    // Lua: 1 <= posi <= len+1 (relative negative i counts from the end; 0 is not from-end)
    start_i = LuaPosRelat(start_i, byte_len);
    if (start_i < 1 || start_i > byte_len + 1) {
        ThrowFakeluaException("bad argument #3 to 'utf8.offset' (position out of range)");
    }

    int64_t posi = start_i - 1;// 0-based, in [0, len]
    auto iscont = [&](int64_t p) -> bool { return p >= 0 && p < byte_len && (static_cast<unsigned char>(sv[static_cast<size_t>(p)]) & 0xC0) == 0x80; };

    if (target_n == 0) {
        while (posi > 0 && iscont(posi)) {
            --posi;
        }
        return inter::NativeToFakeluaLonglong(state, posi + 1);
    }

    // n != 0: Lua errors if i points at a continuation byte.
    if (iscont(posi)) {
        ThrowFakeluaException("initial position is a continuation byte");
    }

    if (target_n > 0) {
        --target_n;// do not move for the 1st character
        while (target_n > 0 && posi < byte_len) {
            do {
                ++posi;
            } while (posi < byte_len && iscont(posi));
            --target_n;
        }
    } else {
        while (target_n < 0 && posi > 0) {
            do {
                --posi;
            } while (posi > 0 && iscont(posi));
            ++target_n;
        }
    }

    if (target_n == 0) {
        return inter::NativeToFakeluaLonglong(state, posi + 1);
    }
    return inter::NativeToFakeluaNil(state);
}

void RegisterUtf8LibraryApi(State *s) {
    if (!s) return;

    // utf8.char(...)
    RegisterNativeFunction(s, "utf8.char", 0, true, [](State *state, CVar *args, int n) -> CVar { return Utf8Char(state, args, n); });

    // utf8.codepoint(s [, i [, j [, lax]]])
    RegisterNativeFunction(s, "utf8.codepoint", 1, true, [](State *state, CVar *args, int n) -> CVar { return Utf8Codepoint(state, args, n); });

    // utf8.codes(s [, lax])
    RegisterNativeFunction(s, "utf8.codes", 1, true, [](State *state, CVar *args, int n) -> CVar { return Utf8Codes(state, args, n); });

    // utf8.len(s [, i [, j [, lax]]])
    RegisterNativeFunction(s, "utf8.len", 1, true, [](State *state, CVar *args, int n) -> CVar { return Utf8Len(state, args, n); });

    // utf8.offset(s, n [, i])
    RegisterNativeFunction(s, "utf8.offset", 2, true, [](State *state, CVar *args, int n) -> CVar { return Utf8Offset(state, args, n); });
}

}// namespace fakelua::utf8
