// Hand-written Lua 5.4 lexer in FakeCC .cpp dialect.
package main;

// Token kinds (const int for cross-file visibility in FakeCC)
const int TK_EOF = 0;
const int TK_IDENT = 1;
const int TK_INT = 2;
const int TK_FLOAT = 3;
const int TK_STRING = 4;

// Keywords
const int TK_AND = 10;
const int TK_BREAK = 11;
const int TK_DO = 12;
const int TK_ELSE = 13;
const int TK_ELSEIF = 14;
const int TK_END = 15;
const int TK_FALSE = 16;
const int TK_FOR = 17;
const int TK_FUNCTION = 18;
const int TK_GOTO = 19;
const int TK_IF = 20;
const int TK_IN = 21;
const int TK_LOCAL = 22;
const int TK_NIL = 23;
const int TK_NOT = 24;
const int TK_OR = 25;
const int TK_REPEAT = 26;
const int TK_RETURN = 27;
const int TK_THEN = 28;
const int TK_TRUE = 29;
const int TK_UNTIL = 30;
const int TK_WHILE = 31;

// Multi-char operators
const int TK_IDIV = 40;     // //
const int TK_EQ = 41;       // ==
const int TK_NE = 42;       // ~=
const int TK_LE = 43;       // <=
const int TK_GE = 44;       // >=
const int TK_SHL = 45;      // <<
const int TK_SHR = 46;      // >>
const int TK_DBCOLON = 47;  // ::
const int TK_CONCAT = 48;   // ..
const int TK_DOTS = 49;     // ...

// Single-char tokens use their ASCII code (50..127 or char value)
// Note: ASCII punctuation codes are in 33..126, so to avoid collision with 10..49
// we offset single-char tokens by 256!
const int TK_CHAR_BASE = 256;

typedef struct Token {
    int kind;
    int line;
    const char *text;
    int text_len;
    int64_t ival;
    double fval;
} Token;

static bool lx_is_alpha(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool lx_is_digit(int c) {
    return c >= '0' && c <= '9';
}

static bool lx_is_xdigit(int c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int lx_hex_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}

static int lx_check_keyword(const char *s, int n) {
    if (n == 2) {
        if (memcmp(s, "do", 2) == 0) return TK_DO;
        if (memcmp(s, "if", 2) == 0) return TK_IF;
        if (memcmp(s, "in", 2) == 0) return TK_IN;
        if (memcmp(s, "or", 2) == 0) return TK_OR;
    } else if (n == 3) {
        if (memcmp(s, "and", 3) == 0) return TK_AND;
        if (memcmp(s, "end", 3) == 0) return TK_END;
        if (memcmp(s, "for", 3) == 0) return TK_FOR;
        if (memcmp(s, "nil", 3) == 0) return TK_NIL;
        if (memcmp(s, "not", 3) == 0) return TK_NOT;
    } else if (n == 4) {
        if (memcmp(s, "else", 4) == 0) return TK_ELSE;
        if (memcmp(s, "goto", 4) == 0) return TK_GOTO;
        if (memcmp(s, "then", 4) == 0) return TK_THEN;
        if (memcmp(s, "true", 4) == 0) return TK_TRUE;
    } else if (n == 5) {
        if (memcmp(s, "break", 5) == 0) return TK_BREAK;
        if (memcmp(s, "false", 5) == 0) return TK_FALSE;
        if (memcmp(s, "local", 5) == 0) return TK_LOCAL;
        if (memcmp(s, "until", 5) == 0) return TK_UNTIL;
        if (memcmp(s, "while", 5) == 0) return TK_WHILE;
    } else if (n == 6) {
        if (memcmp(s, "elseif", 6) == 0) return TK_ELSEIF;
        if (memcmp(s, "repeat", 6) == 0) return TK_REPEAT;
        if (memcmp(s, "return", 6) == 0) return TK_RETURN;
    } else if (n == 8) {
        if (memcmp(s, "function", 8) == 0) return TK_FUNCTION;
    }
    return TK_IDENT;
}

class Lexer {
public:
    const char *src;
    int len;
    int pos;
    int line;
    char err_msg[256];
    bool has_err;
    // Pool of heap-allocated strings owned by lexer for cleanup
    char **str_pool;
    int str_count;
    int str_cap;

    void init(const char *source, int source_len) {
        this->src = source;
        this->len = source_len;
        this->pos = 0;
        this->line = 1;
        this->err_msg[0] = 0;
        this->has_err = false;
        this->str_pool = (char **) 0;
        this->str_count = 0;
        this->str_cap = 0;
        // Skip optional UTF-8 BOM or Unix shebang
        if (this->len >= 3 && (unsigned char) this->src[0] == 0xEF &&
            (unsigned char) this->src[1] == 0xBB && (unsigned char) this->src[2] == 0xBF) {
            this->pos = 3;
        }
        if (this->pos < this->len && this->src[this->pos] == '#') {
            while (this->pos < this->len && this->src[this->pos] != '\n') this->pos++;
        }
    }

    void destroy() {
        for (int i = 0; i < this->str_count; ++i) {
            free(this->str_pool[i]);
        }
        if (this->str_pool) free(this->str_pool);
        this->str_pool = (char **) 0;
        this->str_count = 0;
        this->str_cap = 0;
    }

    char *alloc_str(const char *s, int n) {
        char *buf = (char *) malloc((size_t) n + 1);
        if (n > 0) memcpy(buf, s, (size_t) n);
        buf[n] = 0;
        if (this->str_count >= this->str_cap) {
            int ncap = this->str_cap == 0 ? 64 : this->str_cap * 2;
            this->str_pool = (char **) realloc(this->str_pool, (size_t) ncap * sizeof(char *));
            this->str_cap = ncap;
        }
        this->str_pool[this->str_count++] = buf;
        return buf;
    }

    void set_error(const char *msg) {
        if (!this->has_err) {
            this->has_err = true;
            snprintf(this->err_msg, sizeof(this->err_msg), "line %d: %s", this->line, msg);
        }
    }

    int peek(int offset) {
        int idx = this->pos + offset;
        if (idx < 0 || idx >= this->len) return -1;
        return (unsigned char) this->src[idx];
    }

    int advance() {
        if (this->pos >= this->len) return -1;
        int c = (unsigned char) this->src[this->pos++];
        if (c == '\n') this->line++;
        return c;
    }

    // Returns >= 0 if [===...=[ starts at current pos (advancing past opening), else -1
    int try_open_long_bracket() {
        if (this->peek(0) != '[') return -1;
        int eq = 0;
        while (this->peek(1 + eq) == '=') eq++;
        if (this->peek(1 + eq) != '[') return -1;
        this->pos += 2 + eq;
        return eq;
    }

    char *read_long_string(int eq, int *out_len) {
        // Lua skips an immediate newline after opening long bracket
        if (this->peek(0) == '\r') {
            this->advance();
            if (this->peek(0) == '\n') this->advance();
        } else if (this->peek(0) == '\n') {
            this->advance();
        }
        StrBuf sb;
        sb.init();
        while (this->pos < this->len) {
            if (this->peek(0) == ']') {
                int j = 0;
                while (j < eq && this->peek(1 + j) == '=') j++;
                if (j == eq && this->peek(1 + eq) == ']') {
                    this->pos += 2 + eq;
                    char *res = this->alloc_str(sb.data, (int) sb.len);
                    *out_len = (int) sb.len;
                    sb.destroy();
                    return res;
                }
            }
            int c = this->advance();
            if (c == '\r') {
                if (this->peek(0) == '\n') this->advance();
                sb.push_char('\n');
            } else {
                sb.push_char((char) c);
            }
        }
        sb.destroy();
        this->set_error("unfinished long string/comment");
        *out_len = 0;
        return this->alloc_str("", 0);
    }

    void skip_ws_and_comments() {
        while (this->pos < this->len) {
            int c = this->peek(0);
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
                this->advance();
            } else if (c == '-' && this->peek(1) == '-') {
                this->pos += 2;
                int eq = this->try_open_long_bracket();
                if (eq >= 0) {
                    int dummy_len = 0;
                    this->read_long_string(eq, &dummy_len);
                } else {
                    while (this->pos < this->len && this->peek(0) != '\n') this->advance();
                }
            } else {
                break;
            }
        }
    }

    char *read_short_string(int quote, int *out_len) {
        this->advance(); // skip opening quote
        StrBuf sb;
        sb.init();
        while (this->pos < this->len) {
            int c = this->advance();
            if (c == quote) {
                char *res = this->alloc_str(sb.data, (int) sb.len);
                *out_len = (int) sb.len;
                sb.destroy();
                return res;
            }
            if (c == '\n' || c == '\r') {
                sb.destroy();
                this->set_error("unfinished string");
                *out_len = 0;
                return this->alloc_str("", 0);
            }
            if (c == '\\') {
                int e = this->advance();
                if (e == 'a') sb.push_char('\a');
                else if (e == 'b') sb.push_char('\b');
                else if (e == 'f') sb.push_char('\f');
                else if (e == 'n') sb.push_char('\n');
                else if (e == 'r') sb.push_char('\r');
                else if (e == 't') sb.push_char('\t');
                else if (e == 'v') sb.push_char('\v');
                else if (e == '\\' || e == '"' || e == '\'') sb.push_char((char) e);
                else if (e == '\n') sb.push_char('\n');
                else if (e == '\r') {
                    if (this->peek(0) == '\n') this->advance();
                    sb.push_char('\n');
                } else if (e == 'z') {
                    while (this->pos < this->len) {
                        int w = this->peek(0);
                        if (w == ' ' || w == '\t' || w == '\n' || w == '\r' || w == '\f' || w == '\v') this->advance();
                        else break;
                    }
                } else if (e == 'x') {
                    int h1 = this->advance();
                    int h2 = this->advance();
                    if (!lx_is_xdigit(h1) || !lx_is_xdigit(h2)) {
                        this->set_error("invalid hex escape");
                    } else {
                        sb.push_char((char) ((lx_hex_val(h1) << 4) | lx_hex_val(h2)));
                    }
                } else if (e == 'u') {
                    if (this->advance() != '{') {
                        this->set_error("missing '{' in \\u escape");
                    } else {
                        uint32_t cp = 0;
                        while (this->pos < this->len && lx_is_xdigit(this->peek(0))) {
                            cp = (cp << 4) | (uint32_t) lx_hex_val(this->advance());
                        }
                        if (this->advance() != '}') this->set_error("missing '}' in \\u escape");
                        if (cp < 0x80u) {
                            sb.push_char((char) cp);
                        } else if (cp < 0x800u) {
                            sb.push_char((char) (0xC0u | (cp >> 6)));
                            sb.push_char((char) (0x80u | (cp & 0x3Fu)));
                        } else if (cp < 0x10000u) {
                            sb.push_char((char) (0xE0u | (cp >> 12)));
                            sb.push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
                            sb.push_char((char) (0x80u | (cp & 0x3Fu)));
                        } else if (cp < 0x200000u) {
                            sb.push_char((char) (0xF0u | (cp >> 18)));
                            sb.push_char((char) (0x80u | ((cp >> 12) & 0x3Fu)));
                            sb.push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
                            sb.push_char((char) (0x80u | (cp & 0x3Fu)));
                        } else if (cp < 0x4000000u) {
                            sb.push_char((char) (0xF8u | (cp >> 24)));
                            sb.push_char((char) (0x80u | ((cp >> 18) & 0x3Fu)));
                            sb.push_char((char) (0x80u | ((cp >> 12) & 0x3Fu)));
                            sb.push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
                            sb.push_char((char) (0x80u | (cp & 0x3Fu)));
                        } else {
                            sb.push_char((char) (0xFCu | ((cp >> 30) & 0x01u)));
                            sb.push_char((char) (0x80u | ((cp >> 24) & 0x3Fu)));
                            sb.push_char((char) (0x80u | ((cp >> 18) & 0x3Fu)));
                            sb.push_char((char) (0x80u | ((cp >> 12) & 0x3Fu)));
                            sb.push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
                            sb.push_char((char) (0x80u | (cp & 0x3Fu)));
                        }
                    }
                } else if (lx_is_digit(e)) {
                    int val = e - '0';
                    if (lx_is_digit(this->peek(0))) val = val * 10 + (this->advance() - '0');
                    if (lx_is_digit(this->peek(0))) val = val * 10 + (this->advance() - '0');
                    sb.push_char((char) val);
                } else {
                    sb.push_char((char) e);
                }
            } else {
                sb.push_char((char) c);
            }
        }
        sb.destroy();
        this->set_error("unfinished string");
        *out_len = 0;
        return this->alloc_str("", 0);
    }

    Token read_number(int tok_line) {
        Token t;
        memset(&t, 0, sizeof(Token));
        t.line = tok_line;
        int start = this->pos;
        bool is_hex = false;
        bool is_float = false;

        if (this->peek(0) == '0' && (this->peek(1) == 'x' || this->peek(1) == 'X')) {
            is_hex = true;
            this->pos += 2;
            while (lx_is_xdigit(this->peek(0))) this->advance();
            if (this->peek(0) == '.') {
                is_float = true;
                this->advance();
                while (lx_is_xdigit(this->peek(0))) this->advance();
            }
            if (this->peek(0) == 'p' || this->peek(0) == 'P') {
                is_float = true;
                this->advance();
                if (this->peek(0) == '+' || this->peek(0) == '-') this->advance();
                while (lx_is_digit(this->peek(0))) this->advance();
            }
        } else {
            while (lx_is_digit(this->peek(0))) this->advance();
            if (this->peek(0) == '.' && this->peek(1) != '.') {
                is_float = true;
                this->advance();
                while (lx_is_digit(this->peek(0))) this->advance();
            }
            if (this->peek(0) == 'e' || this->peek(0) == 'E') {
                is_float = true;
                this->advance();
                if (this->peek(0) == '+' || this->peek(0) == '-') this->advance();
                while (lx_is_digit(this->peek(0))) this->advance();
            }
        }

        int n = this->pos - start;
        char *buf = this->alloc_str(this->src + start, n);
        t.text = buf;
        t.text_len = n;
        if (is_float) {
            t.kind = TK_FLOAT;
            t.fval = strtod(buf, (char **) 0);
        } else if (is_hex) {
            t.kind = TK_INT;
            t.ival = (int64_t) strtoull(buf, (char **) 0, 16);
        } else {
            char *endp = (char *) 0;
            unsigned long long uv = strtoull(buf, &endp, 10);
            if (uv > 9223372036854775807ULL) {
                t.kind = TK_FLOAT;
                t.fval = strtod(buf, (char **) 0);
            } else {
                t.kind = TK_INT;
                t.ival = (int64_t) uv;
            }
        }
        return t;
    }

    Token next_token() {
        this->skip_ws_and_comments();
        Token t;
        memset(&t, 0, sizeof(Token));
        t.line = this->line;
        if (this->pos >= this->len) {
            t.kind = TK_EOF;
            return t;
        }
        int c = this->peek(0);

        if (lx_is_alpha(c)) {
            int start = this->pos;
            while (lx_is_alpha(this->peek(0)) || lx_is_digit(this->peek(0))) this->advance();
            int n = this->pos - start;
            char *s = this->alloc_str(this->src + start, n);
            t.kind = lx_check_keyword(s, n);
            t.text = s;
            t.text_len = n;
            return t;
        }

        if (lx_is_digit(c) || (c == '.' && lx_is_digit(this->peek(1)))) {
            return this->read_number(t.line);
        }

        if (c == '"' || c == '\'') {
            int slen = 0;
            t.kind = TK_STRING;
            t.text = this->read_short_string(c, &slen);
            t.text_len = slen;
            return t;
        }

        if (c == '[') {
            int eq = this->try_open_long_bracket();
            if (eq >= 0) {
                int slen = 0;
                t.kind = TK_STRING;
                t.text = this->read_long_string(eq, &slen);
                t.text_len = slen;
                return t;
            }
            this->advance();
            t.kind = TK_CHAR_BASE + '[';
            return t;
        }

        // Multi-char operators
        int c2 = this->peek(1);
        if (c == '/' && c2 == '/') { this->pos += 2; t.kind = TK_IDIV; return t; }
        if (c == '=' && c2 == '=') { this->pos += 2; t.kind = TK_EQ; return t; }
        if (c == '~' && c2 == '=') { this->pos += 2; t.kind = TK_NE; return t; }
        if (c == '<' && c2 == '=') { this->pos += 2; t.kind = TK_LE; return t; }
        if (c == '>' && c2 == '=') { this->pos += 2; t.kind = TK_GE; return t; }
        if (c == '<' && c2 == '<') { this->pos += 2; t.kind = TK_SHL; return t; }
        if (c == '>' && c2 == '>') { this->pos += 2; t.kind = TK_SHR; return t; }
        if (c == ':' && c2 == ':') { this->pos += 2; t.kind = TK_DBCOLON; return t; }
        if (c == '.' && c2 == '.') {
            if (this->peek(2) == '.') { this->pos += 3; t.kind = TK_DOTS; return t; }
            this->pos += 2; t.kind = TK_CONCAT; return t;
        }

        this->advance();
        t.kind = TK_CHAR_BASE + c;
        return t;
    }
};
