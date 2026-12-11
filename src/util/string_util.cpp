#include "common.h"

#include "charconv_wrap.h"

namespace fakelua {

std::string JoinString(const std::vector<std::string> &strs, const std::string &sep) {
    std::string out;
    for (size_t i = 0; i < strs.size(); ++i) {
        if (i != 0) out += sep;
        out += strs[i];
    }
    return out;
}

void TrimInplace(std::string &str) {
    // 与 boost::algorithm::trim(s, classic locale) 一致：C locale 的 isspace 恰是
    // 这 6 个 ASCII 空白字节。手写集合可避免 std::isspace(c, locale) 在
    // unsigned char 形参下找不到 ctype facet 抛 bad_cast（libstdc++ 实测行为）。
    const auto is_space = [](char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
    };
    size_t begin = 0;
    while (begin < str.size() && is_space(str[begin])) ++begin;
    size_t end = str.size();
    while (end > begin && is_space(str[end - 1])) --end;
    if (begin == 0 && end == str.size()) return;
    str.erase(end);
    str.erase(0, begin);
}

/*
    \a: 显示警报铃声符号。
    \b 或 \\: 在字符串中打印反斜杠。
    \f: 换页符，使光标移到下一行开头而不回到行首。
    \n: 常用的换行符，创建新的打印行。
    \r: 回车符，将光标移到当前行开头而不回到行首。
    \t: 水平制表符。
    \v: 垂直制表符。
    \": 在字符串中插入双引号而不被特殊解释。
    \': 在字符串中插入单引号而不被特殊解释。
    \z: 跳过后续的空格序列
    \ddd: 十进制字节，最多三位。\033 是 33，不是 C 的八进制 ESC。
    \xHH: 十六进制字节，必须正好两位。ESC 写成 \x1b 或 \027。
    \u{XXX}: UTF-8 码点转义（Lua 5.3/5.4），范围 0..0x7FFFFFFF。
*/

std::string ReplaceEscapeChars(const std::string &str) {
    auto hex_digit = [](unsigned char h) -> int {
        if (h >= '0' && h <= '9') return h - '0';
        if (h >= 'a' && h <= 'f') return h - 'a' + 10;
        if (h >= 'A' && h <= 'F') return h - 'A' + 10;
        return -1;
    };
    auto append_utf8 = [](std::string &out, uint32_t cp) {
        if (cp <= 0x7Fu) {
            out += static_cast<char>(cp);
        } else if (cp <= 0x7FFu) {
            out += static_cast<char>(0xC0u | (cp >> 6));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        } else if (cp <= 0xFFFFu) {
            out += static_cast<char>(0xE0u | (cp >> 12));
            out += static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        } else if (cp <= 0x1FFFFFu) {
            out += static_cast<char>(0xF0u | (cp >> 18));
            out += static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
            out += static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        } else if (cp <= 0x3FFFFFFu) {
            out += static_cast<char>(0xF8u | (cp >> 24));
            out += static_cast<char>(0x80u | ((cp >> 18) & 0x3Fu));
            out += static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
            out += static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        } else {
            out += static_cast<char>(0xFCu | (cp >> 30));
            out += static_cast<char>(0x80u | ((cp >> 24) & 0x3Fu));
            out += static_cast<char>(0x80u | ((cp >> 18) & 0x3Fu));
            out += static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
            out += static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        }
    };

    std::string result;
    for (auto it = str.begin(); it != str.end();) {
        if (*it == '\\') {
            ++it;
            if (it == str.end()) {
                break;
            }
            if (isdigit(static_cast<unsigned char>(*it))) {
                int dec_val = 0;
                for (int i = 0; i < 3; ++i) {
                    if (it == str.end() || !isdigit(static_cast<unsigned char>(*it))) {
                        break;
                    }
                    dec_val = 10 * dec_val + *it - '0';
                    ++it;
                }
                if (dec_val > 0xFF) {
                    ThrowFakeluaException("ReplaceEscapeChars failed, decimal escape too large \\" + std::to_string(dec_val));
                }
                result += static_cast<char>(dec_val);
            } else {
                char esc = *it;
                ++it;
                if (esc == 'x') {
                    int hex_val = 0;
                    for (int i = 0; i < 2; ++i) {
                        if (it == str.end()) {
                            ThrowFakeluaException("ReplaceEscapeChars failed, invalid hexadecimal escape \\x");
                        }
                        const int digit = hex_digit(static_cast<unsigned char>(*it));
                        if (digit < 0) {
                            ThrowFakeluaException("ReplaceEscapeChars failed, invalid hexadecimal escape \\x");
                        }
                        hex_val = hex_val * 16 + digit;
                        ++it;
                    }
                    result += static_cast<char>(hex_val);
                } else if (esc == 'u') {
                    if (it == str.end() || *it != '{') {
                        ThrowFakeluaException("ReplaceEscapeChars failed, missing '{' in \\u escape");
                    }
                    ++it;
                    if (it == str.end() || hex_digit(static_cast<unsigned char>(*it)) < 0) {
                        ThrowFakeluaException("ReplaceEscapeChars failed, hexadecimal digit expected in \\u escape");
                    }
                    uint64_t codepoint = 0;
                    while (it != str.end()) {
                        const int digit = hex_digit(static_cast<unsigned char>(*it));
                        if (digit < 0) {
                            break;
                        }
                        codepoint = (codepoint << 4) | static_cast<uint64_t>(digit);
                        if (codepoint > 0x7FFFFFFFULL) {
                            ThrowFakeluaException("ReplaceEscapeChars failed, UTF-8 value too large in \\u escape");
                        }
                        ++it;
                    }
                    if (it == str.end() || *it != '}') {
                        ThrowFakeluaException("ReplaceEscapeChars failed, missing '}' in \\u escape");
                    }
                    ++it;
                    append_utf8(result, static_cast<uint32_t>(codepoint));
                } else switch (esc) {
                    case 'a':
                        result += '\a';
                        break;
                    case 'b':
                        result += '\b';
                        break;
                    case '\\':
                        result += '\\';
                        break;
                    case 'f':
                        result += '\f';
                        break;
                    case 'n':
                        result += '\n';
                        break;
                    case 'r':
                        result += '\r';
                        break;
                    case 't':
                        result += '\t';
                        break;
                    case 'v':
                        result += '\v';
                        break;
                    case '\"':
                        result += '\"';
                        break;
                    case '\'':
                        result += '\'';
                        break;
                    case 'z':
                        while (it != str.end() && std::isspace(static_cast<unsigned char>(*it))) {
                            ++it;
                        }
                        break;
                    default:
                        ThrowFakeluaException(std::format("ReplaceEscapeChars failed, invalid escape sequence \\{}", esc));
                        break;
                }
            }
        } else {
            result += *it;
            ++it;
        }
    }
    return result;
}

namespace {

bool IsAsciiDigit(char c) {
    return c >= '0' && c <= '9';
}

bool IsAsciiHexDigit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

}// namespace

bool IsNumber(const std::string_view &str) {
    size_t i = 0;
    const size_t n = str.size();
    if (i < n && (str[i] == '+' || str[i] == '-')) {
        ++i;
    }
    if (i >= n) {
        return false;
    }

    if (i + 1 < n && str[i] == '0' && (str[i + 1] == 'x' || str[i + 1] == 'X')) {
        i += 2;
        const size_t int_start = i;
        while (i < n && IsAsciiHexDigit(str[i])) {
            ++i;
        }
        if (i == int_start) {
            return false;
        }
        if (i < n && str[i] == '.') {
            ++i;
            const size_t frac_start = i;
            while (i < n && IsAsciiHexDigit(str[i])) {
                ++i;
            }
            if (i == frac_start) {
                return false;
            }
        }
        if (i < n && (str[i] == 'p' || str[i] == 'P')) {
            ++i;
            if (i < n && (str[i] == '+' || str[i] == '-')) {
                ++i;
            }
            const size_t exp_start = i;
            while (i < n && IsAsciiDigit(str[i])) {
                ++i;
            }
            if (i == exp_start) {
                return false;
            }
        }
        return i == n;
    }

    const size_t int_start = i;
    while (i < n && IsAsciiDigit(str[i])) {
        ++i;
    }
    if (i == int_start) {
        return false;
    }
    if (i < n && str[i] == '.') {
        ++i;
        const size_t frac_start = i;
        while (i < n && IsAsciiDigit(str[i])) {
            ++i;
        }
        if (i == frac_start) {
            return false;
        }
    }
    if (i < n && (str[i] == 'e' || str[i] == 'E')) {
        ++i;
        if (i < n && (str[i] == '+' || str[i] == '-')) {
            ++i;
        }
        const size_t exp_start = i;
        while (i < n && IsAsciiDigit(str[i])) {
            ++i;
        }
        if (i == exp_start) {
            return false;
        }
    }
    return i == n;
}

bool IsInteger(const std::string_view &str) {
    size_t i = 0;
    const size_t n = str.size();
    if (i < n && (str[i] == '+' || str[i] == '-')) {
        ++i;
    }
    if (i >= n) {
        return false;
    }

    if (i + 1 < n && str[i] == '0' && (str[i + 1] == 'x' || str[i + 1] == 'X')) {
        i += 2;
        const size_t start = i;
        while (i < n && IsAsciiHexDigit(str[i])) {
            ++i;
        }
        return i > start && i == n;
    }

    const size_t start = i;
    while (i < n && IsAsciiDigit(str[i])) {
        ++i;
    }
    return i > start && i == n;
}

namespace {

const char *SkipPlus(const char *first, const char *last) {
    if (first < last && *first == '+') {
        return first + 1;
    }
    return first;
}

bool ConsumeAll(flchar::from_chars_result r, const char *last) {
    return r.ec == std::errc{} && r.ptr == last;
}

}// namespace

bool TryParseInt64(const std::string_view &input, int64_t &out) {
    if (input.empty()) {
        return false;
    }
    const char *first = input.data();
    const char *last = first + input.size();
    first = SkipPlus(first, last);
    if (first >= last) {
        return false;
    }

    auto r = flchar::from_chars(first, last, out, 10);
    return ConsumeAll(r, last);
}

bool TryParseDouble(const std::string_view &input, double &out) {
    if (input.empty()) {
        return false;
    }
    const char *first = input.data();
    const char *last = first + input.size();
    first = SkipPlus(first, last);
    if (first >= last) {
        return false;
    }

    auto r = flchar::from_chars(first, last, out);
    if (!ConsumeAll(r, last)) {
        return false;
    }
    return std::isfinite(out);
}

int64_t ToInteger(const std::string_view &input) {
    int64_t result = 0;

    auto begin = input.begin();
    auto base = 10;
    bool negative = false;
    if (input.length() > 1) {
        if (input[0] == '+') {//+123
            begin += 1;
            if (input.length() > 3 && input[1] == '0' && (input[2] == 'x' || input[2] == 'X')) {// +0x123
                begin += 2;
                base = 16;
            }
        } else if (input.length() > 2) {
            if (input[0] == '0' && (input[1] == 'x' || input[1] == 'X')) {// 0x123
                begin += 2;
                base = 16;
            } else if (input.length() > 3 && input[0] == '-' && input[1] == '0' && (input[2] == 'x' || input[2] == 'X')) {// -0x123
                begin += 3;
                base = 16;
                negative = true;
            }
        }
    }

    const char *first = &*begin;
    const char *last = input.data() + input.size();
    if (first >= last) {
        ThrowFakeluaException(std::format("ToInteger failed, invalid argument: {}", input));
    }

    if (negative && base == 16) {
        // For negative hex, parse as unsigned so the magnitude 0x8000000000000000
        // (which is INT64_MIN) does not overflow a signed from_chars.
        uint64_t uval = 0;
        auto r = flchar::from_chars(first, last, uval, base);
        if (!ConsumeAll(r, last)) {
            if (r.ec == std::errc::result_out_of_range) {
                ThrowFakeluaException(std::format("ToInteger failed, result out of range: {}", input));
            }
            ThrowFakeluaException(std::format("ToInteger failed, invalid argument: {}", input));
        }
        if (uval > static_cast<uint64_t>(INT64_MAX) + 1ULL) {
            ThrowFakeluaException(std::format("ToInteger failed, result out of range: {}", input));
        }
        // Reinterpret as signed: -0x8000000000000000 == INT64_MIN is valid。
        // 直接 reinterpret 避免 -INT64_MIN 溢出（UB）。
        // uval 范围 [0, 2^63]，对应 int64 范围 [0, INT64_MIN]，全部合法。
        result = static_cast<int64_t>(uval);
        if (uval == static_cast<uint64_t>(INT64_MAX) + 1ULL) {
            result = INT64_MIN;// 唯一负值情况
        } else if (uval != 0) {
            result = -result;// 其他情况取负
        }
    } else {
        auto r = flchar::from_chars(first, last, result, base);
        if (!ConsumeAll(r, last)) {
            if (r.ec == std::errc::result_out_of_range) {
                ThrowFakeluaException(std::format("ToInteger failed, result out of range: {}", input));
            }
            ThrowFakeluaException(std::format("ToInteger failed, invalid argument: {}", input));
        }
    }

    return result;
}

double ToFloat(const std::string_view &input) {
    double result = 0;

    // Check for hex format prefix (0x or 0X)
    bool hex_format = false;
    bool negative = false;
    size_t prefix_len = 0;

    if (input.length() > 2) {
        if (input[0] == '0' && (input[1] == 'x' || input[1] == 'X')) {
            hex_format = true;
            prefix_len = 2;
        } else if (input[0] == '+' && input.length() > 3 && input[1] == '0' && (input[2] == 'x' || input[2] == 'X')) {
            hex_format = true;
            prefix_len = 3;// +0x prefix
        } else if (input[0] == '-' && input.length() > 3 && input[1] == '0' && (input[2] == 'x' || input[2] == 'X')) {
            hex_format = true;
            negative = true;
            prefix_len = 3;// -0x prefix
        }
    }

    const char *first = input.data();
    const char *last = first + input.size();

    if (hex_format) {
        if (bool is_hex_float = input.contains('.') || input.contains('p') || input.contains('P'); is_hex_float) {
            // Boost.Charconv 的 chars_format::hex 对小数点按 10 的幂缩放（0X12.3 → 29.1），
            // 与 C99/Lua 十六进制浮点（按 16 的幂，0X12.3 == 18.1875）不一致。改走 strtod。
            const std::string buf(input);
            char *end = nullptr;
            errno = 0;
            result = std::strtod(buf.c_str(), &end);
            if (end != buf.c_str() + buf.size()) {
                ThrowFakeluaException(std::format("ToFloat failed, invalid argument: {}", input));
            }
            if (errno == ERANGE) {
                ThrowFakeluaException(std::format("ToFloat failed, result out of range: {}", input));
            }
            negative = false;
        } else {
            // Hex integer without fractional part: strip prefix and parse as unsigned
            // to correctly handle values >= 0x8000000000000000 (e.g. 0xFFFFFFFFFFFFFFFF).
            const char *digits = input.data() + prefix_len;
            uint64_t uval = 0;
            auto r = flchar::from_chars(digits, last, uval, 16);
            if (!ConsumeAll(r, last)) {
                if (r.ec == std::errc::result_out_of_range) {
                    ThrowFakeluaException(std::format("ToFloat failed, result out of range: {}", input));
                }
                ThrowFakeluaException(std::format("ToFloat failed, invalid argument: {}", input));
            }
            result = static_cast<double>(uval);
        }
    } else {
        first = SkipPlus(first, last);
        auto r = flchar::from_chars(first, last, result);
        if (!ConsumeAll(r, last)) {
            if (r.ec == std::errc::result_out_of_range) {
                ThrowFakeluaException(std::format("ToFloat failed, result out of range: {}", input));
            }
            ThrowFakeluaException(std::format("ToFloat failed, invalid argument: {}", input));
        }
        negative = false;
        // from_chars already applied a leading minus; SkipPlus only dropped '+'.
        if (!input.empty() && input[0] == '-') {
            // already in result
        }
    }

    if (negative) {
        result = -result;
    }

    return result;
}

}// namespace fakelua
