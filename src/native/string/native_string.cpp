#include "native/string/native_string.h"
#include "compile/c_runtime_header.h"
#include "jit/jit_error_boundary.h"
#include "native/native_common.h"
#include "native/object/native_object.h"
#include "native/string/lua_pattern.h"
#include "native/table/native_table.h"
#include "state/state.h"
#include "util/utf8_io.h"
#include "var/var.h"
#include "var/var_multi.h"
#include "var/var_string.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <cinttypes>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <locale>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace fakelua::string {

static inline int64_t NormalizePos(int64_t pos, int64_t len) {
    return LuaPosRelat(pos, len);
}

// Lua 模式（pattern matching，见 lua_pattern.h）辅助。
// find/match/gmatch/gsub 使用的是 Lua 5.4 语义的模式，不是正则。
namespace {

namespace lp = lua_pattern;

// 把一个捕获值转成 Lua 值：位置捕获返回整数，其余返回（可能为空的）字符串。
CVar CaptureToCVar(State *state, const char *src_base, const lp::MatchResult &m, int i) {
    const auto &cap = m.caps[i];
    if (cap.len == lp::kCapPosition) {
        return inter::NativeToFakeluaInt(state, static_cast<int64_t>(cap.init - src_base) + 1);
    }
    return inter::NativeToFakeluaStringView(state, std::string_view(cap.init, static_cast<size_t>(cap.len)));
}

// gsub 字符串替换中 %1-%9 引用捕获：位置捕获转成十进制数字串，其余为捕获切片。
static std::string CaptureToLuaString(const char *src_base, const lp::MatchResult &m, int i) {
    const auto &cap = m.caps[i];
    if (cap.len == lp::kCapPosition) {
        return std::to_string(static_cast<int64_t>(cap.init - src_base) + 1);
    }
    if (cap.len == lp::kCapUnfinished) {
        ThrowFakeluaException("unfinished capture");
    }
    return std::string(cap.init, static_cast<size_t>(cap.len));
}

// 组装 find 的返回：start, end（1-based，零宽匹配允许 end == start-1），后接捕获。
// 匹配成功但存在未闭合捕获时与 Lua 一样报 "unfinished capture"。
static void CheckCapturesFinished(const lp::MatchResult &m) {
    for (int i = 0; i < m.level; ++i) {
        if (m.caps[i].len == lp::kCapUnfinished) {
            ThrowFakeluaException("unfinished capture");
        }
    }
}

CVar BuildFindResult(State *state, const char *src_base, const lp::MatchResult &m) {
    CheckCapturesFinished(m);
    const int64_t start = m.begin - src_base + 1;
    const int64_t finish = m.end - src_base;// 1-based 闭区间尾（零宽时为 start-1）
    const int total = 2 + m.level;
    CVar multi = inter::AllocMultiCVar(state, total);
    inter::SetMultiCVarElement(multi, 0, inter::NativeToFakeluaInt(state, start));
    inter::SetMultiCVarElement(multi, 1, inter::NativeToFakeluaInt(state, finish));
    for (int i = 0; i < m.level; ++i) {
        inter::SetMultiCVarElement(multi, i + 2, CaptureToCVar(state, src_base, m, i));
    }
    return multi;
}

// This runtime exposes 64-bit lua_Integer values, so explicit integer widths
// are limited to 8 bytes. Bare i/I follows C's int width, as in Lua 5.4.
static int ParsePackIntegralSize(const char *&p, const char *end) {
    if (p >= end || *p < '0' || *p > '9') return static_cast<int>(sizeof(int));
    int sz = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        int d = *p - '0';
        if (sz > (INT_MAX - d) / 10) {
            ThrowFakeluaException("integral size out of limits");
        }
        sz = sz * 10 + d;
        ++p;
    }
    if (sz < 1 || sz > 8) {
        ThrowFakeluaException("integral size out of limits");
    }
    return sz;
}

static constexpr int kMaxPackBlock = 64 * 1024 * 1024;
static constexpr int kMaxPackAlign = 32;

static int ParsePackDecSize(const char *&p, const char *end, int minv, int maxv, int default_v);

static size_t PackPadding(size_t offset, int max_align, size_t item_size) {
    if (max_align <= 1 || item_size <= 1) return 0;
    const size_t alignment = std::min(static_cast<size_t>(max_align), item_size);
    const size_t mod = offset % alignment;
    return mod == 0 ? 0 : alignment - mod;
}

static void ValidatePackAlignment(int alignment) {
    if (alignment <= 0 || (alignment & (alignment - 1)) != 0) {
        ThrowFakeluaException("format asks for non-power-of-two alignment");
    }
}

static int64_t CheckedPackInteger(const CVar &value, int arg, size_t size, bool is_unsigned) {
    const int64_t integer = CheckIntegerArg(value, arg, "string.pack");
    if (size >= sizeof(int64_t)) return integer;
    const unsigned bits = static_cast<unsigned>(size * CHAR_BIT);
    if (is_unsigned) {
        const uint64_t limit = uint64_t{1} << bits;
        if (integer < 0 || static_cast<uint64_t>(integer) >= limit) {
            ThrowFakeluaException("unsigned overflow");
        }
    } else {
        const int64_t limit = int64_t{1} << (bits - 1);
        if (integer < -limit || integer >= limit) {
            ThrowFakeluaException("integer overflow");
        }
    }
    return integer;
}

static int64_t SignExtendPackedInteger(uint64_t value, size_t size) {
    if (size >= sizeof(int64_t)) return static_cast<int64_t>(value);
    const unsigned bits = static_cast<unsigned>(size * CHAR_BIT);
    const uint64_t sign_bit = uint64_t{1} << (bits - 1);
    if ((value & sign_bit) != 0) {
        value |= (~uint64_t{0}) << bits;
    }
    return static_cast<int64_t>(value);
}

// Parse and consume the option following X. X emits only that option's
// alignment padding; the option itself does not consume/produce a value.
static size_t ParsePackAlignOption(const char *&p, const char *end) {
    while (p < end && *p == ' ') ++p;
    if (p >= end) ThrowFakeluaException("invalid next option for option 'X'");
    const char c = *p++;
    switch (c) {
        case 'b':
        case 'B':
        case 'x':
            return 1;
        case 'h':
        case 'H':
            return sizeof(short);
        case 'l':
        case 'L':
            return sizeof(long);
        case 'j':
        case 'J':
            return sizeof(int64_t);
        case 'T':
            return sizeof(size_t);
        case 'f':
            return sizeof(float);
        case 'd':
            return sizeof(double);
        case 'i':
        case 'I':
            return static_cast<size_t>(ParsePackIntegralSize(p, end));
        case 'c':
            (void) ParsePackDecSize(p, end, 1, kMaxPackBlock, 0);
            return 1;
        case 'z':
            return 1;
        default:
            ThrowFakeluaException("invalid next option for option 'X'");
    }
}

// Parse a decimal size that is present in the format. No digits → default_v.
// Overflow or value outside [minv, maxv] throws (except default_v when absent).
static int ParsePackDecSize(const char *&p, const char *end, int minv, int maxv, int default_v) {
    if (p >= end || *p < '0' || *p > '9') return default_v;
    int64_t sz = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        int d = *p - '0';
        if (sz > (INT64_MAX - d) / 10) {
            ThrowFakeluaException("size out of limits");
        }
        sz = sz * 10 + d;
        ++p;
    }
    if (sz < minv || sz > maxv) {
        ThrowFakeluaException("size out of limits");
    }
    return static_cast<int>(sz);
}

static void CheckFormatItemSize(std::string_view spec) {
    int64_t n = 0;
    for (char ch: spec) {
        if (ch >= '0' && ch <= '9') {
            int d = ch - '0';
            if (n > (1024 * 1024 - d) / 10) {
                ThrowFakeluaException("invalid format (width or precision too large)");
            }
            n = n * 10 + d;
        } else {
            n = 0;
        }
    }
}

}// namespace

// gmatch 迭代器状态（存储在闭包 upvalue 中，arena 分配，无需手动释放）。
// text/pattern 自有副本，跨 tick / arena reset 都安全。
// prev 是上一次产出匹配的【尾后位置】；首轮标记为 SIZE_MAX，使位置 0 的零宽
// 匹配也能产出（与 PUC-Rio gmatch_iter 一致）。
struct GMatchState {
    std::string text;
    std::string pattern;
    size_t prev = std::numeric_limits<size_t>::max();
    size_t pos = 0;// 下一次搜索起点（gmatch 可选 init 的 0-based 位置）
};

// string.pack / packsize / unpack 二进制序列化辅助
struct PackMachine {
    bool big_endian = false;
    int align = 0;// 0 = no alignment

    static bool NativeIsBig() {
        return std::endian::native == std::endian::big;
    }

    // 与 boost::endian::endian_store<T, N, order> 同义：把 v 的低 N 字节按
    // 指定字节序写出（N 小于 sizeof(T) 时截断，调用方都是无符号整型）。
    template<class T, std::size_t N>
    static void StoreN(unsigned char *p, T v, bool big) {
        using U = std::make_unsigned_t<T>;
        const U u = static_cast<U>(v);
        for (std::size_t i = 0; i < N; ++i) {
            const unsigned shift = static_cast<unsigned>(8 * (big ? (N - 1 - i) : i));
            p[i] = static_cast<unsigned char>((u >> shift) & 0xff);
        }
    }

    // 与 boost::endian::endian_load<T, N, order> 同义：读 N 字节零扩展成 T。
    template<class T, std::size_t N>
    static T LoadN(const unsigned char *p, bool big) {
        using U = std::make_unsigned_t<T>;
        U u = 0;
        for (std::size_t i = 0; i < N; ++i) {
            const unsigned shift = static_cast<unsigned>(8 * (big ? (N - 1 - i) : i));
            u = static_cast<U>(u | (static_cast<U>(p[i]) << shift));
        }
        return static_cast<T>(u);
    }

    // data 指向主机字节序下的整数/IEEE 位型。n=3,5,6,7 时调用方传入的是 uint64_t*。
    static void WriteVal(std::string &out, const void *data, size_t n, bool big) {
        unsigned char buf[8];
        switch (n) {
            case 1: {
                uint8_t x = 0;
                std::memcpy(&x, data, 1);
                StoreN<uint8_t, 1>(buf, x, big);
                break;
            }
            case 2: {
                uint16_t x = 0;
                std::memcpy(&x, data, 2);
                StoreN<uint16_t, 2>(buf, x, big);
                break;
            }
            case 3: {
                uint64_t x = 0;
                std::memcpy(&x, data, 8);
                StoreN<uint64_t, 3>(buf, x, big);
                break;
            }
            case 4: {
                uint32_t x = 0;
                std::memcpy(&x, data, 4);
                StoreN<uint32_t, 4>(buf, x, big);
                break;
            }
            case 5: {
                uint64_t x = 0;
                std::memcpy(&x, data, 8);
                StoreN<uint64_t, 5>(buf, x, big);
                break;
            }
            case 6: {
                uint64_t x = 0;
                std::memcpy(&x, data, 8);
                StoreN<uint64_t, 6>(buf, x, big);
                break;
            }
            case 7: {
                uint64_t x = 0;
                std::memcpy(&x, data, 8);
                StoreN<uint64_t, 7>(buf, x, big);
                break;
            }
            case 8: {
                uint64_t x = 0;
                std::memcpy(&x, data, 8);
                StoreN<uint64_t, 8>(buf, x, big);
                break;
            }
            default:
                return;
        }
        out.append(reinterpret_cast<char *>(buf), n);
    }

    static void ReadVal(const unsigned char *src, void *dst, size_t n, bool big) {
        switch (n) {
            case 1: {
                uint8_t x = LoadN<uint8_t, 1>(src, big);
                std::memcpy(dst, &x, 1);
                break;
            }
            case 2: {
                uint16_t x = LoadN<uint16_t, 2>(src, big);
                std::memcpy(dst, &x, 2);
                break;
            }
            case 3: {
                uint64_t x = LoadN<uint64_t, 3>(src, big);
                std::memcpy(dst, &x, 8);
                break;
            }
            case 4: {
                uint32_t x = LoadN<uint32_t, 4>(src, big);
                std::memcpy(dst, &x, 4);
                break;
            }
            case 5: {
                uint64_t x = LoadN<uint64_t, 5>(src, big);
                std::memcpy(dst, &x, 8);
                break;
            }
            case 6: {
                uint64_t x = LoadN<uint64_t, 6>(src, big);
                std::memcpy(dst, &x, 8);
                break;
            }
            case 7: {
                uint64_t x = LoadN<uint64_t, 7>(src, big);
                std::memcpy(dst, &x, 8);
                break;
            }
            case 8: {
                uint64_t x = LoadN<uint64_t, 8>(src, big);
                std::memcpy(dst, &x, 8);
                break;
            }
            default:
                break;
        }
    }

    void PadToMultiple(std::string &out, size_t item_size) {
        if (align <= 0) return;
        size_t current = out.size();
        size_t mod = current % static_cast<size_t>(align);
        if (mod != 0) {
            out.append(static_cast<size_t>(align) - mod, '\0');
        }
    }

    int PackSpec(std::string &out, const char *fmt, const char *end, State *state, CVar *args, int &arg_idx, int total_args);
    int SizeSpec(const char *fmt, const char *end, State *state, CVar *args, int &arg_idx, int total_args);
};

int PackMachine::PackSpec(std::string &out, const char *fmt, const char *end, State *state, CVar *args, int &arg_idx, int total_args) {
    while (fmt < end) {
        char c = *fmt;

        // Spaces are ignored
        if (c == ' ') {
            ++fmt;
            continue;
        }

        // Handle alignment directive !n
        if (c == '!') {
            ++fmt;
            align = ParsePackDecSize(fmt, end, 1, kMaxPackAlign, 0);
            if (align <= 0) return -1;
            continue;
        }

        // Handle endianness
        if (c == '<') {
            big_endian = false;
            ++fmt;
            continue;
        }
        if (c == '>') {
            big_endian = true;
            ++fmt;
            continue;
        }
        // '=' : native endianness, no alignment (x86 = little-endian)
        if (c == '=') {
            big_endian = PackMachine::NativeIsBig();
            align = 0;
            ++fmt;
            continue;
        }

        // Padding byte
        if (c == 'X') {
            ++fmt;
            out.push_back('\0');
            continue;
        }

        // Specifiers that take a size argument: i[n], I[n], c[n]
        if (c == 'c') {
            ++fmt;
            int count = ParsePackDecSize(fmt, end, 1, kMaxPackBlock, 0);
            if (count <= 0) return -1;
            if (arg_idx >= total_args) return -1;
            CVar val = inter::GetNativeArg(state, args, total_args, arg_idx);
            // 标准 Lua：c[n] 的参数必须是 string，Bool/Table 不合法
            if (val.type_ == static_cast<int>(VarType::Bool) || val.type_ == static_cast<int>(VarType::Table)) {
                ThrowFakeluaException("bad argument to 'pack' (string expected)");
            }
            ++arg_idx;
            std::string_view sv = KeyToStringView(val);
            size_t copy_len = sv.size() < static_cast<size_t>(count) ? sv.size() : static_cast<size_t>(count);
            out.append(sv.data(), copy_len);
            if (copy_len < static_cast<size_t>(count)) {
                out.append(static_cast<size_t>(count) - copy_len, '\0');
            }
            continue;
        }

        if (c == 'i' || c == 'I') {
            bool is_unsigned = (c == 'I');
            ++fmt;
            int sz = ParsePackIntegralSize(fmt, end);
            if (arg_idx >= total_args) return -1;
            CVar val = inter::GetNativeArg(state, args, total_args, arg_idx);
            if (val.type_ == static_cast<int>(VarType::Bool) || val.type_ == static_cast<int>(VarType::Table)) {
                ThrowFakeluaException("bad argument to 'string.pack' (number expected)");
            }
            ++arg_idx;
            PadToMultiple(out, static_cast<size_t>(sz));

            if (is_unsigned) {
                uint64_t v = static_cast<uint64_t>(inter::CVarToInteger(val, 0));
                if (sz < 8) {
                    uint64_t mask = (uint64_t{1} << (sz * 8)) - 1;
                    v &= mask;
                }
                WriteVal(out, &v, static_cast<size_t>(sz), big_endian);
            } else {
                int64_t v = inter::CVarToInteger(val, 0);
                uint64_t uv = static_cast<uint64_t>(v);
                if (sz < 8) {
                    uint64_t mask = (uint64_t{1} << (sz * 8)) - 1;
                    uv &= mask;
                }
                WriteVal(out, &uv, static_cast<size_t>(sz), big_endian);
            }
            continue;
        }

        // Fixed-size specifiers
        if (arg_idx >= total_args) return -1;
        CVar val = inter::GetNativeArg(state, args, total_args, arg_idx);
        if (val.type_ == static_cast<int>(VarType::Bool) || val.type_ == static_cast<int>(VarType::Table)) {
            ThrowFakeluaException("bad argument to 'string.pack' (number expected)");
        }
        ++arg_idx;

        switch (c) {
            case 'b': {// signed char
                int64_t v = inter::CVarToInteger(val, 0);
                char b = static_cast<char>(v);
                out.push_back(b);
                break;
            }
            case 'B': {// unsigned char
                int64_t v = inter::CVarToInteger(val, 0);
                unsigned char b = static_cast<unsigned char>(v);
                out.push_back(static_cast<char>(b));
                break;
            }
            case 'h': {// signed short
                int64_t v = inter::CVarToInteger(val, 0);
                PadToMultiple(out, 2);
                int16_t sv = static_cast<int16_t>(v);
                WriteVal(out, &sv, 2, big_endian);
                break;
            }
            case 'H': {// unsigned short
                int64_t v = inter::CVarToInteger(val, 0);
                PadToMultiple(out, 2);
                uint16_t sv = static_cast<uint16_t>(v);
                WriteVal(out, &sv, 2, big_endian);
                break;
            }
            case 'l': {// signed long (4 bytes in Lua)
                int64_t v = inter::CVarToInteger(val, 0);
                PadToMultiple(out, 4);
                int32_t sv = static_cast<int32_t>(v);
                WriteVal(out, &sv, 4, big_endian);
                break;
            }
            case 'L': {// unsigned long (4 bytes in Lua)
                int64_t v = inter::CVarToInteger(val, 0);
                PadToMultiple(out, 4);
                uint32_t sv = static_cast<uint32_t>(v);
                WriteVal(out, &sv, 4, big_endian);
                break;
            }
            case 'j': {// lua_integer (int64)
                int64_t v = inter::CVarToInteger(val, 0);
                PadToMultiple(out, 8);
                WriteVal(out, &v, 8, big_endian);
                break;
            }
            case 'J': {// lua_unsigned (uint64)
                int64_t v = inter::CVarToInteger(val, 0);
                PadToMultiple(out, 8);
                uint64_t uv = static_cast<uint64_t>(v);
                WriteVal(out, &uv, 8, big_endian);
                break;
            }
            case 'T': {// size_t (8 bytes)
                int64_t v = inter::CVarToInteger(val, 0);
                PadToMultiple(out, 8);
                uint64_t uv = static_cast<uint64_t>(v);
                WriteVal(out, &uv, 8, big_endian);
                break;
            }
            case 'f': {// float (4 bytes)
                double dv = inter::CVarToNumber(val, 0.0);
                PadToMultiple(out, 4);
                float fv = static_cast<float>(dv);
                WriteVal(out, &fv, 4, big_endian);
                break;
            }
            case 'd': {// double (8 bytes)
                double dv = inter::CVarToNumber(val, 0.0);
                PadToMultiple(out, 8);
                WriteVal(out, &dv, 8, big_endian);
                break;
            }
            case 'z': {// zero-terminated string
                std::string_view sv = KeyToStringView(val);
                out.append(sv.data(), sv.size());
                out.push_back('\0');
                break;
            }
            default:
                return -1;// unknown specifier
        }
        ++fmt;
    }
    return 0;
}

int PackMachine::SizeSpec(const char *fmt, const char *end, State *state, CVar *args, int &arg_idx, int total_args) {
    size_t total = 0;
    while (fmt < end) {
        char c = *fmt;
        if (c == ' ') {
            ++fmt;
            continue;
        }
        if (c == '!') {
            ++fmt;
            align = ParsePackDecSize(fmt, end, 1, kMaxPackAlign, 0);
            if (align <= 0) return -1;
            continue;
        }
        if (c == '<' || c == '>' || c == '=') {
            ++fmt;
            continue;
        }
        if (c == 'X') {
            ++fmt;
            total += 1;
            continue;
        }
        if (c == 'c') {
            ++fmt;
            int count = ParsePackDecSize(fmt, end, 1, kMaxPackBlock, 0);
            if (count <= 0) return -1;
            if (arg_idx >= total_args) return -1;
            ++arg_idx;
            total += static_cast<size_t>(count);
            continue;
        }
        if (c == 'i' || c == 'I') {
            ++fmt;
            int sz = ParsePackIntegralSize(fmt, end);
            if (arg_idx >= total_args) return -1;
            ++arg_idx;
            if (align > 0) {
                size_t mod = total % static_cast<size_t>(align);
                if (mod != 0) total += static_cast<size_t>(align) - mod;
            }
            total += static_cast<size_t>(sz);
            continue;
        }

        if (arg_idx >= total_args) return -1;
        ++arg_idx;

        size_t item_size = 0;
        switch (c) {
            case 'b':
            case 'B':
                item_size = 1;
                break;
            case 'h':
            case 'H':
                item_size = 2;
                break;
            case 'l':
            case 'L':
                item_size = 4;
                break;
            case 'j':
            case 'J':
            case 'T':
                item_size = 8;
                break;
            case 'f':
                item_size = 4;
                break;
            case 'd':
                item_size = 8;
                break;
            case 'z': {
                CVar val = inter::GetNativeArg(state, args, total_args, arg_idx - 1);
                std::string_view sv = KeyToStringView(val);
                total += sv.size() + 1;
                ++fmt;
                continue;
            }
            default:
                return -1;
        }
        if (align > 0) {
            size_t mod = total % static_cast<size_t>(align);
            if (mod != 0) total += static_cast<size_t>(align) - mod;
        }
        total += item_size;
        ++fmt;
    }
    return static_cast<int>(total);
}

// gmatch 迭代器原生函数
// 闭包签名：CVar (*)(VarClosure *cl, CVar s, CVar var)
// upvalues[0] = State* (as int)
// upvalues[1] = GMatchState* (as int，由 arena 分配，无需手动释放)
extern "C" CVar GMatchIterator(VarClosure *cl, CVar /*s*/, CVar /*var*/) {
    if (!cl || cl->upvalue_count < 2) {
        return CVar{static_cast<int>(VarType::Nil)};
    }
    State *iter_state = reinterpret_cast<State *>(cl->upvalues[0]->data_.i);
    GMatchState *gs = reinterpret_cast<GMatchState *>(cl->upvalues[1]->data_.i);
    if (!iter_state || !gs) {
        return inter::NativeToFakeluaNil(iter_state);
    }

    return GuardJitEntry(iter_state, [&]() -> CVar {
        const size_t slen = gs->text.size();
        size_t pos = gs->pos;
        // gmatch 不像 gsub/find 有锚定概念：模式里的 '^' 是普通字符。
        // 复用 Search 的字面量 / 字符类前置快扫，避免逐字节 MatchAt 重复算 LiteralPrefixLen。
        const char *src = gs->text.data();
        const char *pat = gs->pattern.c_str();
        const size_t plen = gs->pattern.size();
        while (pos <= slen) {
            lua_pattern::MatchResult m;
            if (!lua_pattern::Search(src, slen, pat, plen, pos, m, /*leading_caret_is_anchor=*/false)) {
                break;
            }
            const size_t mst = static_cast<size_t>(m.begin - src);
            const size_t mend = static_cast<size_t>(m.end - src);
            // 零宽匹配只在「不是紧跟上一个产出位置」时产出，否则从下一位继续搜，
            // 避免重复空匹配（PUC-Rio gmatch_iter 语义）。
            if (mend != mst || mst != gs->prev) {
                gs->prev = mend;
                gs->pos = mend;
                CheckCapturesFinished(m);
                if (m.level > 0) {
                    CVar multi = inter::AllocMultiCVar(iter_state, m.level);
                    for (int i = 0; i < m.level; ++i) {
                        inter::SetMultiCVarElement(multi, i, CaptureToCVar(iter_state, src, m, i));
                    }
                    return multi;
                }
                return inter::NativeToFakeluaStringView(iter_state, std::string_view(m.begin, static_cast<size_t>(m.end - m.begin)));
            }
            pos = mst + 1;
        }
        gs->prev = std::numeric_limits<size_t>::max();// 标记迭代结束
        gs->pos = slen + 1;
        return inter::NativeToFakeluaNil(iter_state);
    });
}

std::string_view GetStringArgView(CVar a, std::string &temp) {
    if (a.type_ == static_cast<int>(VarType::String) || a.type_ == static_cast<int>(VarType::StringId)) {
        return KeyToStringView(a);
    } else if (a.type_ == static_cast<int>(VarType::Int) || a.type_ == static_cast<int>(VarType::Float)) {
        temp = AsVar(a).ToString(/*has_quote=*/false, /*has_postfix=*/false);
        return temp;
    }
    return {};
}

// ── Boost.Algorithm 替代实现（语义与 boost::algorithm::*（classic locale）一致）──

// 按 classic locale 裁剪两端（left/right 独立控制）。C locale 的 isspace 就是
// 6 个 ASCII 空白字节，手写集合避免 std::isspace(c, locale) 在 unsigned char
// 形参下找不到 ctype facet 抛 bad_cast（libstdc++ 实测行为）。
static bool IsSpaceClassic(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

static void TrimClassic(std::string &str, bool left, bool right) {
    size_t begin = 0;
    if (left) {
        while (begin < str.size() && IsSpaceClassic(str[begin])) ++begin;
    }
    size_t end = str.size();
    if (right) {
        while (end > begin && IsSpaceClassic(str[end - 1])) --end;
    }
    if (begin == 0 && end == str.size()) return;
    str.erase(end);
    str.erase(0, begin);
}

// classic locale 的 tolower 只折叠 ASCII A-Z（>=128 的字节原样通过）。
static char LowerClassic(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

static bool IEqualsSv(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (LowerClassic(a[i]) != LowerClassic(b[i])) return false;
    }
    return true;
}

static bool IContainsSv(std::string_view sv, std::string_view needle) {
    if (needle.size() > sv.size()) return false;
    if (needle.empty()) return true;
    for (size_t i = 0; i + needle.size() <= sv.size(); ++i) {
        if (IEqualsSv(sv.substr(i, needle.size()), needle)) return true;
    }
    return false;
}

static bool IStartsWithSv(std::string_view sv, std::string_view prefix) {
    return prefix.size() <= sv.size() && IEqualsSv(sv.substr(0, prefix.size()), prefix);
}

static bool IEndsWithSv(std::string_view sv, std::string_view suffix) {
    return suffix.size() <= sv.size() && IEqualsSv(sv.substr(sv.size() - suffix.size()), suffix);
}

void RegisterStringLibraryApi(State *s) {
    if (!s) return;

    RegisterNativeFunction(s, "string.len", 1, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.len", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.len");
        std::string temp;
        std::string_view sv = GetStringArgView(a0, temp);
        return inter::NativeToFakeluaInt(state, static_cast<int64_t>(sv.size()));
    });

    RegisterNativeFunction(s, "string.sub", 2, true, [](State *state, CVar *args, int n) -> CVar {
        // 与 Lua 一致：缺参直接报错，不再悄悄返回空串（差分 fuzz 已抓到过这种宽松）。
        if (n < 1) ThrowBadArgument(1, "string.sub", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.sub", "number expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.sub");
        std::string temp;
        std::string_view sv = GetStringArgView(a0, temp);
        int64_t len = static_cast<int64_t>(sv.size());

        int64_t start_pos = CheckIntegerArg(inter::GetNativeArg(state, args, n, 1), 2, "string.sub");
        // Lua 5.4：j 是 luaL_optinteger（getendpos），显式 nil 与省略等价，默认 -1（末尾）。
        // i 是 luaL_checkinteger，nil 必须报错——与上面 n<2 的缺参报错一致。
        int64_t end_pos = len;
        if (n >= 3) {
            CVar j_var = inter::GetNativeArg(state, args, n, 2);
            if (j_var.type_ != static_cast<int>(VarType::Nil)) {
                end_pos = CheckIntegerArg(j_var, 3, "string.sub");
            }
        }

        start_pos = NormalizePos(start_pos, len);
        end_pos = NormalizePos(end_pos, len);

        if (start_pos < 1) start_pos = 1;
        if (end_pos > len) end_pos = len;

        if (start_pos > end_pos || start_pos > len || end_pos < 1) {
            return inter::NativeToFakeluaStringView(state, "");
        }

        size_t sub_len = static_cast<size_t>(end_pos - start_pos + 1);
        return inter::NativeToFakeluaStringView(state, sv.substr(static_cast<size_t>(start_pos - 1), sub_len));
    });

    RegisterNativeFunction(s, "string.rep", 2, true, [](State *state, CVar *args, int n) -> CVar {
        // Lua 5.4：实参缺失与显式 nil 不同，缺失必报 bad argument（rep 的 s/n 都必填）。
        if (n < 1) ThrowBadArgument(1, "string.rep", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.rep", "number expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.rep");
        std::string temp;
        std::string_view sv = GetStringArgView(a0, temp);

        CVar rep_var = inter::GetNativeArg(state, args, n, 1);
        // luaL_checkinteger：2^63 / NaN / 1.5 必须报错，不能 CVarToInteger 回落到 0（变成空串）。
        int64_t rep_cnt = CheckIntegerArg(rep_var, 2, "string.rep");
        if (rep_cnt <= 0) return inter::NativeToFakeluaStringView(state, "");

        // Lua 5.4：sep 是 luaL_optlstring，显式 nil 与省略等价，默认 ""。
        std::string sep = "";
        if (n >= 3) {
            CVar a2 = inter::GetNativeArg(state, args, n, 2);
            if (a2.type_ != static_cast<int>(VarType::Nil)) {
                CheckStringArg(a2, 3, "string.rep");
                std::string temp_sep;
                sep = std::string(GetStringArgView(a2, temp_sep));
            }
        }

        if (sv.empty() && sep.empty()) {
            return inter::NativeToFakeluaStringView(state, "");
        }

        size_t unit_len = sv.size() + sep.size();
        if (unit_len > 0 && static_cast<uint64_t>(rep_cnt) > (1073741824ULL / unit_len)) {
            ThrowFakeluaException("string.rep: resulting string too large");
        }

        std::string res;
        res.reserve(unit_len * static_cast<size_t>(rep_cnt));
        for (int64_t i = 0; i < rep_cnt; ++i) {
            if (i > 0 && !sep.empty()) res += sep;
            res += sv;
        }
        return inter::NativeToFakeluaStringView(state, res);
    });

    RegisterNativeFunction(s, "string.reverse", 1, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.reverse", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.reverse");
        std::string temp;
        std::string str_val(GetStringArgView(a0, temp));
        std::reverse(str_val.begin(), str_val.end());
        return inter::NativeToFakeluaStringView(state, str_val);
    });

    RegisterNativeFunction(s, "string.lower", 1, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.lower", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.lower");
        std::string temp;
        std::string_view sv = GetStringArgView(a0, temp);
        VarString *vs = VarString::AllocTempRaw(state, sv.size());
        char *out = vs->MutableData();
        for (size_t i = 0; i < sv.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(sv[i]);
            // ASCII 快路径（与 C++ bench / Lua 常见用法一致）；非 A-Z 原样拷贝
            out[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : static_cast<char>(c);
        }
        CVar ret{static_cast<int>(VarType::String)};
        ret.data_.s = vs;
        return ret;
    });

    RegisterNativeFunction(s, "string.upper", 1, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.upper", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.upper");
        std::string temp;
        std::string_view sv = GetStringArgView(a0, temp);
        VarString *vs = VarString::AllocTempRaw(state, sv.size());
        char *out = vs->MutableData();
        for (size_t i = 0; i < sv.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(sv[i]);
            out[i] = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 32) : static_cast<char>(c);
        }
        CVar ret{static_cast<int>(VarType::String)};
        ret.data_.s = vs;
        return ret;
    });

    // string.trim(s) — 两端空白（C locale isspace），Boost.Algorithm
    RegisterNativeFunction(s, "string.trim", 1, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.trim", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.trim");
        std::string temp;
        std::string out(GetStringArgView(a0, temp));
        TrimClassic(out, true, true);
        return inter::NativeToFakeluaStringView(state, out);
    });

    // string.trim_left(s) / string.trim_right(s) — 只去左/右空白
    RegisterNativeFunction(s, "string.trim_left", 1, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.trim_left", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.trim_left");
        std::string temp;
        std::string out(GetStringArgView(a0, temp));
        TrimClassic(out, true, false);
        return inter::NativeToFakeluaStringView(state, out);
    });

    RegisterNativeFunction(s, "string.trim_right", 1, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.trim_right", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.trim_right");
        std::string temp;
        std::string out(GetStringArgView(a0, temp));
        TrimClassic(out, false, true);
        return inter::NativeToFakeluaStringView(state, out);
    });

    // string.split(s, sep) — 按分隔串切开（可多字符），空段保留；sep 不能为空
    RegisterNativeFunction(s, "string.split", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.split", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.split", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.split");
        CheckStringArg(a1, 2, "string.split");
        std::string temp0, temp1;
        std::string input(GetStringArgView(a0, temp0));
        std::string sep(GetStringArgView(a1, temp1));
        if (sep.empty()) {
            ThrowFakeluaException("bad argument #2 to 'string.split' (separator must be non-empty)");
        }
        std::vector<std::string> parts;
        {
            size_t start = 0;
            for (;;) {
                const size_t pos = input.find(sep, start);
                if (pos == std::string::npos) {
                    parts.push_back(input.substr(start));
                    break;
                }
                parts.push_back(input.substr(start, pos - start));
                start = pos + sep.size();
            }
        }
        CVar tbl = table::TableHelper::CreateTable(state);
        for (size_t i = 0; i < parts.size(); ++i) {
            table::TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaStringView(state, parts[i]));
        }
        return tbl;
    });

    // string.join(tbl, sep) — split 的逆操作（Boost.Algorithm join）
    RegisterNativeFunction(s, "string.join", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.join", "table expected");
        if (n < 2) ThrowBadArgument(2, "string.join", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        if (a0.type_ != static_cast<int>(VarType::Table) || !a0.data_.t) {
            ThrowBadArgument(1, "string.join", "table expected");
        }
        CheckStringArg(a1, 2, "string.join");
        std::string temp_sep;
        std::string sep(GetStringArgView(a1, temp_sep));
        int64_t len = table::TableHelper::GetTableLen(a0);
        if (len < 0 || static_cast<uint64_t>(len) > 10000000ULL) {
            ThrowFakeluaException("string.join: too many items");
        }
        std::vector<std::string> parts;
        parts.reserve(len > 0 ? static_cast<size_t>(len) : 0);
        for (int64_t i = 1; i <= len; ++i) {
            CVar item = table::TableHelper::GetTableInt(state, a0, i);
            CheckStringArg(item, 1, "string.join");
            std::string temp;
            parts.emplace_back(GetStringArgView(item, temp));
        }
        std::string joined;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i != 0) joined += sep;
            joined += parts[i];
        }
        return inter::NativeToFakeluaStringView(state, joined);
    });

    // string.starts_with(s, prefix)
    RegisterNativeFunction(s, "string.starts_with", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.starts_with", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.starts_with", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.starts_with");
        CheckStringArg(a1, 2, "string.starts_with");
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view prefix = GetStringArgView(a1, temp1);
        return inter::NativeToFakeluaBool(state, sv.starts_with(prefix));
    });

    // string.ends_with(s, suffix)
    RegisterNativeFunction(s, "string.ends_with", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.ends_with", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.ends_with", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.ends_with");
        CheckStringArg(a1, 2, "string.ends_with");
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view suffix = GetStringArgView(a1, temp1);
        return inter::NativeToFakeluaBool(state, sv.ends_with(suffix));
    });

    // string.contains(s, needle)
    RegisterNativeFunction(s, "string.contains", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.contains", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.contains", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.contains");
        CheckStringArg(a1, 2, "string.contains");
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view needle = GetStringArgView(a1, temp1);
        return inter::NativeToFakeluaBool(state, sv.contains(needle));
    });

    // string.replace(s, from, to) — 字面量全局替换（Boost.Algorithm）
    RegisterNativeFunction(s, "string.replace", 3, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.replace", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.replace", "string expected");
        if (n < 3) ThrowBadArgument(3, "string.replace", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CVar a2 = inter::GetNativeArg(state, args, n, 2);
        CheckStringArg(a0, 1, "string.replace");
        CheckStringArg(a1, 2, "string.replace");
        CheckStringArg(a2, 3, "string.replace");
        std::string temp0, temp1, temp2;
        std::string out(GetStringArgView(a0, temp0));
        std::string from(GetStringArgView(a1, temp1));
        std::string to(GetStringArgView(a2, temp2));
        if (from.empty()) {
            ThrowFakeluaException("bad argument #2 to 'string.replace' (search string must be non-empty)");
        }
        {
            std::string replaced;
            size_t pos = 0;
            for (;;) {
                const size_t found = out.find(from, pos);
                if (found == std::string::npos) {
                    replaced.append(out, pos, std::string::npos);
                    break;
                }
                replaced.append(out, pos, found - pos);
                replaced += to;
                pos = found + from.size();
            }
            out = std::move(replaced);
        }
        return inter::NativeToFakeluaStringView(state, out);
    });

    // string.iequals(a, b) — ASCII 大小写不敏感相等
    RegisterNativeFunction(s, "string.iequals", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.iequals", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.iequals", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.iequals");
        CheckStringArg(a1, 2, "string.iequals");
        std::string temp0, temp1;
        std::string_view a = GetStringArgView(a0, temp0);
        std::string_view b = GetStringArgView(a1, temp1);
        return inter::NativeToFakeluaBool(state, IEqualsSv(a, b));
    });

    // string.icontains(s, needle) — ASCII 大小写不敏感包含
    RegisterNativeFunction(s, "string.icontains", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.icontains", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.icontains", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.icontains");
        CheckStringArg(a1, 2, "string.icontains");
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view needle = GetStringArgView(a1, temp1);
        return inter::NativeToFakeluaBool(state, IContainsSv(sv, needle));
    });

    // string.istarts_with(s, prefix) / string.iends_with(s, suffix) — ASCII 大小写不敏感
    RegisterNativeFunction(s, "string.istarts_with", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.istarts_with", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.istarts_with", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.istarts_with");
        CheckStringArg(a1, 2, "string.istarts_with");
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view prefix = GetStringArgView(a1, temp1);
        return inter::NativeToFakeluaBool(state, IStartsWithSv(sv, prefix));
    });

    RegisterNativeFunction(s, "string.iends_with", 2, false, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.iends_with", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.iends_with", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.iends_with");
        CheckStringArg(a1, 2, "string.iends_with");
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view suffix = GetStringArgView(a1, temp1);
        return inter::NativeToFakeluaBool(state, IEndsWithSv(sv, suffix));
    });

    RegisterNativeFunction(s, "string.byte", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.byte", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "string.byte");
        std::string temp;
        std::string_view sv = GetStringArgView(a0, temp);
        int64_t len = static_cast<int64_t>(sv.size());

        // Lua 5.4 str_byte 的 i/j 是 luaL_optinteger：显式 nil 与省略等价（i 默认 1，
        // j 默认 i）。包装函数转发的显式 nil 不能误报 number expected。
        int64_t start_pos = 1;
        if (n >= 2) {
            CVar a1 = inter::GetNativeArg(state, args, n, 1);
            if (a1.type_ != static_cast<int>(VarType::Nil)) {
                // 与 Lua 5.4 对齐：超大 float 报 "number has no integer representation"
                start_pos = CheckIntegerArg(a1, 2, "string.byte");
            }
        }

        int64_t end_pos = start_pos;
        if (n >= 3) {
            CVar a2 = inter::GetNativeArg(state, args, n, 2);
            if (a2.type_ != static_cast<int>(VarType::Nil)) {
                end_pos = CheckIntegerArg(a2, 3, "string.byte");
            }
        }

        start_pos = NormalizePos(start_pos, len);
        end_pos = NormalizePos(end_pos, len);

        if (start_pos < 1 || start_pos > len || end_pos < start_pos) {
            return inter::AllocMultiCVar(state, 0);
        }

        if (end_pos > len) end_pos = len;
        int count = static_cast<int>(end_pos - start_pos + 1);

        if (count == 1) {
            return inter::NativeToFakeluaInt(state, static_cast<unsigned char>(sv[static_cast<size_t>(start_pos - 1)]));
        }

        CVar multi = inter::AllocMultiCVar(state, count);
        for (int i = 0; i < count; ++i) {
            CVar item = inter::NativeToFakeluaInt(state, static_cast<unsigned char>(sv[static_cast<size_t>(start_pos - 1 + i)]));
            inter::SetMultiCVarElement(multi, i, item);
        }
        return multi;
    });

    RegisterNativeFunction(s, "string.char", 0, true, [](State *state, CVar *args, int n) -> CVar {
        // 单参数热路径：直接写 1 字节 VarString，跳过 std::string 中转
        if (n == 1) {
            CVar arg0 = inter::GetNativeArg(state, args, n, 0);
            if (arg0.type_ == static_cast<int>(VarType::Int) || arg0.type_ == static_cast<int>(VarType::Float)) {
                if (arg0.type_ == static_cast<int>(VarType::Float)) {
                    int64_t iv = 0;
                    if (!DoubleFitsInt64(arg0.data_.f, &iv)) {
                        ThrowFakeluaException("bad argument to 'string.char' (number has no integer representation)");
                    }
                }
                int64_t c = inter::CVarToInteger(arg0, -1);
                if (c < 0 || c > 255) {
                    ThrowFakeluaException("bad argument to 'string.char' (value out of range)");
                }
                VarString *vs = VarString::AllocTempRaw(state, 1);
                vs->MutableData()[0] = static_cast<char>(c);
                CVar ret{static_cast<int>(VarType::String)};
                ret.data_.s = vs;
                return ret;
            }
            ThrowFakeluaException("bad argument to 'string.char' (number expected)");
        }
        std::string res;
        res.reserve(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            CVar arg_i = inter::GetNativeArg(state, args, n, i);
            // 标准 Lua：string.char 要求 number 参数，Bool/Table/String/Nil 不合法
            if (arg_i.type_ != static_cast<int>(VarType::Int) && arg_i.type_ != static_cast<int>(VarType::Float)) {
                ThrowFakeluaException("bad argument to 'string.char' (number expected)");
            }
            if (arg_i.type_ == static_cast<int>(VarType::Float)) {
                int64_t iv = 0;
                if (!DoubleFitsInt64(arg_i.data_.f, &iv)) {
                    ThrowFakeluaException("bad argument to 'string.char' (number has no integer representation)");
                }
            }
            int64_t c = inter::CVarToInteger(arg_i, -1);
            if (c < 0 || c > 255) {
                ThrowFakeluaException("bad argument to 'string.char' (value out of range)");
            }
            res.push_back(static_cast<char>(c));
        }
        return inter::NativeToFakeluaStringView(state, res);
    });

    RegisterNativeFunction(s, "string.format", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.format", "string expected");
        CVar fmt_var = inter::GetNativeArg(state, args, n, 0);
        // nil / bool / table 不是格式串。数字仍允许：luaL_checklstring 会转成字符串。
        CheckStringArg(fmt_var, 1, "format");
        std::string temp_fmt;
        std::string_view fmt = GetStringArgView(fmt_var, temp_fmt);

        // 热路径：string.format("%d", int) —— bench 与常见用法，跳过通用解析器。
        // 与通用路径同一套 luaL_checkinteger 规则：float 必须能精确表示为整数。
        if (fmt == "%d" && n >= 2) {
            CVar a1 = inter::GetNativeArg(state, args, n, 1);
            if (a1.type_ == static_cast<int>(VarType::Int) || a1.type_ == static_cast<int>(VarType::Float) || a1.type_ == static_cast<int>(VarType::String) ||
                a1.type_ == static_cast<int>(VarType::StringId)) {
                int64_t ival = CheckIntegerArg(a1, 2, "format");
                char buf[32];
                int len = snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(ival));
                if (len < 0) len = 0;
                return inter::NativeToFakeluaStringView(state, std::string_view(buf, static_cast<size_t>(len)));
            }
            if (a1.type_ == static_cast<int>(VarType::Bool) || a1.type_ == static_cast<int>(VarType::Table) || a1.type_ == static_cast<int>(VarType::Nil)) {
                ThrowFakeluaException("bad argument to 'format' (number expected)");
            }
        }

        std::string res;
        res.reserve(fmt.size() + 32);

        int arg_idx = 1;
        size_t i = 0;
        size_t len = fmt.size();

        while (i < len) {
            if (fmt[i] != '%') {
                res.push_back(fmt[i++]);
                continue;
            }

            i++;
            if (i >= len) {
                // Lua：孤立的 % 是非法转换（invalid conversion '%'）
                ThrowFakeluaException("invalid conversion '%' to 'format'");
            }

            if (fmt[i] == '%') {
                res.push_back('%');
                i++;
                continue;
            }

            size_t spec_start = i - 1;
            while (i < len && (std::isdigit(static_cast<unsigned char>(fmt[i])) || fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '.' || fmt[i] == '0')) {
                i++;
            }

            if (i >= len) {
                // 修饰符后缺转换符，如 "%1"：Lua 把串尾当转换符，报非法转换
                ThrowFakeluaException(std::format("invalid conversion '{}' to 'format'", fmt.substr(spec_start)));
            }

            char spec = fmt[i++];
            std::string spec_str(fmt.substr(spec_start, i - spec_start));
            CheckFormatItemSize(spec_str);

            if (arg_idx >= n) {
                ThrowBadArgument(arg_idx + 1, "format", "no value");
            }
            const int curr_arg_num = arg_idx + 1;
            CVar curr_arg = inter::GetNativeArg(state, args, n, arg_idx++);

            if (spec == 'q') {
                if (spec_str != "%q") {
                    ThrowFakeluaException("specifier '%q' cannot have modifiers");
                }
                if (curr_arg.type_ == static_cast<int>(VarType::Nil)) {
                    res.append("nil");
                } else if (curr_arg.type_ == static_cast<int>(VarType::Bool)) {
                    res.append(curr_arg.data_.b ? "true" : "false");
                } else if (curr_arg.type_ == static_cast<int>(VarType::Int)) {
                    res.append(std::to_string(curr_arg.data_.i));
                } else if (curr_arg.type_ == static_cast<int>(VarType::Float)) {
                    if (std::isnan(curr_arg.data_.f)) {
                        res.append("(0/0)");
                    } else if (std::isinf(curr_arg.data_.f)) {
                        res.append(std::signbit(curr_arg.data_.f) ? "-1e9999" : "1e9999");
                    } else {
                        char buf[64];
                        const int written = std::snprintf(buf, sizeof(buf), "%a", curr_arg.data_.f);
                        if (written > 0) res.append(buf, static_cast<size_t>(written));
                    }
                } else if (curr_arg.type_ == static_cast<int>(VarType::String) || curr_arg.type_ == static_cast<int>(VarType::StringId)) {
                    std::string_view sval = KeyToStringView(curr_arg);
                    res.push_back('"');
                    for (size_t qi = 0; qi < sval.size(); ++qi) {
                        const unsigned char c = static_cast<unsigned char>(sval[qi]);
                        if (c == '"' || c == '\\' || c == '\n') {
                            res.push_back('\\');
                            res.push_back(static_cast<char>(c));
                        } else if (std::iscntrl(c)) {
                            char escaped[5];
                            const bool next_is_digit = qi + 1 < sval.size() && std::isdigit(static_cast<unsigned char>(sval[qi + 1]));
                            const int written = std::snprintf(escaped, sizeof(escaped), next_is_digit ? "\\%03u" : "\\%u", static_cast<unsigned>(c));
                            res.append(escaped, static_cast<size_t>(written));
                        } else {
                            res.push_back(static_cast<char>(c));
                        }
                    }
                    res.push_back('"');
                } else {
                    ThrowFakeluaException("bad argument to 'format' (value has no literal form)");
                }
            } else if (spec == 's') {
                // Lua 5.4：%s 等价于对参数调 tostring（luaL_tolstring）：
                // string/number/bool/nil 都合法；table 没有 __tostring 元方法才报错
                if (curr_arg.type_ == static_cast<int>(VarType::Table)) {
                    ThrowFakeluaException("bad argument to 'format' (string expected)");
                }
                std::string sval;
                if (curr_arg.type_ == static_cast<int>(VarType::String) || curr_arg.type_ == static_cast<int>(VarType::StringId)) {
                    sval = std::string(KeyToStringView(curr_arg));
                } else {
                    sval = AsVar(curr_arg).ToString(/*has_quote=*/false, /*has_postfix=*/false);
                }
                if (spec_str == "%s") {
                    res.append(sval);
                } else {
                    if (sval.find('\0') != std::string::npos) {
                        ThrowBadArgument(curr_arg_num, "format", "string contains zeros");
                    }
                    int needed = snprintf(nullptr, 0, spec_str.c_str(), sval.c_str());
                    if (needed > 0) {
                        std::vector<char> buf(static_cast<size_t>(needed) + 1);
                        snprintf(buf.data(), buf.size(), spec_str.c_str(), sval.c_str());
                        res.append(buf.data());
                    }
                }
            } else if (spec == 'd' || spec == 'i') {
                // Lua 5.4 luaL_checkinteger：float 必须有精确整数表示
                // （3.9 / 1e20 / inf 报 "number has no integer representation"）
                int64_t ival = CheckIntegerArg(curr_arg, curr_arg_num, "format");
                std::string llspec = spec_str;
                llspec.insert(llspec.size() - 1, "ll");
                int needed = snprintf(nullptr, 0, llspec.c_str(), static_cast<long long>(ival));
                if (needed > 0) {
                    std::vector<char> buf(static_cast<size_t>(needed) + 1);
                    snprintf(buf.data(), buf.size(), llspec.c_str(), static_cast<long long>(ival));
                    res.append(buf.data());
                }
            } else if (spec == 'u' || spec == 'x' || spec == 'X' || spec == 'o') {
                // 同 %d：无符号格式同样要求精确整数表示（Lua 共用 intcase）
                uint64_t uval = static_cast<uint64_t>(CheckIntegerArg(curr_arg, curr_arg_num, "format"));
                std::string llspec = spec_str;
                llspec.insert(llspec.size() - 1, "ll");
                int needed = snprintf(nullptr, 0, llspec.c_str(), static_cast<unsigned long long>(uval));
                if (needed > 0) {
                    std::vector<char> buf(static_cast<size_t>(needed) + 1);
                    snprintf(buf.data(), buf.size(), llspec.c_str(), static_cast<unsigned long long>(uval));
                    res.append(buf.data());
                }
            } else if (spec == 'f' || spec == 'e' || spec == 'E' || spec == 'g' || spec == 'G') {
                // 标准 Lua 5.3：浮点格式接受 number 或 numeric string
                if (curr_arg.type_ == static_cast<int>(VarType::Bool) || curr_arg.type_ == static_cast<int>(VarType::Table) || curr_arg.type_ == static_cast<int>(VarType::Nil)) {
                    ThrowFakeluaException("bad argument to 'format' (number expected)");
                }
                double fval = inter::CVarToNumber(curr_arg, 0.0);
                int needed = snprintf(nullptr, 0, spec_str.c_str(), fval);
                if (needed > 0) {
                    std::vector<char> buf(static_cast<size_t>(needed) + 1);
                    snprintf(buf.data(), buf.size(), spec_str.c_str(), fval);
                    res.append(buf.data());
                }
            } else if (spec == 'c') {
                // Lua 5.4 %c 同样走 luaL_checkinteger：float 必须有精确整数表示
                int64_t cval = CheckIntegerArg(curr_arg, curr_arg_num, "format");
                res.push_back(static_cast<char>(cval));
            } else if (spec == 'p') {
                // fakelua 扩展：%p 接受 number 或 nil（输出指针地址），Bool/Table/String 不合法
                if (curr_arg.type_ == static_cast<int>(VarType::Bool) || curr_arg.type_ == static_cast<int>(VarType::Table)) {
                    ThrowFakeluaException("bad argument to 'format' (number expected)");
                }
                // 指针地址：格式化为 0x 前缀的十六进制（始终输出 0x...，即使值为 0）
                // 使用 uintptr_t 保证 64 位指针不截断（Windows 上 unsigned long 仅 32 位）
                if (curr_arg.type_ == static_cast<int>(VarType::Int)) {
                    char buf[64];
                    auto val = static_cast<uintptr_t>(curr_arg.data_.i);
                    if (val == 0) {
                        res.append("0x0");
                    } else {
                        std::snprintf(buf, sizeof(buf), "0x%" PRIxPTR, val);
                        res.append(buf);
                    }
                } else if (curr_arg.type_ == static_cast<int>(VarType::Float)) {
                    char buf[64];
                    int64_t iv = 0;
                    if (DoubleFitsInt64(curr_arg.data_.f, &iv)) {
                        // 整数值的浮点（如 2.0）允许转为指针地址输出
                        uintptr_t val = static_cast<uintptr_t>(iv);
                        if (val == 0) {
                            res.append("0x0");
                        } else {
                            std::snprintf(buf, sizeof(buf), "0x%" PRIxPTR, val);
                            res.append(buf);
                        }
                    } else {
                        // 非整数浮点（如 1.5、2^63、NaN、Inf）不能作为指针地址，报错
                        ThrowFakeluaException("bad argument to 'format' (number has no integer representation)");
                    }
                } else {
                    // 非数值类型（nil 等）：输出 CVar 自身地址
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "0x%" PRIxPTR, reinterpret_cast<uintptr_t>(&curr_arg));
                    res.append(buf);
                }
            } else {
                // Lua：未识别的转换符（含 %n、%z、%*）一律报错，绝不原样输出
                ThrowFakeluaException(std::format("invalid conversion '{}' to 'format'", spec_str));
            }
        }
        return inter::NativeToFakeluaStringView(state, res);
    });

    // string.find(s, pattern [, init [, plain]])
    // 在 s 中查找 Lua 模式 pattern，返回起始位置与结束位置（1-based）。
    // 若 pattern 含捕获，则后续返回值依次为各捕获。
    // 若 plain 为 true，则退化为纯子串查找（忽略模式元字符）。
    // 找不到时返回 nil。
    RegisterNativeFunction(s, "string.find", 2, true, [](State *state, CVar *args, int n) -> CVar {
        // s 与 pattern 都必填：实参缺失报 bad argument（与显式 nil 区分）。
        if (n < 1) ThrowBadArgument(1, "string.find", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.find", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.find");
        CheckStringArg(a1, 2, "string.find");
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view pat_view = GetStringArgView(a1, temp1);
        int64_t len = static_cast<int64_t>(sv.size());

        int64_t init_pos = 1;
        if (n >= 3) {
            CVar a2 = inter::GetNativeArg(state, args, n, 2);
            // Lua 5.4：init 是 luaL_optinteger，显式 nil 与省略等价，默认 1。
            if (a2.type_ != static_cast<int>(VarType::Nil)) {
                init_pos = CheckIntegerArg(a2, 3, "string.find");
            }
        }
        init_pos = NormalizePos(init_pos, len);
        if (init_pos < 1) init_pos = 1;
        if (init_pos > len + 1) {
            return inter::NativeToFakeluaNil(state);
        }

        bool plain = false;
        if (n >= 4) {
            CVar a3 = inter::GetNativeArg(state, args, n, 3);
            // Lua 5.4：plain 按真假值判定（仅 nil / false 为假；数字 1、0、非空串皆为真）。
            plain = inter::CVarToBool(a3, false);
        }

        // PUC-Rio nospecials：pattern 不含 SPECIALS "^$*+?.([%-"（不含 ')'）时走纯串查找。
        // 因此 string.find("abc10)def", "10)") 返回 4,6，而不是 invalid pattern capture。
        if (!plain && pat_view.find_first_of("^$*+?.([%-") == std::string_view::npos) {
            plain = true;
        }

        if (plain) {
            // 纯子串查找：对剩余主体做零拷贝 string_view::find。
            const std::string_view sub = sv.substr(static_cast<size_t>(init_pos - 1));
            const size_t pos = sub.find(pat_view);
            if (pos == std::string_view::npos) return inter::NativeToFakeluaNil(state);
            int64_t start = init_pos + static_cast<int64_t>(pos);
            int64_t end = start + static_cast<int64_t>(pat_view.size()) - 1;
            CVar multi = inter::AllocMultiCVar(state, 2);
            inter::SetMultiCVarElement(multi, 0, inter::NativeToFakeluaInt(state, start));
            inter::SetMultiCVarElement(multi, 1, inter::NativeToFakeluaInt(state, end));
            return multi;
        }

        // Lua 模式匹配：在原串上从 init_pos-1 起扫描（位置 1-based 由 BuildFindResult 处理）。
        // 非法模式直接抛错（与 Lua 的 malformed pattern 一致）。
        lua_pattern::MatchResult m;
        if (!lua_pattern::Search(sv.data(), static_cast<size_t>(len), pat_view.data(), pat_view.size(), static_cast<size_t>(init_pos - 1), m)) {
            return inter::NativeToFakeluaNil(state);
        }
        return BuildFindResult(state, sv.data(), m);
    });

    // string.match(s, pattern [, init])
    // 与 find 一样从 init 起搜索，只是不返回位置；前导 '^' 锚定到 init 点。
    // 有捕获返回所有捕获（位置捕获为整数），无捕获返回整个匹配。
    RegisterNativeFunction(s, "string.match", 2, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.match", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.match", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.match");
        CheckStringArg(a1, 2, "string.match");

        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view pat_view = GetStringArgView(a1, temp1);
        int64_t len = static_cast<int64_t>(sv.size());

        int64_t init_pos = 1;
        if (n >= 3) {
            CVar a2 = inter::GetNativeArg(state, args, n, 2);
            // Lua 5.4：init 是 luaL_optinteger，显式 nil 与省略等价，默认 1。
            if (a2.type_ != static_cast<int>(VarType::Nil)) {
                init_pos = CheckIntegerArg(a2, 3, "string.match");
            }
        }
        init_pos = NormalizePos(init_pos, len);
        if (init_pos < 1) init_pos = 1;
        if (init_pos > len + 1) {
            return inter::NativeToFakeluaNil(state);
        }

        lua_pattern::MatchResult m;
        // Search 内部会处理前导 '^' 的锚定；无 '^' 时从 init 起逐位搜索。
        if (!lua_pattern::Search(sv.data(), static_cast<size_t>(len), pat_view.data(), pat_view.size(), static_cast<size_t>(init_pos - 1), m)) {
            return inter::NativeToFakeluaNil(state);
        }
        if (m.level > 0) {
            CheckCapturesFinished(m);
            CVar multi = inter::AllocMultiCVar(state, m.level);
            for (int i = 0; i < m.level; ++i) {
                inter::SetMultiCVarElement(multi, i, CaptureToCVar(state, sv.data(), m, i));
            }
            return multi;
        }
        return inter::NativeToFakeluaStringView(state, std::string_view(m.begin, static_cast<size_t>(m.end - m.begin)));
    });

    // string.gmatch(s, pattern [, init])
    // 返回一个迭代器闭包；每次调用返回下一个匹配（有捕获时返回捕获值）。
    // 模式惰性解析，非法模式在首次迭代时抛错（与 Lua 一致）。
    // Lua 5.4：可选第 3 参 init 是起始位置（1-based，默认 1；显式 nil 与省略等价）。
    RegisterNativeFunction(s, "string.gmatch", 2, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.gmatch", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.gmatch", "string expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.gmatch");
        CheckStringArg(a1, 2, "string.gmatch");
        std::string temp0, temp1;
        std::string text(GetStringArgView(a0, temp0));
        std::string pattern(GetStringArgView(a1, temp1));
        const int64_t len = static_cast<int64_t>(text.size());

        int64_t init_pos = 1;
        if (n >= 3) {
            CVar a2 = inter::GetNativeArg(state, args, n, 2);
            if (a2.type_ != static_cast<int>(VarType::Nil)) {
                init_pos = CheckIntegerArg(a2, 3, "string.gmatch");
            }
        }
        init_pos = NormalizePos(init_pos, len);
        if (init_pos < 1) init_pos = 1;

        // 模式语法惰性校验（与 Lua 一致：迭代时才解析），这里只持有副本。
        // arena 分配迭代器状态（text/pattern 自有副本）。
        auto &alloc = state->GetValueAllocator();
        GMatchState *gs = alloc.New<GMatchState>();
        gs->text = std::move(text);
        gs->pattern = std::move(pattern);
        if (init_pos > len + 1) {
            gs->pos = static_cast<size_t>(len) + 1;
        } else {
            gs->pos = static_cast<size_t>(init_pos - 1);
        }

        // 使用共享辅助函数创建迭代器闭包
        return MakeIteratorClosure(state, reinterpret_cast<void *>(GMatchIterator), gs);
    });

    // string.gsub(s, pattern, repl [, n])
    // Lua 模式替换。repl 为 string（%0-%9/%% 引用捕获）/ function（收到捕获或整个
    // 匹配；返回 nil/false 保留原文）/ table（以首个捕获或整个匹配为键查询，nil/false
    // 保留原文）。前导 '^' 表示只在起点尝试一次。
    RegisterNativeFunction(s, "string.gsub", 3, true, [](State *state, CVar *args, int n) -> CVar {
        // s / pattern / repl 三个都必填
        if (n < 1) ThrowBadArgument(1, "string.gsub", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.gsub", "string expected");
        if (n < 3) ThrowBadArgument(3, "string.gsub", "string/function/table expected");
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "string.gsub");
        CheckStringArg(a1, 2, "string.gsub");

        CVar repl_var = inter::GetNativeArg(state, args, n, 2);
        std::string temp0, temp1;
        std::string_view sv = GetStringArgView(a0, temp0);
        std::string_view pat_view = GetStringArgView(a1, temp1);
        const size_t slen = sv.size();

        // Lua 5.4：第四参缺省/nil 时默认 srcl+1（即不限次数）；显式传入的值
        // 原样使用，负数或 0 意味着一次都不替换（while (n < max_s)）。
        int64_t max_replace = static_cast<int64_t>(slen) + 1;
        if (n >= 4) {
            CVar a3 = inter::GetNativeArg(state, args, n, 3);
            if (a3.type_ != static_cast<int>(VarType::Nil)) {
                max_replace = CheckIntegerArg(a3, 4, "string.gsub");
            }
        }

        // 标准 Lua：gsub 的第 3 参数必须是 string/number/function/table
        const bool repl_is_table = (repl_var.type_ == static_cast<int>(VarType::Table) && repl_var.data_.t);
        const bool repl_is_closure = (repl_var.type_ == static_cast<int>(VarType::Closure) && repl_var.data_.cl);
        std::string repl_num_tmp;
        if (!repl_is_table && !repl_is_closure) {
            if (repl_var.type_ == static_cast<int>(VarType::Bool)) {
                ThrowFakeluaException("bad argument #3 to 'string.gsub' (string/function/table expected, got boolean)");
            }
            if (repl_var.type_ != static_cast<int>(VarType::String) && repl_var.type_ != static_cast<int>(VarType::StringId) && repl_var.type_ != static_cast<int>(VarType::Int) &&
                repl_var.type_ != static_cast<int>(VarType::Float)) {
                ThrowFakeluaException("bad argument #3 to 'string.gsub' (string/function/table expected)");
            }
        }
        const std::string repl_str = (repl_is_table || repl_is_closure) ? std::string() : std::string(GetStringArgView(repl_var, repl_num_tmp));

        const bool anchored = !pat_view.empty() && pat_view[0] == '^';
        const char *eff_pat = pat_view.data() + (anchored ? 1 : 0);
        const size_t eff_len = pat_view.size() - (anchored ? 1 : 0);

        std::string result;
        result.reserve(slen);
        size_t copied = 0;                                   // 已拷进 result 的原文位置
        size_t src = 0;                                      // 下一次搜索起点
        size_t prev_end = std::numeric_limits<size_t>::max();// 上一次产出匹配的尾后位置
        int64_t count = 0;

        while (count < max_replace && src <= slen) {
            // 从 src 起查找；与 gmatch 相同的零宽规则：起点处的零宽匹配若紧跟上
            // 一次产出匹配的尾后位置，则跳过该位继续找（避免相邻空匹配）。
            // 无锚定时复用 Search 的字面量 / 字符类前置快扫。eff_pat 已剥掉锚定 '^'，
            // 余下的 '^' 是字面量，故 leading_caret_is_anchor=false。
            lua_pattern::MatchResult m;
            bool found = false;
            if (anchored) {
                if (lua_pattern::MatchAt(sv.data(), slen, eff_pat, eff_len, src, m, /*leading_caret_is_anchor=*/false)) {
                    const size_t mst = static_cast<size_t>(m.begin - sv.data());
                    const size_t men = static_cast<size_t>(m.end - sv.data());
                    if (!(men == mst && mst == prev_end)) {
                        found = true;
                    }
                }
            } else {
                size_t trial = src;
                while (trial <= slen) {
                    if (!lua_pattern::Search(sv.data(), slen, eff_pat, eff_len, trial, m, /*leading_caret_is_anchor=*/false)) {
                        break;
                    }
                    const size_t mst = static_cast<size_t>(m.begin - sv.data());
                    const size_t men = static_cast<size_t>(m.end - sv.data());
                    if (men == mst && mst == prev_end) {
                        trial = mst + 1;
                        continue;
                    }
                    found = true;
                    break;
                }
            }
            if (!found) break;
            CheckCapturesFinished(m);
            const size_t st = static_cast<size_t>(m.begin - sv.data());
            const size_t en = static_cast<size_t>(m.end - sv.data());
            src = st;

            result.append(sv.data() + copied, st - copied);

            const std::string_view whole(m.begin, en - st);
            std::string replacement;
            bool keep_original = false;

            const auto apply_repl_value = [&](CVar rv) {
                while (rv.type_ == static_cast<int>(VarType::Multi)) {
                    VarMulti *mm = rv.data_.m;
                    rv = (mm && mm->GetCount() > 0) ? mm->GetVars()[0] : CVar{static_cast<int>(VarType::Nil)};
                }
                if (rv.type_ == static_cast<int>(VarType::Nil) || (rv.type_ == static_cast<int>(VarType::Bool) && !rv.data_.b)) {
                    keep_original = true;
                } else if (rv.type_ == static_cast<int>(VarType::String) || rv.type_ == static_cast<int>(VarType::StringId)) {
                    replacement = std::string(KeyToStringView(rv));
                } else if (rv.type_ == static_cast<int>(VarType::Int) || rv.type_ == static_cast<int>(VarType::Float)) {
                    replacement = AsVar(rv).ToString(/*has_quote=*/false, /*has_postfix=*/false);
                } else if (rv.type_ == static_cast<int>(VarType::Bool)) {
                    ThrowFakeluaException("invalid replacement value (a boolean)");
                } else if (rv.type_ == static_cast<int>(VarType::Table)) {
                    ThrowFakeluaException("invalid replacement value (a table)");
                } else {
                    ThrowFakeluaException("invalid replacement value (a function)");
                }
            };

            if (repl_is_closure) {
                VarClosure *cl = repl_var.data_.cl;
                const int call_arg_count = (m.level > 0) ? m.level : 1;
                if (call_arg_count > static_cast<int>(kMaxFunctionInputParams)) {
                    ThrowFakeluaException(std::format("string.gsub: too many capture arguments ({}), max is {}", call_arg_count, kMaxFunctionInputParams));
                }
                std::vector<CVar> call_args(static_cast<size_t>(call_arg_count));
                if (m.level > 0) {
                    for (int i = 0; i < call_arg_count; ++i) {
                        call_args[static_cast<size_t>(i)] = CaptureToCVar(state, sv.data(), m, i);
                    }
                } else {
                    call_args[0] = inter::NativeToFakeluaStringView(state, whole);
                }
                // 在发起 gsub 的引擎里同步调用替换函数（与 pool:with 同理）。
                CVar fn_res = (cl->func_ptr != nullptr) ? inter::DispatchCallClosure(state, cl, call_args.data(), call_arg_count, state->CurrentJit())
                                                        : FlEvalLoadClosure(state, cl, call_arg_count, call_args.data());
                apply_repl_value(fn_res);
            } else if (repl_is_table) {
                CVar val;
                if (m.level > 0) {
                    const auto &cap0 = m.caps[0];
                    if (cap0.len == lua_pattern::kCapPosition) {
                        val = table::TableHelper::GetTableInt(state, repl_var, static_cast<int64_t>(cap0.init - sv.data()) + 1);
                    } else {
                        CVar k_var = inter::NativeToFakeluaStringView(state, std::string_view(cap0.init, static_cast<size_t>(cap0.len)));
                        val = table::TableHelper::GetTable(state, repl_var, k_var);
                    }
                } else {
                    CVar k_var = inter::NativeToFakeluaStringView(state, whole);
                    val = table::TableHelper::GetTable(state, repl_var, k_var);
                }
                apply_repl_value(val);
            } else {
                // 字符串替换：%0=整个匹配，%1-%9=捕获，%%=百分号，其余 %x 报错。
                for (size_t i = 0; i < repl_str.size(); ++i) {
                    if (repl_str[i] != '%') {
                        replacement.push_back(repl_str[i]);
                        continue;
                    }
                    if (i + 1 >= repl_str.size()) {
                        ThrowFakeluaException("invalid use of '%' in replacement string");
                    }
                    const char next = repl_str[++i];
                    if (next == '%') {
                        replacement.push_back('%');
                    } else if (next == '0') {
                        replacement.append(whole.data(), whole.size());
                    } else if (next >= '1' && next <= '9') {
                        const int idx = next - '1';
                        // Lua 5.4：无捕获时 %1 与 %0 相同，返回整个匹配；%2 及以上仍报错。
                        if (idx >= m.level) {
                            if (idx == 0 && m.level == 0) {
                                replacement.append(whole.data(), whole.size());
                            } else {
                                ThrowFakeluaException(std::format("invalid capture index %{}", idx + 1));
                            }
                        } else {
                            replacement.append(CaptureToLuaString(sv.data(), m, idx));
                        }
                    } else {
                        ThrowFakeluaException(std::format("invalid use of '%{}' in a replacement string", next));
                    }
                }
            }

            if (keep_original) {
                result.append(whole.data(), whole.size());
            } else {
                result += replacement;
            }
            ++count;
            prev_end = en;

            if (en == st) {
                // 零宽匹配：保留当前字节（若有），下一轮从后一位置继续，避免死循环。
                if (st < slen) {
                    result.push_back(sv[st]);
                    copied = st + 1;
                } else {
                    copied = en;
                }
                src = en + 1;
            } else {
                copied = en;
                src = en;
            }
            if (anchored) break;
        }
        result.append(sv.data() + copied, slen - copied);

        CVar multi = inter::AllocMultiCVar(state, 2);
        inter::SetMultiCVarElement(multi, 0, inter::NativeToFakeluaStringView(state, result));
        inter::SetMultiCVarElement(multi, 1, inter::NativeToFakeluaInt(state, count));
        return multi;
    });

    RegisterNativeFunction(s, "string.dump", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.dump", "function expected");
        CVar fn_var = inter::GetNativeArg(state, args, n, 0);
        if (fn_var.type_ != static_cast<int>(VarType::Closure) || !fn_var.data_.cl) {
            ThrowFakeluaException("bad argument #1 to 'string.dump' (function expected)");
        }
        VarClosure *cl = fn_var.data_.cl;
        std::string code;
        if (IsSourceLoadClosure(cl)) {
            code = cl->code_str;
        }
        std::string payload = "\x1bLua";
        payload.push_back(static_cast<char>(cl->upvalue_count));
        payload.push_back(static_cast<char>(cl->expected_arg_count));
        payload.push_back(cl->is_vararg ? 1 : 0);

        for (int i = 0; i < cl->upvalue_count; ++i) {
            if (cl->upvalues[i]) {
                CVar uv = *cl->upvalues[i];
                payload.push_back(static_cast<char>(uv.type_));
                if (uv.type_ == static_cast<int>(VarType::Int)) {
                    int64_t v = uv.data_.i;
                    payload.append(reinterpret_cast<const char *>(&v), sizeof(v));
                } else if (uv.type_ == static_cast<int>(VarType::Float)) {
                    double v = uv.data_.f;
                    payload.append(reinterpret_cast<const char *>(&v), sizeof(v));
                } else if (uv.type_ == static_cast<int>(VarType::Bool)) {
                    payload.push_back(uv.data_.b ? 1 : 0);
                } else if (uv.type_ == static_cast<int>(VarType::String) || uv.type_ == static_cast<int>(VarType::StringId)) {
                    std::string temp;
                    std::string_view sv = GetStringArgView(uv, temp);
                    uint32_t len = static_cast<uint32_t>(sv.size());
                    payload.append(reinterpret_cast<const char *>(&len), sizeof(len));
                    payload.append(sv.data(), sv.size());
                } else if (uv.type_ != static_cast<int>(VarType::Nil)) {
                    ThrowFakeluaException("string.dump: cannot dump upvalue of type " + VarTypeToString(static_cast<VarType>(uv.type_)));
                }
            } else {
                payload.push_back(static_cast<char>(VarType::Nil));
            }
        }

        payload += code;
        return inter::NativeToFakeluaStringView(state, payload);
    });

    auto load_impl = [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "load", "string expected");
        CVar code_var = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(code_var, 1, "load");
        if (code_var.type_ != static_cast<int>(VarType::String) && code_var.type_ != static_cast<int>(VarType::StringId) && code_var.type_ != static_cast<int>(VarType::Int) &&
            code_var.type_ != static_cast<int>(VarType::Float)) {
            return inter::NativeToFakeluaNil(state);
        }
        std::string temp;
        std::string_view sv = GetStringArgView(code_var, temp);
        if (sv.empty()) return inter::NativeToFakeluaNil(state);

        int upval_cnt = 0;
        int exp_arg_cnt = 0;
        bool is_varg = true;
        std::string code;
        std::vector<CVar> saved_upvalues;

        if (sv.size() >= 4 && sv.substr(0, 4) == "\x1bLua") {
            size_t idx = 4;
            if (idx + 3 <= sv.size()) {
                upval_cnt = static_cast<unsigned char>(sv[idx++]);
                exp_arg_cnt = static_cast<unsigned char>(sv[idx++]);
                is_varg = (sv[idx++] != 0);

                for (int i = 0; i < upval_cnt && idx < sv.size(); ++i) {
                    int type = static_cast<unsigned char>(sv[idx++]);
                    CVar uv{};
                    uv.type_ = type;
                    if (type == static_cast<int>(VarType::Int) && idx + sizeof(int64_t) <= sv.size()) {
                        std::memcpy(&uv.data_.i, sv.data() + idx, sizeof(int64_t));
                        idx += sizeof(int64_t);
                    } else if (type == static_cast<int>(VarType::Float) && idx + sizeof(double) <= sv.size()) {
                        std::memcpy(&uv.data_.f, sv.data() + idx, sizeof(double));
                        idx += sizeof(double);
                    } else if (type == static_cast<int>(VarType::Bool) && idx < sv.size()) {
                        uv.data_.b = (sv[idx++] != 0);
                    } else if ((type == static_cast<int>(VarType::String) || type == static_cast<int>(VarType::StringId)) && idx + sizeof(uint32_t) <= sv.size()) {
                        uint32_t len = 0;
                        std::memcpy(&len, sv.data() + idx, sizeof(len));
                        idx += sizeof(uint32_t);
                        if (len > sv.size() - idx) {
                            uv.type_ = static_cast<int>(VarType::Nil);
                        } else {
                            uv.type_ = static_cast<int>(VarType::StringId);
                            uv.data_.i = state->GetConstString().Alloc(std::string_view(sv.data() + idx, len));
                            idx += len;
                        }
                    } else if (type != static_cast<int>(VarType::Nil)) {
                        uv.type_ = static_cast<int>(VarType::Nil);
                    }
                    saved_upvalues.push_back(uv);
                }
            }
            code = std::string(sv.substr(idx));
        } else {
            code = std::string(sv);
        }

        try {
            std::string wrapper_code;
            if (!code.empty()) {
                if (code.find("function") == std::string::npos && code.find("return") == std::string::npos) {
                    wrapper_code = "return " + code;
                } else {
                    wrapper_code = code;
                }
            }

            // load() 返回的闭包可能被脚本保存在模块/全局状态中跨 Call() 调用，分配在 const_heap 避免 Reset() 悬空。
            auto &alloc = state->GetHeap().GetAllocator(true);
            char *saved_code = nullptr;
            if (!wrapper_code.empty()) {
                saved_code = static_cast<char *>(alloc.Alloc(wrapper_code.size() + 1));
                std::memcpy(saved_code, wrapper_code.c_str(), wrapper_code.size() + 1);
            } else {
                saved_code = static_cast<char *>(alloc.Alloc(1));
                saved_code[0] = '\0';
            }

            VarClosure *cl = static_cast<VarClosure *>(alloc.Alloc(sizeof(VarClosure) + static_cast<size_t>(upval_cnt) * sizeof(CVar *)));
            cl->func_ptr = nullptr;
            cl->upvalue_count = upval_cnt;
            cl->expected_arg_count = exp_arg_cnt;
            cl->is_vararg = is_varg;
            cl->code_str = saved_code;

            for (int i = 0; i < upval_cnt; ++i) {
                CVar *u = static_cast<CVar *>(alloc.Alloc(sizeof(CVar)));
                *u = (i < static_cast<int>(saved_upvalues.size())) ? saved_upvalues[i] : CVar{static_cast<int>(VarType::Nil)};
                cl->upvalues[i] = u;
            }

            CVar res{};
            res.type_ = static_cast<int>(VarType::Closure);
            res.data_.cl = cl;
            return res;
        } catch (...) {
            return inter::NativeToFakeluaNil(state);
        }
    };

    RegisterNativeFunction(s, "load", 1, true, load_impl);
    RegisterNativeFunction(s, "loadstring", 1, true, load_impl);

    // loadfile([filename [, mode [, env]]])
    // 从文件加载 Lua 源码并编译。mode/env 参数被忽略（fakelua 无环境概念）。
    // 编译后文件中定义的顶层函数直接注册为全局函数，编译器的 __fakelua_init
    // 会自动执行文件级常量/变量初始化。成功返回 nil，失败返回 nil。
    RegisterNativeFunction(s, "loadfile", 0, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) return inter::NativeToFakeluaNil(state);
        CVar filename_var = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(filename_var, 1, "loadfile");
        std::string temp;
        std::string_view filename_sv = GetStringArgView(filename_var, temp);
        if (filename_sv.empty()) return inter::NativeToFakeluaNil(state);

        utf8_io::ifstream ifs(std::string(filename_sv), std::ios::in | std::ios::binary);
        if (!ifs.is_open()) return inter::NativeToFakeluaNil(state);
        std::string source((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        ifs.close();

        // 仅在当前活跃引擎上编译并执行 __fakelua_init，避免重复触发多遍初始化副作用与无谓的 GCC 编译。
        try {
            CompileConfig config;
            config.debug_mode = false;
            const JITType active_jit = state->CurrentJit();
            for (int j = 0; j < JIT_MAX; ++j) {
                config.disable_jit[j] = (j != static_cast<int>(active_jit));
            }
            CompileFile(state, std::string(filename_sv), config);
        } catch (...) {
            return inter::NativeToFakeluaNil(state);
        }
        return inter::NativeToFakeluaNil(state);
    });

    // dofile([filename])
    // fakelua 中 dofile 等价于 loadfile：加载文件、编译、顶层函数注册为全局，
    // 编译器 __fakelua_init 自动执行文件级初始化。成功返回 nil，失败返回 nil。
    RegisterNativeFunction(s, "dofile", 0, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) return inter::NativeToFakeluaNil(state);
        CVar filename_var = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(filename_var, 1, "dofile");
        std::string temp;
        std::string_view filename_sv = GetStringArgView(filename_var, temp);
        if (filename_sv.empty()) return inter::NativeToFakeluaNil(state);

        utf8_io::ifstream ifs(std::string(filename_sv), std::ios::in | std::ios::binary);
        if (!ifs.is_open()) return inter::NativeToFakeluaNil(state);
        ifs.close();

        try {
            CompileConfig config;
            config.debug_mode = false;
            const JITType active_jit = state->CurrentJit();
            for (int j = 0; j < JIT_MAX; ++j) {
                config.disable_jit[j] = (j != static_cast<int>(active_jit));
            }
            CompileFile(state, std::string(filename_sv), config);
        } catch (...) {
            return inter::NativeToFakeluaNil(state);
        }
        return inter::NativeToFakeluaNil(state);
    });

    // string.pack (Lua 5.3 binary serialization)
    // 注册的签名是 (fmt, ...) 即 arg_count=1, is_vararg=true
    // 调用时：args[0]=fmt, args[1]=Multi(剩余参数)
    RegisterNativeFunction(s, "string.pack", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.pack", "string expected");
        CVar fmt_var = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(fmt_var, 1, "string.pack");
        std::string temp_fmt;
        std::string_view fmt = GetStringArgView(fmt_var, temp_fmt);
        if (fmt.empty()) return inter::NativeToFakeluaStringView(state, "");

        // 收集所有值参数：
        // - vararg 通过 args[1] 的 Multi 传入（FakeluaCallByName 的 vararg 处理）
        // - 或者当 n > 2 时，值直接作为 args[1..n-1] 传入
        std::vector<CVar> values;
        if (n >= 2) {
            CVar vararg = inter::GetNativeArg(state, args, n, 1);
            if (vararg.type_ == static_cast<int>(VarType::Multi)) {
                VarMulti *m = vararg.data_.m;
                if (m) {
                    for (uint32_t j = 0; j < m->GetCount(); ++j) {
                        values.push_back(m->GetVars()[j]);
                    }
                }
            } else {
                // 值直接作为 args[1..n-1] 传入
                for (int i = 1; i < n; ++i) {
                    values.push_back(inter::GetNativeArg(state, args, n, i));
                }
            }
        }

        PackMachine pm;
        std::string result;
        const char *fmt_p = fmt.data();
        const char *fmt_end = fmt.data() + fmt.size();
        size_t val_idx = 0;

        while (fmt_p < fmt_end) {
            char c = *fmt_p;
            if (c == ' ') {
                ++fmt_p;
                continue;
            }
            if (c == '!') {
                ++fmt_p;
                pm.align = ParsePackDecSize(fmt_p, fmt_end, 1, kMaxPackAlign, 0);
                ValidatePackAlignment(pm.align);
                continue;
            }
            if (c == '<') {
                pm.big_endian = false;
                ++fmt_p;
                continue;
            }
            if (c == '>') {
                pm.big_endian = true;
                ++fmt_p;
                continue;
            }
            // '=' only selects native endianness; it does not reset !n.
            if (c == '=') {
                pm.big_endian = PackMachine::NativeIsBig();
                ++fmt_p;
                continue;
            }
            if (c == 'x') {
                ++fmt_p;
                result.push_back('\0');
                continue;
            }
            if (c == 'X') {
                ++fmt_p;
                const size_t next_size = ParsePackAlignOption(fmt_p, fmt_end);
                result.append(PackPadding(result.size(), pm.align, next_size), '\0');
                continue;
            }
            if (c == 'c') {
                ++fmt_p;
                int count = ParsePackDecSize(fmt_p, fmt_end, 1, kMaxPackBlock, 0);
                if (count <= 0) return inter::NativeToFakeluaNil(state);
                if (val_idx >= values.size()) return inter::NativeToFakeluaNil(state);
                CVar val = values[val_idx++];
                CheckStringArg(val, val_idx, "string.pack");
                std::string_view sv = KeyToStringView(val);
                if (sv.size() > static_cast<size_t>(count)) {
                    ThrowFakeluaException("string longer than given size");
                }
                result.append(sv.data(), sv.size());
                if (sv.size() < static_cast<size_t>(count)) {
                    result.append(static_cast<size_t>(count) - sv.size(), '\0');
                }
                continue;
            }

            // 对齐处理
            auto align_up = [&](size_t item_size) { result.append(PackPadding(result.size(), pm.align, item_size), '\0'); };

            if (c == 'i' || c == 'I') {
                bool is_unsigned = (c == 'I');
                ++fmt_p;
                int sz = ParsePackIntegralSize(fmt_p, fmt_end);
                if (val_idx >= values.size()) return inter::NativeToFakeluaNil(state);
                CVar val = values[val_idx++];
                align_up(static_cast<size_t>(sz));
                const int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), static_cast<size_t>(sz), is_unsigned);
                const uint64_t bits = static_cast<uint64_t>(v);
                PackMachine::WriteVal(result, &bits, static_cast<size_t>(sz), pm.big_endian);
                continue;
            }

            if (val_idx >= values.size()) return inter::NativeToFakeluaNil(state);
            CVar val = values[val_idx++];

            switch (c) {
                case 'b': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(signed char), false);
                    result.push_back(static_cast<char>(v));
                    break;
                }
                case 'B': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(unsigned char), true);
                    result.push_back(static_cast<char>(static_cast<unsigned char>(v)));
                    break;
                }
                case 'h': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(short), false);
                    align_up(sizeof(short));
                    int16_t sv = static_cast<int16_t>(v);
                    PackMachine::WriteVal(result, &sv, sizeof(short), pm.big_endian);
                    break;
                }
                case 'H': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(unsigned short), true);
                    align_up(sizeof(unsigned short));
                    uint16_t sv = static_cast<uint16_t>(v);
                    PackMachine::WriteVal(result, &sv, sizeof(unsigned short), pm.big_endian);
                    break;
                }
                case 'l': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(long), false);
                    align_up(sizeof(long));
                    PackMachine::WriteVal(result, &v, sizeof(long), pm.big_endian);
                    break;
                }
                case 'L': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(unsigned long), true);
                    align_up(sizeof(unsigned long));
                    const uint64_t uv = static_cast<uint64_t>(v);
                    PackMachine::WriteVal(result, &uv, sizeof(unsigned long), pm.big_endian);
                    break;
                }
                case 'j': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(int64_t), false);
                    align_up(sizeof(int64_t));
                    PackMachine::WriteVal(result, &v, sizeof(int64_t), pm.big_endian);
                    break;
                }
                case 'J': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(uint64_t), true);
                    align_up(sizeof(uint64_t));
                    uint64_t uv = static_cast<uint64_t>(v);
                    PackMachine::WriteVal(result, &uv, sizeof(uint64_t), pm.big_endian);
                    break;
                }
                case 'T': {
                    int64_t v = CheckedPackInteger(val, static_cast<int>(val_idx + 1), sizeof(size_t), true);
                    align_up(sizeof(size_t));
                    uint64_t uv = static_cast<uint64_t>(v);
                    PackMachine::WriteVal(result, &uv, sizeof(size_t), pm.big_endian);
                    break;
                }
                case 'f': {
                    CheckNumberArg(val, val_idx, "string.pack");
                    double dv = inter::CVarToNumber(val, 0.0);
                    align_up(4);
                    float fv = static_cast<float>(dv);
                    PackMachine::WriteVal(result, &fv, 4, pm.big_endian);
                    break;
                }
                case 'd': {
                    CheckNumberArg(val, val_idx, "string.pack");
                    double dv = inter::CVarToNumber(val, 0.0);
                    align_up(8);
                    PackMachine::WriteVal(result, &dv, 8, pm.big_endian);
                    break;
                }
                case 'z': {
                    if (val.type_ == static_cast<int>(VarType::Nil) || val.type_ == static_cast<int>(VarType::Bool) || val.type_ == static_cast<int>(VarType::Table)) {
                        ThrowFakeluaException("bad argument to 'pack' (string expected)");
                    }
                    std::string s_val;
                    std::string_view sv = GetStringArgView(val, s_val);
                    if (sv.find('\0') != std::string_view::npos) {
                        ThrowFakeluaException("string contains zeros");
                    }
                    if (!sv.empty()) {
                        result.append(sv.data(), sv.size());
                    }
                    result.push_back('\0');
                    break;
                }
                default:
                    return inter::NativeToFakeluaNil(state);
            }
            ++fmt_p;
        }
        return inter::NativeToFakeluaStringView(state, result);
    });

    // string.packsize(fmt); variable-length formats such as z are rejected.
    RegisterNativeFunction(s, "string.packsize", 1, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) ThrowBadArgument(1, "string.packsize", "string expected");
        CVar fmt_var = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(fmt_var, 1, "string.packsize");
        std::string temp_fmt;
        std::string_view fmt = GetStringArgView(fmt_var, temp_fmt);
        if (fmt.empty()) return inter::NativeToFakeluaInt(state, 0);

        PackMachine pm;
        const char *fmt_p = fmt.data();
        const char *fmt_end = fmt.data() + fmt.size();
        size_t total = 0;

        while (fmt_p < fmt_end) {
            char c = *fmt_p;
            if (c == ' ') {
                ++fmt_p;
                continue;
            }
            if (c == '!') {
                ++fmt_p;
                pm.align = ParsePackDecSize(fmt_p, fmt_end, 1, kMaxPackAlign, 0);
                ValidatePackAlignment(pm.align);
                continue;
            }
            if (c == '<' || c == '>' || c == '=') {
                ++fmt_p;
                continue;
            }
            if (c == 'x') {
                ++fmt_p;
                total += 1;
                continue;
            }
            if (c == 'X') {
                ++fmt_p;
                const size_t next_size = ParsePackAlignOption(fmt_p, fmt_end);
                total += PackPadding(total, pm.align, next_size);
                continue;
            }
            if (c == 'c') {
                ++fmt_p;
                int count = ParsePackDecSize(fmt_p, fmt_end, 1, kMaxPackBlock, 0);
                if (count <= 0) return inter::NativeToFakeluaNil(state);
                total += static_cast<size_t>(count);
                continue;
            }
            if (c == 'i' || c == 'I') {
                ++fmt_p;
                int sz = ParsePackIntegralSize(fmt_p, fmt_end);
                total += PackPadding(total, pm.align, static_cast<size_t>(sz));
                total += static_cast<size_t>(sz);
                continue;
            }

            // z/s are variable-length and therefore have no packsize.
            if (c == 'z') {
                ThrowFakeluaException("variable-length format");
            }

            size_t item_size = 0;
            switch (c) {
                case 'b':
                case 'B':
                    item_size = 1;
                    break;
                case 'h':
                case 'H':
                    item_size = 2;
                    break;
                case 'l':
                case 'L':
                    item_size = sizeof(long);
                    break;
                case 'j':
                case 'J':
                    item_size = sizeof(int64_t);
                    break;
                case 'T':
                    item_size = sizeof(size_t);
                    break;
                case 'f':
                    item_size = sizeof(float);
                    break;
                case 'd':
                    item_size = sizeof(double);
                    break;
                default:
                    return inter::NativeToFakeluaNil(state);
            }
            total += PackPadding(total, pm.align, item_size);
            total += item_size;
            ++fmt_p;
        }
        return inter::NativeToFakeluaInt(state, static_cast<int64_t>(total));
    });

    // string.unpack
    RegisterNativeFunction(s, "string.unpack", 2, true, [](State *state, CVar *args, int n) -> CVar {
        // fmt 与 s 都必填
        if (n < 1) ThrowBadArgument(1, "string.unpack", "string expected");
        if (n < 2) ThrowBadArgument(2, "string.unpack", "string expected");
        CVar fmt_var = inter::GetNativeArg(state, args, n, 0);
        CVar str_var = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(fmt_var, 1, "string.unpack");
        CheckStringArg(str_var, 2, "string.unpack");
        std::string temp_fmt, temp_data;
        std::string_view fmt = GetStringArgView(fmt_var, temp_fmt);
        std::string_view data = GetStringArgView(str_var, temp_data);

        int64_t start_pos = 1;
        if (n >= 3) {
            CVar a2 = inter::GetNativeArg(state, args, n, 2);
            // Lua 5.4：pos 是 luaL_optinteger，显式 nil 与省略等价，默认 1。
            if (a2.type_ != static_cast<int>(VarType::Nil)) {
                start_pos = CheckIntegerArg(a2, 3, "string.unpack");
            }
        }
        start_pos = NormalizePos(start_pos, static_cast<int64_t>(data.size()));
        if (start_pos < 1 || start_pos > static_cast<int64_t>(data.size()) + 1) {
            return inter::NativeToFakeluaNil(state);
        }

        const unsigned char *buf = reinterpret_cast<const unsigned char *>(data.data());
        size_t init_pos = static_cast<size_t>(start_pos - 1);
        size_t pos = init_pos;// 0-based index into data
        size_t data_len = data.size();

        PackMachine pm;
        std::vector<CVar> results;

        const char *fmt_p = fmt.data();
        const char *fmt_end = fmt.data() + fmt.size();

        while (fmt_p < fmt_end) {
            char c = *fmt_p;
            if (c == ' ') {
                ++fmt_p;
                continue;
            }
            if (c == '!') {
                ++fmt_p;
                pm.align = ParsePackDecSize(fmt_p, fmt_end, 1, kMaxPackAlign, 0);
                ValidatePackAlignment(pm.align);
                continue;
            }
            if (c == '<') {
                pm.big_endian = false;
                ++fmt_p;
                continue;
            }
            if (c == '>') {
                pm.big_endian = true;
                ++fmt_p;
                continue;
            }
            if (c == '=') {
                pm.big_endian = PackMachine::NativeIsBig();
                ++fmt_p;
                continue;
            }
            if (c == 'x') {
                ++fmt_p;
                if (pos >= data_len) ThrowFakeluaException("data string too short");
                pos += 1;
                continue;
            }
            if (c == 'X') {
                ++fmt_p;
                const size_t next_size = ParsePackAlignOption(fmt_p, fmt_end);
                const size_t padding = PackPadding(pos - init_pos, pm.align, next_size);
                if (padding > data_len - pos) ThrowFakeluaException("data string too short");
                pos += padding;
                continue;
            }

            auto align_up = [&](size_t item_size) { pos += PackPadding(pos - init_pos, pm.align, item_size); };

            auto check_available = [&](size_t need) -> bool { return pos + need <= data_len; };

            switch (c) {
                case 'b': {// signed char
                    if (!check_available(1)) ThrowFakeluaException("data string too short");
                    int8_t v;
                    PackMachine::ReadVal(buf + pos, &v, 1, pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(v)));
                    pos += 1;
                    break;
                }
                case 'B': {// unsigned char
                    if (!check_available(1)) ThrowFakeluaException("data string too short");
                    uint8_t v;
                    PackMachine::ReadVal(buf + pos, &v, 1, pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(v)));
                    pos += 1;
                    break;
                }
                case 'h': {// signed short
                    align_up(sizeof(short));
                    if (!check_available(sizeof(short))) ThrowFakeluaException("data string too short");
                    int16_t v;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(short), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(v)));
                    pos += sizeof(short);
                    break;
                }
                case 'H': {// unsigned short
                    align_up(sizeof(unsigned short));
                    if (!check_available(sizeof(unsigned short))) ThrowFakeluaException("data string too short");
                    uint16_t v;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(unsigned short), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(v)));
                    pos += sizeof(unsigned short);
                    break;
                }
                case 'l': {
                    align_up(sizeof(long));
                    if (!check_available(sizeof(long))) ThrowFakeluaException("data string too short");
                    uint64_t v = 0;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(long), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, SignExtendPackedInteger(v, sizeof(long))));
                    pos += sizeof(long);
                    break;
                }
                case 'L': {
                    align_up(sizeof(unsigned long));
                    if (!check_available(sizeof(unsigned long))) ThrowFakeluaException("data string too short");
                    uint64_t v = 0;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(unsigned long), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(v)));
                    pos += sizeof(unsigned long);
                    break;
                }
                case 'j': {// lua_integer (int64)
                    align_up(sizeof(int64_t));
                    if (!check_available(sizeof(int64_t))) ThrowFakeluaException("data string too short");
                    int64_t v;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(int64_t), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, v));
                    pos += sizeof(int64_t);
                    break;
                }
                case 'J': {// lua_unsigned (uint64)
                    align_up(sizeof(uint64_t));
                    if (!check_available(sizeof(uint64_t))) ThrowFakeluaException("data string too short");
                    uint64_t v;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(uint64_t), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(v)));
                    pos += sizeof(uint64_t);
                    break;
                }
                case 'T': {
                    align_up(sizeof(size_t));
                    if (!check_available(sizeof(size_t))) ThrowFakeluaException("data string too short");
                    uint64_t v;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(size_t), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(v)));
                    pos += sizeof(size_t);
                    break;
                }
                case 'f': {// float (4 bytes)
                    align_up(sizeof(float));
                    if (!check_available(sizeof(float))) ThrowFakeluaException("data string too short");
                    float v;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(float), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaFloat(state, static_cast<double>(v)));
                    pos += sizeof(float);
                    break;
                }
                case 'd': {// double (8 bytes)
                    align_up(sizeof(double));
                    if (!check_available(sizeof(double))) ThrowFakeluaException("data string too short");
                    double v;
                    PackMachine::ReadVal(buf + pos, &v, sizeof(double), pm.big_endian);
                    results.push_back(inter::NativeToFakeluaFloat(state, v));
                    pos += sizeof(double);
                    break;
                }
                case 'z': {// zero-terminated string
                    if (pos >= data_len) ThrowFakeluaException("unfinished string for format 'z'");
                    size_t end = pos;
                    while (end < data_len && buf[end] != '\0') ++end;
                    if (end == data_len) ThrowFakeluaException("unfinished string for format 'z'");
                    size_t str_len = end - pos;
                    results.push_back(inter::NativeToFakeluaStringView(state, std::string_view(data.data() + pos, str_len)));
                    pos = end + 1;// skip the null terminator
                    break;
                }
                case 'c': {// fixed-length string (no value consumed from args in unpack)
                    ++fmt_p;
                    int count = ParsePackDecSize(fmt_p, fmt_end, 1, kMaxPackBlock, 0);
                    if (count <= 0) return inter::NativeToFakeluaNil(state);
                    if (!check_available(static_cast<size_t>(count))) ThrowFakeluaException("data string too short");
                    results.push_back(inter::NativeToFakeluaStringView(state, std::string_view(data.data() + pos, static_cast<size_t>(count))));
                    pos += static_cast<size_t>(count);
                    continue;// already advanced fmt_p
                }
                case 'i':
                case 'I': {// sized integer
                    bool is_unsigned = (c == 'I');
                    ++fmt_p;
                    int sz = ParsePackIntegralSize(fmt_p, fmt_end);
                    align_up(static_cast<size_t>(sz));
                    if (!check_available(static_cast<size_t>(sz))) ThrowFakeluaException("data string too short");
                    uint64_t uv = 0;
                    PackMachine::ReadVal(buf + pos, &uv, static_cast<size_t>(sz), pm.big_endian);
                    if (is_unsigned) {
                        results.push_back(inter::NativeToFakeluaInt(state, static_cast<int64_t>(uv)));
                    } else {
                        // Sign-extend
                        int64_t sv;
                        if (sz >= 8) {
                            sv = static_cast<int64_t>(uv);
                        } else {
                            uint64_t sign_bit = uint64_t{1} << (sz * 8 - 1);
                            if (uv & sign_bit) {
                                sv = static_cast<int64_t>(uv | (~uint64_t{0} << (sz * 8)));
                            } else {
                                sv = static_cast<int64_t>(uv);
                            }
                        }
                        results.push_back(inter::NativeToFakeluaInt(state, sv));
                    }
                    pos += static_cast<size_t>(sz);
                    continue;// already advanced fmt_p
                }
                default:
                    return inter::NativeToFakeluaNil(state);
            }
            ++fmt_p;
        }

        // Return all unpacked values plus the position after the last read (1-based)
        int count = static_cast<int>(results.size());
        CVar multi = inter::AllocMultiCVar(state, count + 1);
        for (int i = 0; i < count; ++i) {
            inter::SetMultiCVarElement(multi, i, results[static_cast<size_t>(i)]);
        }
        inter::SetMultiCVarElement(multi, count, inter::NativeToFakeluaInt(state, static_cast<int64_t>(pos + 1)));
        return multi;
    });
}

// load() 生成函数名用的发号器，每 State 一份
struct EvalCounter {
    uint64_t next = 0;
};

extern "C" CVar FlEvalLoadClosure(State *state, VarClosure *cl, int arg_num, const CVar *args) {
    if (!state || !IsSourceLoadClosure(cl)) {
        return inter::NativeToFakeluaNil(state);
    }
    std::string code = cl->code_str;

    if (code.size() >= 4 && code.substr(0, 4) == "\x1bLua") {
        code = (code.size() >= 5) ? code.substr(5) : code.substr(4);
    }

    // 每 State 一份：生成的函数名只需在本 State 的函数表里唯一（下面的 CompileString 和
    // CallByNameArgs 都是按 State 查的），所以不需要一个全进程共享的发号器。
    auto &eval_counter = state->GetModuleState<EvalCounter>();
    std::string eval_fn_name = "__flua_eval_ld_" + std::to_string(++eval_counter.next);

    auto escape_lua_str = [](std::string_view sv) -> std::string {
        std::string out = "\"";
        out.reserve(sv.size() + 2);
        for (unsigned char ch: sv) {
            if (ch == '\\') out += "\\\\";
            else if (ch == '"')
                out += "\\\"";
            else if (ch == '\n')
                out += "\\n";
            else if (ch == '\r')
                out += "\\r";
            else if (ch == '\0')
                out += "\\000";
            else if (ch < 32 || ch >= 127)
                out += std::format("\\{:03d}", static_cast<unsigned>(ch));
            else
                out.push_back(static_cast<char>(ch));
        }
        out.push_back('"');
        return out;
    };

    std::string upval_decls;
    for (int i = 0; i < cl->upvalue_count; ++i) {
        if (cl->upvalues[i]) {
            const std::string uv_name = (i == 0) ? "x" : ("__fl_uv_" + std::to_string(i));
            CVar uv = *cl->upvalues[i];
            if (uv.type_ == static_cast<int>(VarType::Int)) {
                upval_decls += "local " + uv_name + " = " + std::to_string(uv.data_.i) + "\n";
            } else if (uv.type_ == static_cast<int>(VarType::Float)) {
                upval_decls += "local " + uv_name + " = " + std::to_string(uv.data_.f) + "\n";
            } else if (uv.type_ == static_cast<int>(VarType::Bool)) {
                upval_decls += "local " + uv_name + " = " + std::string(uv.data_.b ? "true\n" : "false\n");
            } else if (uv.type_ == static_cast<int>(VarType::String) || uv.type_ == static_cast<int>(VarType::StringId)) {
                upval_decls += "local " + uv_name + " = " + escape_lua_str(KeyToStringView(uv)) + "\n";
            }
        }
    }

    std::string full_code;
    if (code.find("function") == std::string::npos && code.find("return") == std::string::npos) {
        full_code = upval_decls + "function " + eval_fn_name + "(...)\nreturn " + code + "\nend";
    } else {
        full_code = upval_decls + "function " + eval_fn_name + "(...)\n" + code + "\nend";
    }

    try {
        CompileConfig config;
        config.debug_mode = false;
        const int safe_n = (args && arg_num > 0) ? arg_num : 0;
#if defined(__EMSCRIPTEN__)
        // 浏览器 JIT 的 guest 是离线 clang 编译出的静态 wasm TU，运行时通过
        // load()/loadstring() 新生成的 chunk 不可能在同步调用栈里再走一遍
        // clang.wasm 编译；若按 CurrentJit()==JIT_TCC 只启用原生 JIT，动态函数
        // 不会以可用地址注册，CallByNameArgs 抛 "__flua_eval_ld_N not found"
        // 后还会在 guest 侧引发越界 trap。web 镜像始终包含解释器，因此动态
        // chunk 统一编译成 INTERP 字节码并在宿主解释器里执行；参数/返回值
        // 都是 CVar，与 wasm guest 天然互操作。
        constexpr JITType eval_jit = JIT_INTERP;
        config.disable_jit[JIT_INTERP] = false;
        config.disable_jit[JIT_TCC] = true;
        config.disable_jit[JIT_GCC] = true;
        CompileString(state, full_code, config);
        return CallByNameArgs(state, static_cast<int>(eval_jit), eval_fn_name, safe_n, safe_n > 0 ? args : nullptr);
#else
        const JITType active_jit = state->CurrentJit();
        for (int j = 0; j < JIT_MAX; ++j) {
            config.disable_jit[j] = (j != static_cast<int>(active_jit));
        }
        CompileString(state, full_code, config);
        // 边界不能省：本函数要靠下面的 catch 把错误吞成 nil，若让错误直接跳到更外层的
        // 边界，这里的 std::string 就不会析构，语义也从"返回 nil"变成了向上抛。
        if (active_jit == JIT_TCC) {
            return RunWithJitErrorBoundary(state, [&] { return CallByNameArgs(state, static_cast<int>(active_jit), eval_fn_name, safe_n, safe_n > 0 ? args : nullptr); });
        }
        return CallByNameArgs(state, static_cast<int>(active_jit), eval_fn_name, safe_n, safe_n > 0 ? args : nullptr);
#endif
    } catch (...) {
        return inter::NativeToFakeluaNil(state);
    }
}


}// namespace fakelua::string

// TCC JIT 没有 -O3，string.lower/upper/reverse 的逐字节循环会显著慢于解释器。
// 这些宿主辅助函数由主机 -O3 编译，TCC 运行时通过 tcc_add_symbol 调用。
extern "C" {

void FlHostStringLower(char *dst, const char *src, int len) {
    for (int i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(src[i]);
        dst[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : static_cast<char>(c);
    }
}

void FlHostStringUpper(char *dst, const char *src, int len) {
    for (int i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(src[i]);
        dst[i] = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 32) : static_cast<char>(c);
    }
}

void FlHostStringReverse(char *dst, const char *src, int len) {
    for (int i = 0; i < len; ++i) {
        dst[i] = src[len - 1 - i];
    }
}
}
