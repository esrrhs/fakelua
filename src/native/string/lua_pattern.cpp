#include "native/string/lua_pattern.h"
#include "util/exception.h"

#include <cctype>
#include <cstring>
#include <string>

namespace fakelua::string::lua_pattern {

namespace {

constexpr int kMaxCallDepth = 200;// 与 lstrlib.c 的 MAXCCALLS 一致，防止病态模式打爆 C 栈

static inline unsigned char U(char c) {
    return static_cast<unsigned char>(c);
}

// 字符类成员关系表：kClassTables.cls[i] 是第 i 个类的 256 位位图，info[cl] 把
// 类名字节（a/c/d/g/l/p/s/u/w/x/z 及大写取反形式）映射到 (类下标+1)<<1 | 取反位。
// 启动时用与 PUC-Rio 相同的 ctype 判定填表（与此前逐字节调 ctype 的结果一致），
// 热路径上一次位测试代替 switch + ctype 调用。
constexpr int kNumClasses = 11;

struct ClassTables {
    uint64_t cls[kNumClasses][4]{};
    uint8_t info[256]{};
};

inline ClassTables BuildClassTables() {
    ClassTables t;
    for (int c = 0; c < 256; ++c) {
        auto set = [&t, c](int idx, bool in) {
            if (in) t.cls[idx][c >> 6] |= (1ull << (c & 63));
        };
        set(0, std::isalpha(c) != 0);
        set(1, std::iscntrl(c) != 0);
        set(2, std::isdigit(c) != 0);
        set(3, std::isgraph(c) != 0);
        set(4, std::islower(c) != 0);
        set(5, std::ispunct(c) != 0);
        set(6, std::isspace(c) != 0);
        set(7, std::isupper(c) != 0);
        set(8, std::isalnum(c) != 0);
        set(9, std::isxdigit(c) != 0);
        set(10, c == 0);// %z：零字节（Lua 5.1/5.5 保留类）
    }
    const char *letters = "acdglpsuwxz";
    for (int i = 0; i < kNumClasses; ++i) {
        t.info[U(letters[i])] = static_cast<uint8_t>((i + 1) << 1);
        t.info[U(static_cast<char>(std::toupper(U(letters[i]))))] = static_cast<uint8_t>(((i + 1) << 1) | 1);
    }
    return t;
}

inline const ClassTables kClassTables = BuildClassTables();

// 字符类（%a/%d/... 大写取反）；非字母类名按字面量匹配（%e 匹配 'e'）。
static bool MatchClass(int c, int cl) {
    const uint8_t v = kClassTables.info[cl];
    if (v == 0) return cl == c;
    const bool res = (kClassTables.cls[(v >> 1) - 1][c >> 6] >> (c & 63)) & 1ull;
    return (v & 1) ? !res : res;
}

// 单字节 item（字面量 / '.' / %类 / [集合]）编译出的 256 位位图：
// 量词循环逐字节扫描时做一次位测试，不再逐字节重走集合解析与类分派。
struct ItemBits {
    uint64_t w[4] = {0, 0, 0, 0};

    bool Test(int c) const {
        return (w[c >> 6] >> (c & 63)) & 1ull;
    }

    void Set(int c) {
        w[c >> 6] |= (1ull << (c & 63));
    }

    void AddClass(uint8_t v) {
        const uint64_t *bits = kClassTables.cls[(v >> 1) - 1];
        if (v & 1) {
            for (int i = 0; i < 4; ++i) w[i] |= ~bits[i];
        } else {
            for (int i = 0; i < 4; ++i) w[i] |= bits[i];
        }
    }

    void SetAll() {
        for (auto &x: w) x = ~0ull;
    }

    void Invert() {
        for (auto &x: w) x = ~x;
    }
};

// Lua 5.4 lstrlib.c 模式匹配器的 C++ 移植。所有边界都用显式尾指针表示，
// subject / pattern 中允许出现内嵌 '\0'。
//
// 关键边界（均已用 PUC-Rio Lua 5.4/5.5 实跑核对）：
//   - '*' item 匹配失败时允许零次重复（"b*" 在非 b 位置 / 串尾都匹配空串）；
//   - '?' item 失败（含串尾）时回退零次（"a?" 在串尾也产生空匹配）；
//   - item 零宽匹配成功时，贪婪重复整体判定失败（"()*" 不产生匹配）；
//   - '-' 惰性量词零宽合法，从「零次 + suffix」开始试。
class PatternMatcher {
public:
    PatternMatcher(const char *src, size_t slen, const char *pat, size_t plen) : src_(src), se_(src + slen), pstart_(pat), pe_(pat + plen) {
    }

    bool RunAt(size_t start, MatchResult &out) {
        if (start > static_cast<size_t>(se_ - src_)) return false;
        level_ = 0;
        depth_ = 0;
        const char *s = src_ + start;
        const char *ep = Match(s, pstart_);
        if (ep == nullptr) return false;
        out.begin = s;
        out.end = ep;
        out.level = level_;
        for (int i = 0; i < level_; ++i) {
            out.caps[i] = caps_[i];
        }
        return true;
    }

    // 无字面量前缀时，若第一个必选 item 是单字节字符类/集合/'.'（可先跳过前导捕获），
    // 编译出首字节位图供 Search 前置快扫。%b / %f / 反向引用、可选量词、结尾 '$'
    // 不能保证「匹配起点必是该字节」，返回 false。
    bool TryLeadingRequiredClass(const char *scan_p, ItemBits &bits) const {
        if (scan_p >= pe_) return false;
        const char c = *scan_p;
        if (c == '%') {
            if (scan_p + 1 < pe_) {
                const char c1 = scan_p[1];
                if (c1 == 'b' || c1 == 'f' || std::isdigit(U(c1))) return false;
            }
        } else if (c == '(' || c == ')') {
            return false;
        } else if (c == '$' && scan_p + 1 == pe_) {
            return false;
        }
        const char *ep = ClassEnd(scan_p);
        if (ep < pe_ && (*ep == '*' || *ep == '?' || *ep == '-')) return false;
        CompileItem(scan_p, bits);
        return true;
    }

private:
    const char *src_;
    const char *se_;
    const char *pstart_;
    const char *pe_;
    int depth_ = 0;
    int level_ = 0;
    Capture caps_[kMaxCaptures];// 仅前 level_ 项被写入，读取不越界

    [[noreturn]] static void Fail(const std::string &msg) {
        ThrowFakeluaException(msg);
    }

    // 量词回溯时，一次 suffix 尝试可能开闭/回填捕获；失败后把全部捕获槽与
    // level 恢复到尝试前（end_capture 回填的是 caps_[level-1]，必须一并回滚，
    // 才能在新位置重新回填——与 Lua start/end_capture + max/min_expand 一致）。
    // 只需拷贝前 snap_level 项：更高的槽位在 level_ 回退后不可达。
    void RestoreCaps(const Capture *snap, int snap_level) {
        if (snap_level > 0) {
            std::memcpy(caps_, snap, sizeof(Capture) * static_cast<size_t>(snap_level));
        }
        level_ = snap_level;
    }

    // 把当前捕获槽的前 level_ 项存入快照（返回项数）。
    int SaveCaps(Capture *snap) const {
        if (level_ > 0) {
            std::memcpy(snap, caps_, sizeof(Capture) * static_cast<size_t>(level_));
        }
        return level_;
    }

    // 递归匹配主入口：p 指向剩余模式（绝对位置）。
    const char *Match(const char *s, const char *p) {
        if (++depth_ > kMaxCallDepth) {
            ThrowFakeluaException("stack overflow");
        }
    init:
        if (p >= pe_) {
            --depth_;
            return s;
        }
        switch (*p) {
            case '(': {
                const char *r = (p + 1 < pe_ && p[1] == ')') ? StartCapture(s, p + 2, kCapPosition) : StartCapture(s, p + 1, kCapUnfinished);
                --depth_;
                return r;
            }
            case ')': {
                const char *r = EndCapture(s, p + 1);
                --depth_;
                return r;
            }
            case '$': {
                if (p + 1 == pe_) {
                    --depth_;
                    return (s == se_) ? s : nullptr;
                }
                goto dflt;
            }
            case '%': {
                if (p + 1 < pe_) {
                    const char c1 = p[1];
                    if (c1 == 'b') {
                        if (p + 3 >= pe_) Fail("malformed pattern (missing arguments to '%b')");
                        s = MatchBalance(s, U(p[2]), U(p[3]));
                        if (s != nullptr) {
                            p += 4;
                            goto init;
                        }
                        --depth_;
                        return nullptr;
                    }
                    if (c1 == 'f') {
                        if (p + 2 >= pe_ || p[2] != '[') Fail("missing '[' after '%f' in pattern");
                        const char *ep = ClassEnd(p + 2);
                        const char prev = (s == src_) ? '\0' : s[-1];
                        const char cur = (s == se_) ? '\0' : *s;
                        if (!SingleMatchByte(U(prev), p + 2) && SingleMatchByte(U(cur), p + 2)) {
                            p = ep;
                            goto init;
                        }
                        --depth_;
                        return nullptr;
                    }
                    if (std::isdigit(U(c1))) {
                        const int idx = U(c1) - '1';
                        if (idx < 0) Fail("invalid capture index %0");
                        s = MatchCapture(s, idx);
                        if (s != nullptr) {
                            p += 2;
                            goto init;
                        }
                        --depth_;
                        return nullptr;
                    }
                }
                goto dflt;
            }
            default:
            dflt: {
                const char *ep = ClassEnd(p);
                const bool m = (s < se_) && SingleMatch(s, p);
                if (!m) {
                    if (ep < pe_ && (*ep == '*' || *ep == '?' || *ep == '-')) {
                        p = ep + 1;
                        goto init;
                    }
                    --depth_;
                    return nullptr;
                }
                // matched once
                if (ep >= pe_) {
                    ++s;
                    p = ep;
                    goto init;
                }
                switch (*ep) {
                    case '?': {
                        Capture snap[kMaxCaptures];
                        const int snap_level = SaveCaps(snap);
                        const char *res = Match(s + 1, ep + 1);
                        if (res != nullptr) {
                            --depth_;
                            return res;
                        }
                        RestoreCaps(snap, snap_level);
                        p = ep + 1;
                        goto init;
                    }
                    case '+':
                        s++;
                        /* FALLTHROUGH */
                    case '*': {
                        const char *res = MaxExpand(s, p, ep);
                        --depth_;
                        return res;
                    }
                    case '-': {
                        const char *res = MinExpand(s, p, ep);
                        --depth_;
                        return res;
                    }
                    default:
                        s++;
                        p = ep;
                        goto init;
                }
            }
        }
    }

    // 贪婪重复：迭代扫描最大重复次数，然后自底向上回溯
    const char *MaxExpand(const char *s, const char *p, const char *ep) {
        ItemBits bits;
        CompileItem(p, bits);
        ptrdiff_t i = 0;
        while (s + i < se_ && bits.Test(U(s[i]))) {
            i++;
        }
        // 每次失败后都会恢复到进入时的状态，所以快照只需在循环外取一次。
        Capture snap[kMaxCaptures];
        const int snap_level = SaveCaps(snap);
        while (i >= 0) {
            const char *res = Match(s + i, ep + 1);
            if (res != nullptr) return res;
            RestoreCaps(snap, snap_level);
            i--;
        }
        return nullptr;
    }

    // 惰性重复
    const char *MinExpand(const char *s, const char *p, const char *ep) {
        ItemBits bits;
        CompileItem(p, bits);
        Capture snap[kMaxCaptures];
        const int snap_level = SaveCaps(snap);
        for (;;) {
            const char *res = Match(s, ep + 1);
            if (res != nullptr) return res;
            RestoreCaps(snap, snap_level);
            if (s < se_ && bits.Test(U(*s))) {
                s++;
            } else {
                return nullptr;
            }
        }
    }

    // 把 p 处的单字节 item 编译成位图。p 一定指向合法 item（ClassEnd 已校验），
    // 集合解析与 SingleMatchByte 逐字节走查的语义一一对应。
    void CompileItem(const char *p, ItemBits &out) const {
        switch (*p) {
            case '.': {
                out.SetAll();// '.' 匹配任意字节（含 '\0'）
                return;
            }
            case '%': {
                const uint8_t v = kClassTables.info[U(p[1])];
                if (v == 0) {
                    out.Set(U(p[1]));// 非类名转义：按字面量（%%、%. 等）
                } else {
                    out.AddClass(v);
                }
                return;
            }
            case '[': {
                bool sig = true;
                const char *q = p + 1;
                if (q < pe_ && *q == '^') {
                    sig = false;
                    ++q;
                }
                // do-while 入口与 SingleMatchByte 一致：紧跟 '[' 或 '[^' 的 ']'
                // 先被当成普通成员。
                do {
                    if (*q == '%') {
                        const uint8_t v = kClassTables.info[U(q[1])];
                        if (v == 0) {
                            out.Set(U(q[1]));
                        } else {
                            out.AddClass(v);
                        }
                        q += 2;
                    } else {
                        const unsigned char lo = U(*q);
                        if (q + 2 < pe_ && q[1] == '-' && q[2] != ']') {
                            const unsigned char hi = U(q[2]);
                            for (unsigned b = lo; b <= hi; ++b) out.Set(static_cast<int>(b));
                            q += 3;
                        } else {
                            out.Set(lo);
                            q += 1;
                        }
                    }
                } while (q < pe_ && *q != ']');
                if (!sig) out.Invert();
                return;
            }
            default:
                out.Set(U(*p));
                return;
        }
    }

    const char *StartCapture(const char *s, const char *after, ptrdiff_t what) {
        if (level_ >= kMaxCaptures) Fail("too many captures");
        caps_[level_].init = s;
        caps_[level_].len = what;
        ++level_;
        return Match(s, after);
    }

    const char *EndCapture(const char *s, const char *after) {
        int i = level_ - 1;
        while (i >= 0 && caps_[i].len != kCapUnfinished) {
            --i;
        }
        if (i < 0) Fail("invalid pattern capture");
        caps_[i].len = s - caps_[i].init;
        return Match(s, after);
    }

    const char *MatchCapture(const char *s, int i) {
        if (i >= level_) {
            Fail(std::string("invalid capture index %") + std::to_string(i + 1));
        }
        const ptrdiff_t l = caps_[i].len;
        if (l == kCapUnfinished) {
            Fail(std::string("invalid capture index %") + std::to_string(i + 1));
        }
        if (l == kCapPosition) {
            return (s == caps_[i].init) ? s : nullptr;
        }
        if (se_ - s < l) return nullptr;
        return (std::memcmp(caps_[i].init, s, static_cast<size_t>(l)) == 0) ? s + l : nullptr;
    }

    // %bxy 平衡匹配。Lua 5.4 语义：当 b == e 时，首字符匹配 b，之后遇首个 e 即终止；且无固定长度上限。
    const char *MatchBalance(const char *s, int b, int e) {
        if (s >= se_ || U(*s) != b) return nullptr;
        if (b == e) {
            // 成对相同分隔符（如 %b"" 或 %baa）：
            // s 匹配开头的 b，随后向前扫描直到遇到第一个闭合的 e
            const char *q = s + 1;
            while (q < se_) {
                if (U(*q) == e) return q + 1;
                ++q;
            }
            return nullptr;
        }
        const char *q = s + 1;
        int cont = 1;
        while (q < se_) {
            if (U(*q) == e) {
                if (--cont == 0) return q + 1;
            } else if (U(*q) == b) {
                ++cont;
            }
            ++q;
        }
        return nullptr;
    }

    bool SingleMatchByte(int c, const char *p) const {
        switch (*p) {
            case '%':
                return MatchClass(c, U(p[1]));
            case '.':
                return true;
            case '[': {
                bool sig = true;
                const char *q = p + 1;
                if (q < pe_ && *q == '^') {
                    sig = false;
                    ++q;
                }
                // do-while 语义：先测成员再看是否落在结束 ']' 上——因此紧跟 '[' 或
                // '[^' 的 ']' 会被当成普通成员测一次（[]x] 里的首 ']'）。
                do {
                    bool in;
                    if (*q == '%') {
                        // '%' 转义成员（含集合内嵌字符类如 [%d_]）。
                        in = (q + 1 < pe_) && MatchClass(c, U(q[1]));
                        q += 2;
                    } else {
                        const unsigned char lo = U(*q);
                        // 区间：普通字符 '-' 普通字符；紧贴 ']' 的 '-' 是字面量。
                        if (q + 2 < pe_ && q[1] == '-' && q[2] != ']') {
                            in = (lo <= c && c <= U(q[2]));
                            q += 3;
                        } else {
                            in = (c == lo);
                            q += 1;
                        }
                    }
                    if (in) return sig;
                } while (q < pe_ && *q != ']');
                return !sig;
            }
            default:
                return c == U(*p);
        }
    }

    bool SingleMatch(const char *s, const char *p) const {
        return s < se_ && SingleMatchByte(U(*s), p);
    }

    const char *SingleChar(const char *s, const char *p) const {
        if (SingleMatch(s, p)) return s + 1;
        return nullptr;
    }

    // 返回模式 item 的尾后位置；校验悬空 '%' 与缺失 ']'。
    const char *ClassEnd(const char *p) const {
        if (*p == '%') {
            if (p + 1 < pe_) return p + 2;
            Fail("malformed pattern (ends with '%')");
        }
        if (*p == '[') {
            const char *q = p + 1;
            if (q < pe_ && *q == '^') ++q;
            if (q < pe_ && *q == ']') ++q;// 集合开头的 ']' 是字面量
            while (q < pe_ && *q != ']') {
                if (*q == '%') {
                    ++q;
                    if (q >= pe_) Fail("malformed pattern (ends with '%')");
                }
                ++q;
                if (q > pe_) Fail("malformed pattern (missing ']')");
            }
            if (q >= pe_) Fail("malformed pattern (missing ']')");
            return q + 1;
        }
        if (p < pe_) return p + 1;
        Fail("malformed pattern (missing ']')");
    }
};

// 跳过模式开头不消耗字节的捕获括号，含位置捕获 '()'。
const char *SkipLeadingCaptures(const char *pat, const char *pe) {
    const char *p = pat;
    while (p < pe && *p == '(') {
        if (p + 1 < pe && p[1] == ')') {
            p += 2;
        } else {
            ++p;
        }
    }
    return p;
}

// 模式开头「位置固定且必须出现」的字面量前缀长度：前缀里每个字节都是消耗恰好
// 一个字节的字面量 item（不是 %/. /[/( )、不是结尾的 $ 锚点），且没有允许零次
// 的量词（* ? -）跟在后面。任何匹配的起始位置必然以这个前缀开头，搜索时可以用
// memchr 直接跳到候选位置，不必逐字节进匹配器（PUC-Rio 对纯文本查找也是 memchr）。
// 模式开头的 * + ? - 前面没有 item，是字面量字符（与 lstrlib.c 一致）。
size_t LiteralPrefixLen(const char *pat, size_t plen) {
    size_t n = 0;
    for (size_t i = 0; i < plen; ++i) {
        const char c = pat[i];
        if (c == '%' || c == '.' || c == '[' || c == '(' || c == ')') break;
        if (c == '$' && i + 1 == plen) break;// 结尾锚点
        if (i > 0 && (c == '*' || c == '+' || c == '?' || c == '-')) {
            // 量词作用在前一个字面量上：'+' 时前字节仍至少出现一次（但其后内容
            // 位置不再固定），其余量词允许前字节出现零次，前缀都不含它。
            if (c != '+') --n;
            break;
        }
        n = i + 1;
    }
    return n;
}

}// namespace

bool MatchAt(const char *src, size_t slen, const char *pat, size_t plen, size_t start, MatchResult &out, bool leading_caret_is_anchor) {
    // 前导 '^' 只表示锚定（MatchAt 本身就是锚定），剥除；其余位置是普通字符。
    const char *p = pat;
    size_t use_len = plen;
    if (leading_caret_is_anchor && plen > 0 && pat[0] == '^') {
        ++p;
        --use_len;
    }
    // 纯字面量模式（gmatch/gsub 逐位调用的常见情形）：一次 memcmp 判定，
    // 不构造匹配器；结果与逐字节走匹配器一致（每个字节都是单字节字面量 item）。
    if (use_len > 0 && LiteralPrefixLen(p, use_len) == use_len) {
        if (start > slen || slen - start < use_len) return false;
        if (std::memcmp(src + start, p, use_len) != 0) return false;
        out.begin = src + start;
        out.end = src + start + use_len;
        out.level = 0;
        return true;
    }
    PatternMatcher ms(src, slen, p, use_len);
    return ms.RunAt(start, out);
}

static bool SearchWithLiteralPrefix(const char *src, size_t slen, const char *p, size_t use_len, const char *lit, size_t litlen, size_t start, PatternMatcher &ms, MatchResult &out) {
    if (slen - start < litlen) return false;
    const char *const last = src + (slen - litlen);
    const char *cur = src + start;
    const bool pure_literal = (lit == p && litlen == use_len);
    while (cur <= last) {
        const void *hit = std::memchr(cur, lit[0], static_cast<size_t>(last + 1 - cur));
        if (hit == nullptr) return false;
        const char *cand = static_cast<const char *>(hit);
        cur = cand + 1;
        if (litlen > 1 && std::memcmp(cand + 1, lit + 1, litlen - 1) != 0) continue;
        if (pure_literal) {
            // 纯字面量模式：前缀即整个匹配（且没有被跳过的前导捕获）。
            out.begin = cand;
            out.end = cand + use_len;
            out.level = 0;
            return true;
        }
        if (ms.RunAt(static_cast<size_t>(cand - src), out)) return true;
    }
    return false;
}

bool Search(const char *src, size_t slen, const char *pat, size_t plen, size_t start, MatchResult &out, bool leading_caret_is_anchor) {
    const char *p = pat;
    size_t use_len = plen;
    bool anchored = false;
    if (leading_caret_is_anchor && plen > 0 && pat[0] == '^') {
        anchored = true;
        ++p;
        --use_len;
    }
    if (start > slen) return false;
    PatternMatcher ms(src, slen, p, use_len);
    if (anchored) {
        return ms.RunAt(start, out);
    }
    const size_t litlen = LiteralPrefixLen(p, use_len);
    if (litlen > 0) {
        // 有字面量前缀：匹配必非空且以前缀开头，候选起点必须放得下整个前缀；
        // 用 memchr 跳到下一个候选位置，前缀其余字节用 memcmp 过滤后再进匹配器。
        return SearchWithLiteralPrefix(src, slen, p, use_len, p, litlen, start, ms, out);
    }
    // 无字面量前缀：跳过前导捕获后再看是否有字面量前缀（如 "(ab)c"）或必选字符类/集合
    // （如 "[0-9]+"、"%d+"、"%w+"、"(%d+)"），用 memchr / 位图快扫避免非匹配字节进入 RunAt。
    const char *scan_p = SkipLeadingCaptures(p, p + use_len);
    const size_t scan_len = static_cast<size_t>((p + use_len) - scan_p);
    const size_t scan_lit = LiteralPrefixLen(scan_p, scan_len);
    if (scan_lit > 0) {
        return SearchWithLiteralPrefix(src, slen, p, use_len, scan_p, scan_lit, start, ms, out);
    }
    ItemBits bits;
    if (ms.TryLeadingRequiredClass(scan_p, bits)) {
        // 首字节必选且消耗一个字节，尾后位置不必试。
        for (size_t pos = start; pos < slen; ++pos) {
            if (bits.Test(U(src[pos])) && ms.RunAt(pos, out)) return true;
        }
        return false;
    }
    for (size_t pos = start; pos <= slen; ++pos) {
        if (ms.RunAt(pos, out)) return true;
    }
    return false;
}

}// namespace fakelua::string::lua_pattern
