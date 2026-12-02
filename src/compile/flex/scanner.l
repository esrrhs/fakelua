%{
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include "compile/bison/parser.h"

#ifdef yyFlexLexer
#undef yyFlexLexer
#endif
#include "compile/my_flexer.h"

// https://westes.github.io/flex/manual/Cxx.html

// Give Flex the prototype of yylex we want ...
# define YY_DECL \
    yy::parser::symbol_type fakelua::MyFlexer::MyYylex()

%}

%{

#define FLEX_VERSION (YY_FLEX_MAJOR_VERSION * 100 + YY_FLEX_MINOR_VERSION)

%}

%option c++ noyywrap nounput noinput batch debug yylineno
%x SINGLE_LINE_COMMENT_STATE
%x MULTI_LINE_COMMENT_STATE

%{

%}

/* 短字符串里不能出现裸换行（\n 和 \r 都算），与 Lua 的 "unfinished string" 一致。
   需要跨行的内容用 [[ ]] / [=[ ]=] 长字符串或转义写法。 */
string1  \"(\\.|[^\"\\\n\r])*\"
string2  \'(\\.|[^'\\\n\r])*\'
string   {string1}|{string2}
name     [_a-zA-Z][_a-zA-Z0-9]*
newline  \r\n|\n\r|\r|\n
/* 字面量不带符号：Lua 把 +1 / -1 拆成一元运算符 + 无符号数字。
   若把 - 写进数字 token，x-1、1-1、x -1 都会变成 IDENT/NUMBER NUMBER，无法解析。
   支持前导/尾随小数点（.5、1.、0x.8、0x1.），内核模式下由 CheckKernelProfile 统一拒绝非整数。 */
num1     ([0-9]+(\.[0-9]*)?|\.[0-9]+)([eE][+-]?[0-9]+)?
num2     0[xX]([0-9a-fA-F]+(\.[0-9a-fA-F]*)?|\.[0-9a-fA-F]+)([pP][+-]?[0-9]+)?
number   {num1}|{num2}

%{
  // Code run each time a pattern is matched.
  # define YY_USER_ACTION  loc.columns (yyleng);
%}

%%

%{
  yy::location& loc = location_;
  // Code run each time yylex is called.
  loc.step ();

  auto peek_char = [&]() -> int {
      if ((yy_hold_char) != YY_END_OF_BUFFER_CHAR || (yy_c_buf_p) < &YY_CURRENT_BUFFER_LVALUE->yy_ch_buf[(yy_n_chars)]) {
          return static_cast<unsigned char>(yy_hold_char);
      }
      *(yy_c_buf_p) = (yy_hold_char);
      (yytext_ptr) = (yy_c_buf_p);
      ++(yy_c_buf_p);
      switch (yy_get_next_buffer()) {
          case EOB_ACT_LAST_MATCH:
              yyrestart(yyin);
              [[fallthrough]];
          case EOB_ACT_END_OF_FILE:
              return -1;
          case EOB_ACT_CONTINUE_SCAN:
              (yy_c_buf_p) = (yytext_ptr);
              (yy_hold_char) = *(yy_c_buf_p);
              *(yy_c_buf_p) = '\0';
              return static_cast<unsigned char>(yy_hold_char);
      }
      return -1;
  };

  auto advance_char = [&]() -> int {
      const int c = peek_char();
      if (c < 0) {
          return -1;
      }
      *(yy_c_buf_p) = '\0';
      (yy_hold_char) = *++(yy_c_buf_p);
      if (c == '\n') {
          ++yylineno;
      }
      return c;
  };

  auto scan_short_string = [&]() -> yy::parser::symbol_type {
      const char quote = yytext[0];
      loc.end = loc.begin;
      loc.columns(1);
      const yy::location start_loc = loc;
      yyless(1);

      std::string raw;
      raw.push_back(quote);
      for (;;) {
          const int c = advance_char();
          if (c < 0 || c == '\n' || c == '\r') {
              throw yy::parser::syntax_error(start_loc, "unfinished string");
          }
          if (c == static_cast<unsigned char>(quote)) {
              loc.columns(1);
              raw.push_back(quote);
              return yy::parser::make_STRING(raw, loc);
          }
          if (c == '\\') {
              loc.columns(1);
              const int esc = advance_char();
              if (esc < 0) {
                  throw yy::parser::syntax_error(start_loc, "unfinished string");
              }
              if (esc == '\n' || esc == '\r') {
                  const int next_nl = peek_char();
                  if ((next_nl == '\n' || next_nl == '\r') && next_nl != esc) {
                      advance_char();
                  }
                  loc.lines(1);
                  raw += "\\n";
              } else if (esc == 'z') {
                  loc.columns(1);
                  for (;;) {
                      const int w = peek_char();
                      if (w != ' ' && w != '\t' && w != '\f' && w != '\v' && w != '\n' && w != '\r') {
                          break;
                      }
                      advance_char();
                      if (w == '\n' || w == '\r') {
                          const int w2 = peek_char();
                          if ((w2 == '\n' || w2 == '\r') && w2 != w) {
                              advance_char();
                          }
                          loc.lines(1);
                      } else {
                          loc.columns(1);
                      }
                  }
              } else {
                  loc.columns(1);
                  raw.push_back('\\');
                  raw.push_back(static_cast<char>(esc));
              }
          } else {
              loc.columns(1);
              raw.push_back(static_cast<char>(c));
          }
      }
  };

  auto scan_long_string = [&](size_t level) -> yy::parser::symbol_type {
      const yy::location start_loc = loc;
      std::string raw;
      raw.push_back('[');
      raw.append(level, '=');
      raw.push_back('[');

      // Lua 5.4: ignore a single newline immediately following the opening long bracket.
      const int first = peek_char();
      if (first == '\n' || first == '\r') {
          advance_char();
          const int second = peek_char();
          if ((second == '\n' || second == '\r') && second != first) {
              advance_char();
          }
          loc.lines(1);
      }

      for (;;) {
          const int c = advance_char();
          if (c < 0) {
              throw yy::parser::syntax_error(start_loc, "unfinished long string");
          }
          if (c == '\n' || c == '\r') {
              const int next_nl = peek_char();
              if ((next_nl == '\n' || next_nl == '\r') && next_nl != c) {
                  advance_char();
              }
              loc.lines(1);
              raw.push_back('\n');
          } else if (c == ']') {
              loc.columns(1);
              size_t eq = 0;
              while (peek_char() == '=') {
                  advance_char();
                  loc.columns(1);
                  ++eq;
              }
              if (eq == level && peek_char() == ']') {
                  advance_char();
                  loc.columns(1);
                  raw.push_back(']');
                  raw.append(level, '=');
                  raw.push_back(']');
                  return yy::parser::make_STRING(raw, loc);
              }
              raw.push_back(']');
              raw.append(eq, '=');
          } else {
              loc.columns(1);
              raw.push_back(static_cast<char>(c));
          }
      }
  };
%}

    /* 长注释按 Lua 的长括号层级处理：--[[ 配 ]]，--[==[ 配 ]==]，层级不匹配的
       ]] 只是普通内容。传统的 --]] 收尾依然有效，因为其中的 ]] 就是 0 级闭括号。 */
"--"\[=*\[        { long_comment_level_ = static_cast<int>(yyleng) - 4; yy_push_state(MULTI_LINE_COMMENT_STATE); }
<MULTI_LINE_COMMENT_STATE>\]=*\]   {
    if (static_cast<int>(yyleng) - 2 == long_comment_level_) {
        yy_pop_state();
    } else {
        loc.end = loc.begin;
        loc.columns(1);
        yyless(1);
    }
}
<MULTI_LINE_COMMENT_STATE>{newline}   { loc.lines(1); loc.step(); }
<MULTI_LINE_COMMENT_STATE>.    { }
<MULTI_LINE_COMMENT_STATE><<EOF>>   { throw yy::parser::syntax_error(loc, "unfinished long comment"); }

"--"            { yy_push_state(SINGLE_LINE_COMMENT_STATE); }
<SINGLE_LINE_COMMENT_STATE>{newline}   { loc.lines(1); loc.step(); yy_pop_state(); }
<SINGLE_LINE_COMMENT_STATE>.    { }

[ \t]+          loc.step ();
{newline}       loc.lines(1); loc.step();

"%"             return yy::parser::make_MOD(loc);
"&"             return yy::parser::make_BITAND(loc);
"|"             return yy::parser::make_BITOR(loc);
"~"             return yy::parser::make_BITNOT(loc);
">"             return yy::parser::make_MORE(loc);
"<"             return yy::parser::make_LESS(loc);
"#"             return yy::parser::make_NUMBER_SIGN(loc);
"^"             return yy::parser::make_POW(loc);
";"             return yy::parser::make_SEMICOLON(loc);
":"             return yy::parser::make_COLON(loc);
","             return yy::parser::make_COMMA(loc);
"."             return yy::parser::make_DOT(loc);
".."            return yy::parser::make_CONCAT(loc);
"..."           return yy::parser::make_VAR_PARAMS(loc);
"=="            return yy::parser::make_EQUAL(loc);
">="            return yy::parser::make_MORE_EQUAL(loc);
"<="            return yy::parser::make_LESS_EQUAL(loc);
"~="            return yy::parser::make_NOT_EQUAL(loc);
"<<"            return yy::parser::make_LEFT_SHIFT(loc);
">>"            return yy::parser::make_RIGHT_SHIFT(loc);
"::"            return yy::parser::make_GOTO_TAG(loc);
"="             return yy::parser::make_ASSIGN(loc);
"-"             return yy::parser::make_MINUS(loc);
"+"             return yy::parser::make_PLUS(loc);
"*"             return yy::parser::make_STAR(loc);
"/"             return yy::parser::make_SLASH(loc);
"("             return yy::parser::make_LPAREN(loc);
")"             return yy::parser::make_RPAREN(loc);
"{"             return yy::parser::make_LCURLY(loc);
"}"             return yy::parser::make_RCURLY(loc);
"["             return yy::parser::make_LSQUARE(loc);
"]"             return yy::parser::make_RSQUARE(loc);
"and"           return yy::parser::make_AND(loc);
"break"         return yy::parser::make_BREAK(loc);
"continue"      return yy::parser::make_CONTINUE(loc);
"do"            return yy::parser::make_DO(loc);
"else"          return yy::parser::make_ELSE(loc);
"elseif"        return yy::parser::make_ELSEIF(loc);
"end"           return yy::parser::make_END(loc);
"false"         return yy::parser::make_FALSES(loc);
"for"           return yy::parser::make_FOR(loc);
"function"      return yy::parser::make_FUNCTION(loc);
"goto"          return yy::parser::make_GOTO(loc);
"if"            return yy::parser::make_IF(loc);
"in"            return yy::parser::make_IN(loc);
"local"         return yy::parser::make_LOCAL(loc);
"nil"           return yy::parser::make_NIL(loc);
"not"           return yy::parser::make_NOT(loc);
"or"            return yy::parser::make_OR(loc);
"repeat"        return yy::parser::make_REPEAT(loc);
"return"        return yy::parser::make_RETURN(loc);
"then"          return yy::parser::make_THEN(loc);
"true"          return yy::parser::make_TRUE(loc);
"until"         return yy::parser::make_UNTIL(loc);
"while"         return yy::parser::make_WHILE(loc);
"//"            return yy::parser::make_DOUBLE_SLASH(loc);

{number}        return yy::parser::make_NUMBER(yytext, loc);

    /* Lua 读数字时会把紧跟其后的字母、数字和点一起吞掉再做校验，所以 3and、1local、
       5..2 都是 "malformed number"。这条规则必须排在 {number} 之后：等长时 flex 取
       靠前的规则，于是 0x1f、1e2 这类合法写法仍走 {number}。 */
{number}[0-9a-zA-Z_.]   { throw yy::parser::syntax_error(loc, "malformed number near '" + std::string(yytext) + "'"); }

{name}          return yy::parser::make_IDENTIFIER(yytext, loc);

\[=*\[          { return scan_long_string(static_cast<size_t>(yyleng) - 2); }

{string}        { return scan_short_string(); }

    /* A quote reaches this fallback when a short string contains escaped newlines or is unfinished. */
[\"']          { return scan_short_string(); }

.               { throw yy::parser::syntax_error(loc, "invalid character: [" + std::string(yytext) + "]"); }

<<EOF>>         return yy::parser::symbol_type(static_cast<yy::parser::token::yytokentype>(0), loc);

%%
