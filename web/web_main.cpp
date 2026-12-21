// fakelua_web: run Lua snippets in the browser through either the bytecode
// interpreter (JIT_INTERP) or the browser-side clang.wasm JIT (JIT_WASM):
// generated C is compiled to a guest wasm image in the page and attached via
// flweb_attach_jit. The native TCC/GCC JIT backends are not compiled for
// Emscripten; see the __EMSCRIPTEN__ guards in the core.
//
// JS side calls flweb_eval(source) via Module.ccall and receives the captured
// stdout (print) plus any compile/runtime error as a UTF-8 C string.
//
// Execution model (FakeLua dialect):
//   * A translation unit's file level only accepts local definitions and
//     `function name()` definitions; top-level call/loop/if statements are
//     rejected by the semantic analyser.
//   * File-level named functions are registered as VM globals and persist
//     across CompileString calls on the same State (the native "define then
//     Call by name" workflow).
//   * Arbitrary imperative statements are legal inside a function body.
// So each snippet is first compiled verbatim (so pure definitions register
// durable globals); if that is rejected as a file-level statement error, the
// snippet is wrapped in an IIFE assigned to a file-level local, and line
// leading `function name()` declarations are rewritten to `local function
// name()` (nested named-function statements are illegal in this dialect).

#include "fakelua.h"
#include "var/var.h"
#include "state/state.h"
#include "jit/code_binding.h"
#include "jit/jit_common.h"
#include "jit/vm_function.h"
#include "compile/compile_common.h"
#include "interp/func_proto.h"
#include "interp/opcode.h"

#include <emscripten.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <exception>
#include <memory>
#include <string>
#include <string_view>

// Defined in src/jit/vm.cpp; same entry the generated C calls by name.
// Declared at file scope because linkage specifications cannot nest in a body.
extern "C" fakelua::CVar FakeluaCallByName(fakelua::State *, int, const char *, int, ...);

namespace {

fakelua::State *g_state = nullptr;
std::string g_output;
// Return buffer for flweb_generate_c ("OK\n<tu>" / "ERROR\n<msg>").
std::string g_c_result;
// Return buffer for flweb_generate_bytecode ("OK\n<listing>" / "ERROR\n<msg>").
std::string g_bc_result;

// The actual guest code lives in a JS-owned WebAssembly.Instance that shares
// this module's linear memory and indirect function table. There is no
// native code page for C++ to own; this handle only participates in the
// VmFunction lifetime contract (the JS side keeps the instance alive for the
// lifetime of the page/state).
class WasmJitHandle final : public fakelua::JITHandle {};

// Mirror the spacing behaviour of the built-in print (tab-separated args,
// newline at the end), but buffer the result for the page instead of writing
// to stdout.
fakelua::CVar WebPrint(fakelua::State *s, fakelua::CVar *args, int argc) {
    for (int i = 0; i < argc; ++i) {
        if (i != 0) {
            g_output.push_back('\t');
        }
        g_output += fakelua::AsVar(args[i]).ToString(false, false);
    }
    g_output.push_back('\n');
    return fakelua::inter::NativeToFakeluaNil(s);
}

fakelua::State *EnsureState() {
    if (g_state != nullptr) {
        return g_state;
    }
    fakelua::StateConfig cfg;
    // Errors are returned to the page through flweb_eval; keep the devtools
    // console free of expected semantic/runtime diagnostics.
    cfg.log_level = fakelua::LogLevel::Off;
    g_state = fakelua::FakeluaNewState(cfg);
    fakelua::RegisterNativeFunction(g_state, "print", 0, /*is_vararg=*/true, &WebPrint);
    return g_state;
}

fakelua::CompileConfig MakeCompileConfig() {
    fakelua::CompileConfig cfg;
    cfg.debug_mode = false;
    // Interpreter stays enabled; the native-code JITs are unavailable and the
    // WASM backend has no in-host compiler (its image is attached separately).
    cfg.disable_jit[fakelua::JIT_TCC] = true;
    cfg.disable_jit[fakelua::JIT_GCC] = true;
    cfg.disable_jit[fakelua::JIT_WASM] = true;
    return cfg;
}

// Compile (which also runs the unit's synthesized __fakelua_init) and report
// success/failure without letting C++ exceptions cross the wasm boundary.
bool TryCompile(fakelua::State *s, const std::string &code, std::string &error_out) {
    try {
        fakelua::CompileString(s, code, MakeCompileConfig());
        return true;
    } catch (const std::exception &e) {
        error_out = e.what();
        return false;
    } catch (...) {
        error_out = "unknown C++ exception";
        return false;
    }
}

// Compile in AOT record-only mode and fetch the complete generated C
// translation unit. No synthesized init function is executed in AOT mode;
// the caller (browser-side C->wasm JIT) is responsible for loading it.
bool TryGenerateC(fakelua::State *s, const std::string &code, std::string &c_out,
                  std::string &error_out) {
    fakelua::CompileConfig cfg;
    cfg.debug_mode = false;
    cfg.record_c_code = true;
    cfg.aot_mode = true;
    // All in-host JIT backends off; we only want the generated source. The
    // browser compiles it as the JIT_WASM backend out of process.
    cfg.disable_jit[fakelua::JIT_TCC] = true;
    cfg.disable_jit[fakelua::JIT_GCC] = true;
    cfg.disable_jit[fakelua::JIT_INTERP] = true;
    cfg.disable_jit[fakelua::JIT_WASM] = true;
    try {
        fakelua::CompileString(s, code, cfg);
    } catch (const std::exception &e) {
        error_out = e.what();
        return false;
    } catch (...) {
        error_out = "unknown C++ exception";
        return false;
    }
    c_out = fakelua::GetLastGeneratedCCode(s);
    if (c_out.empty()) {
        c_out = fakelua::GetLastRecordedCCode(s);
    }
    if (c_out.empty()) {
        error_out = "compiler returned empty C code";
        return false;
    }
    return true;
}

// Rewrite line-leading named function declarations:
//     function foo(a, b)   ->   local function foo(a, b)
// Only the strict line-leading form (indentation allowed), a simple
// identifier and an opening parameter list is rewritten, so anonymous
// function expressions (`local f = function() ...`) and dotted/method names
// (`function t.foo()` / `function t:m()`) are left untouched.
std::string RewriteLineLeadingNamedFunctions(const std::string &src) {
    std::string out;
    out.reserve(src.size() + 32);

    size_t line_start = 0;
    while (line_start <= src.size()) {
        const size_t nl = src.find('\n', line_start);
        const size_t line_end = (nl == std::string::npos) ? src.size() : nl;

        std::string line = src.substr(line_start, line_end - line_start);
        const size_t p = line.find_first_not_of(" \t");
        if (p != std::string::npos && line.compare(p, 8, "function") == 0) {
            size_t q = p + 8;
            while (q < line.size() && (line[q] == ' ' || line[q] == '\t')) {
                ++q;
            }
            const size_t id_start = q;
            if (q < line.size() &&
                (std::isalpha(static_cast<unsigned char>(line[q])) || line[q] == '_')) {
                ++q;
                while (q < line.size() &&
                       (std::isalnum(static_cast<unsigned char>(line[q])) || line[q] == '_')) {
                    ++q;
                }
                if (q > id_start) {
                    size_t r = q;
                    while (r < line.size() && (line[r] == ' ' || line[r] == '\t')) {
                        ++r;
                    }
                    if (r < line.size() && line[r] == '(') {
                        line.insert(p, "local ");
                    }
                }
            }
        }

        out += line;
        if (nl == std::string::npos) {
            break;
        }
        out.push_back('\n');
        line_start = nl + 1;
    }
    return out;
}

// Put arbitrary statements into a function body while keeping the file level
// legal: a single file-level local whose initializer is an IIFE.
std::string WrapInIife(const std::string &body) {
    std::string wrapped;
    wrapped += "local __flweb_result = (function()\n";
    wrapped += body;
    if (body.empty() || body.back() != '\n') {
        wrapped.push_back('\n');
    }
    wrapped += "end)()\n";
    return wrapped;
}

// Pick the diagnostic to show when every dialect-normalization attempt failed.
// The verbatim attempt is rejected with "unsupported file-level statement" for
// any ordinary imperative snippet; that rejection only means the snippet needs
// the IIFE wrapper, so the wrapped attempt's diagnostic (for example an unknown
// variable, or a function missing after reset) is the meaningful one. Any other
// verbatim diagnostic, such as a syntax error in the user's own source, is
// reported as-is instead of secondary errors from the wrapped retries.
std::string SelectReportedError(const std::string &verbatim_error, const std::string &wrapped_error) {
    constexpr std::string_view kFileLevelRejection = "unsupported file-level statement";
    if (verbatim_error.find(kFileLevelRejection) != std::string::npos && !wrapped_error.empty()) {
        return wrapped_error;
    }
    return verbatim_error;
}


// Playground entry convention: a snippet written in the standard FakeLua style
// (file-level "function name()" definitions, including "function main()") only
// registers its functions when compiled, exactly like a native translation
// unit. So that pressing Run on such a snippet actually executes it, the page
// calls the global main once after a successful verbatim compile, when the
// snippet itself defines a file-level "function main". Snippets that went
// through the IIFE wrapper already ran their top-level statements (including an
// explicit main() call), so they never reach this path.
bool DefinesFileLevelMain(const std::string &src) {
    size_t line_start = 0;
    while (line_start <= src.size()) {
        const size_t nl = src.find('\n', line_start);
        size_t line_end = (nl == std::string::npos) ? src.size() : nl;
        // Tolerate CRLF line endings (e.g. source pasted from Windows).
        if (line_end > line_start && src[line_end - 1] == '\r') {
            --line_end;
        }
        size_t p = line_start;
        // Tolerate a UTF-8 BOM at the very beginning of the snippet.
        if (line_start == 0 && src.compare(0, 3, "\xEF\xBB\xBF") == 0) {
            p = 3;
        }
        while (p < line_end && (src[p] == ' ' || src[p] == '\t')) {
            ++p;
        }
        // Tolerate a leading block comment on the same line, e.g.
        // "--[[ entry ]] function main()".
        while (src.compare(p, 4, "--[[") == 0) {
            const size_t close = src.find("]]", p + 4);
            if (close == std::string::npos || close + 2 > line_end) {
                break;
            }
            p = close + 2;
            while (p < line_end && (src[p] == ' ' || src[p] == '\t')) {
                ++p;
            }
        }
        // "function" must start the line (a leading "local function main" is
        // not a global entry point).
        if (src.compare(p, 8, "function") == 0 && p + 8 < line_end &&
            (src[p + 8] == ' ' || src[p + 8] == '\t')) {
            size_t q = p + 8;
            while (q < line_end && (src[q] == ' ' || src[q] == '\t')) {
                ++q;
            }
            if (src.compare(q, 4, "main") == 0) {
                size_t r = q + 4;
                while (r < line_end && (src[r] == ' ' || src[r] == '\t')) {
                    ++r;
                }
                if (r < line_end && src[r] == '(') {
                    return true;
                }
            }
        }
        if (nl == std::string::npos) {
            break;
        }
        line_start = nl + 1;
    }
    return false;
}

// Call the registered global main on the given backend and append a runtime
// error (if any) to the captured output, mirroring what the chunk initializer
// does for runtime errors raised by wrapped snippets.
void RunMainEntry(fakelua::State *s, fakelua::JITType jt) {
    if (s->GetVM().FindFunction("main") == nullptr) {
        return;
    }
    try {
        fakelua::State::ConstAllocScope const_alloc(s);
        FakeluaCallByName(s, static_cast<int>(jt), "main", 0);
    } catch (const std::exception &e) {
        g_output += "[error] ";
        g_output += e.what();
        g_output.push_back('\n');
    } catch (...) {
        g_output += "[error] unknown C++ exception while calling main\n";
    }
}

// ---------------------------------------------------------------------------
// Bytecode listing (flweb_generate_bytecode)
// ---------------------------------------------------------------------------

const char *const kOpNames[] = {
#define FAKELUA_WEB_OP_NAME(name) #name,
    FAKELUA_FOR_EACH_OP(FAKELUA_WEB_OP_NAME)
#undef FAKELUA_WEB_OP_NAME
};

std::string OpName(fakelua::Op op) {
    const auto idx = static_cast<size_t>(op);
    if (idx < sizeof(kOpNames) / sizeof(kOpNames[0])) {
        return kOpNames[idx];
    }
    return std::format("OP_{}", idx);
}

// Quote a string constant the way Lua source would spell it.
std::string QuoteLuaString(std::string_view sv) {
    std::string out = "\"";
    for (const unsigned char ch: sv) {
        switch (ch) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (ch < 0x20 || ch == 0x7f) {
                    out += std::format("\\{:03}", static_cast<int>(ch));
                } else {
                    out.push_back(static_cast<char>(ch));
                }
        }
    }
    out.push_back('"');
    return out;
}

std::string FormatConstant(const fakelua::CVar &c) {
    const fakelua::Var &v = fakelua::AsVar(c);
    switch (v.Type()) {
        case fakelua::VarType::String:
        case fakelua::VarType::StringId:
            return QuoteLuaString(v.ToString(false, false));
        default:
            return v.ToString(true, false);
    }
}

std::string ConstName(const fakelua::FuncProto &p, int32_t k) {
    if (k >= 0 && static_cast<size_t>(k) < p.constants.size()) {
        return fakelua::AsVar(p.constants[static_cast<size_t>(k)]).ToString(false, false);
    }
    return "?";
}

std::string ConstantRef(const fakelua::FuncProto &p, int32_t k) {
    std::string out = std::format("K{}", k);
    if (k >= 0 && static_cast<size_t>(k) < p.constants.size()) {
        out += " ; " + FormatConstant(p.constants[static_cast<size_t>(k)]);
    }
    return out;
}

// Jump operands are relative to the instruction following the jump.
std::string JumpTarget(size_t pc, int32_t sbx) {
    const long long target = static_cast<long long>(pc) + 1 + sbx;
    return std::format("-> {} ({}{})", target, sbx >= 0 ? "+" : "", sbx);
}

std::string ArgRange(int start, int count) {
    if (count <= 0) {
        return "no args";
    }
    if (count == 1) {
        return std::format("R{}", start);
    }
    return std::format("R{}..R{}", start, start + count - 1);
}

std::string FormatOperands(const fakelua::FuncProto &p, size_t pc) {
    using fakelua::Op;
    const fakelua::Inst &i = p.code[pc];
    const int a = i.a, b = i.b, c = i.c;
    const int32_t x = i.sbx;
    const std::string results = (c & 1) != 0 ? "single" : "multi";
    switch (i.op) {
        case Op::MOVE:
            return std::format("R{} := R{}", a, b);
        case Op::LOADK:
            return std::format("R{} := {}", a, ConstantRef(p, x));
        case Op::LOADNIL:
            return std::format("R{} := nil", a);
        case Op::LOADBOOL:
            return std::format("R{} := {}", a, b != 0 ? "true" : "false");
        case Op::GETGLOBAL:
            return std::format("R{} := G[{}]", a, QuoteLuaString(ConstName(p, x)));
        case Op::SETGLOBAL:
            return std::format("G[{}] := R{}", QuoteLuaString(ConstName(p, x)), a);
        case Op::GETUPVAL:
            return std::format("R{} := UV{}", a, b);
        case Op::SETUPVAL:
            return std::format("UV{} := R{}", b, a);
        case Op::GETTABLE:
            return std::format("R{} := R{}[R{}]", a, b, c);
        case Op::SETTABLE:
            return std::format("R{}[R{}] := R{}", a, b, c);
        case Op::NEWTABLE:
            return std::format("R{} := {{}}", a);
        case Op::NEWBOX:
            return std::format("box R{}", a);
        case Op::ADD:
            return std::format("R{} := R{} + R{}", a, b, c);
        case Op::SUB:
            return std::format("R{} := R{} - R{}", a, b, c);
        case Op::MUL:
            return std::format("R{} := R{} * R{}", a, b, c);
        case Op::DIV:
            return std::format("R{} := R{} / R{}", a, b, c);
        case Op::IDIV:
            return std::format("R{} := R{} // R{}", a, b, c);
        case Op::MOD:
            return std::format("R{} := R{} % R{}", a, b, c);
        case Op::POW:
            return std::format("R{} := R{} ^ R{}", a, b, c);
        case Op::BAND:
            return std::format("R{} := R{} & R{}", a, b, c);
        case Op::BXOR:
            return std::format("R{} := R{} ~ R{}", a, b, c);
        case Op::BOR:
            return std::format("R{} := R{} | R{}", a, b, c);
        case Op::SHL:
            return std::format("R{} := R{} << R{}", a, b, c);
        case Op::SHR:
            return std::format("R{} := R{} >> R{}", a, b, c);
        case Op::CONCAT:
            return std::format("R{} := R{} .. R{}", a, b, c);
        case Op::UNM:
            return std::format("R{} := -R{}", a, b);
        case Op::NOT:
            return std::format("R{} := not R{}", a, b);
        case Op::LEN:
            return std::format("R{} := #R{}", a, b);
        case Op::BNOT:
            return std::format("R{} := ~R{}", a, b);
        case Op::EQ:
            return std::format("R{} := (R{} == R{})", a, b, c);
        case Op::LT:
            return std::format("R{} := (R{} < R{})", a, b, c);
        case Op::LE:
            return std::format("R{} := (R{} <= R{})", a, b, c);
        case Op::TESTJMP:
            return std::format("if {}R{} then {}", b != 0 ? "" : "not ", a, JumpTarget(pc, x));
        case Op::JMP:
            return JumpTarget(pc, x);
        case Op::CALL:
            return std::format("R{} := call R{}({}) ; results: {}", a, a, ArgRange(a + 1, b),
                               c == 1 ? "single" : "multi");
        case Op::CALLNAME: {
            std::string flags;
            if ((c & fakelua::kCallLocalUnit) != 0) {
                flags += " ; local unit function";
            }
            return std::format("R{} := call {}({}) ; results: {}{}", a, ConstName(p, x),
                               ArgRange(a, b), results, flags);
        }
        case Op::TAIL:
            return std::format("tail-call R{}({}){}", a, ArgRange(a + 1, b),
                               c == fakelua::kTailSelfExact ? " ; self" : "");
        case Op::TAILNAME: {
            std::string flags;
            if (c == fakelua::kTailSelfExact) {
                flags += " ; self";
            }
            if ((c & fakelua::kCallLocalUnit) != 0) {
                flags += " ; local unit function";
            }
            return std::format("tail-call {}({}){}", ConstName(p, x), ArgRange(a, b), flags);
        }
        case Op::RETURN:
            return std::format("return R{}{}", a, b == 0 ? " (multi)" : "");
        case Op::CLOSURE: {
            std::string child = "?";
            if (x >= 0 && static_cast<size_t>(x) < p.child_protos.size() &&
                p.child_protos[static_cast<size_t>(x)] != nullptr) {
                child = p.child_protos[static_cast<size_t>(x)]->name;
            }
            return std::format("R{} := closure child[{}] {}", a, x, child);
        }
        case Op::SETLIST:
            return std::format("R{}[{}..] := multi R{}", a, x, c);
        case Op::TABENT:
            return std::format("R{}, R{} := entry #R{} of R{}", b, c, x, a);
        case Op::TABCOUNT:
            return std::format("R{} := #entries R{}", a, b);
        case Op::UNBOX:
            return std::format("R{} := R{}[{}]", a, b, c);
        case Op::MAKEMULTI:
            return std::format("R{} := multi({})", a, ArgRange(a, b));
        case Op::COMBINE:
            return std::format("R{} := combine({}, R{})", a, ArgRange(a, b), a + b);
        case Op::THROW:
            return std::format("throw {}", ConstantRef(p, x));
        case Op::FORPREP:
            return std::format("for prep R{} (limit R{}, step R{}, var R{}) {}", a, a + 1, a + 2,
                               a + 3, JumpTarget(pc, x));
        case Op::FORLOOP:
            return std::format("for loop R{} {}", a, JumpTarget(pc, x));
        case Op::STRMETHOD: {
            std::string flags = results;
            if ((c & fakelua::kStrMethodTail) != 0) {
                flags += ", tail";
            }
            return std::format("R{} := string method {}.{}({}) ; results: {}", a, ConstName(p, x),
                               ConstName(p, x + 1), ArgRange(a, b), flags);
        }
        default:
            return std::format("A={} B={} C={} sBx={}", a, b, c, x);
    }
}

void DumpProto(std::string &out, const fakelua::InterpUnit &unit, size_t index,
               const fakelua::FuncProto &p) {
    const bool is_init = unit.init_proto == &p;
    out += std::format("== proto #{} {}{} ==\n", index, p.name.empty() ? "<anonymous>" : p.name,
                       is_init ? "  (chunk initializer, runs at compile time)" : "");
    out += std::format("params: {}{}   registers: {}   captured locals (boxes): {}\n", p.param_count,
                       p.is_vararg ? " + ..." : "", p.max_stack, p.uses_boxes ? "yes" : "no");

    out += std::format("upvalues ({}):", p.upvalues.size());
    for (size_t u = 0; u < p.upvalues.size(); ++u) {
        out += std::format(" UV{}={}:{}", u, p.upvalues[u].in_stack ? "parent-reg" : "parent-uv",
                           p.upvalues[u].idx);
    }
    out.push_back('\n');

    if (!p.child_protos.empty()) {
        out += std::format("children ({}):", p.child_protos.size());
        for (size_t ch = 0; ch < p.child_protos.size(); ++ch) {
            const fakelua::FuncProto *cp = p.child_protos[ch];
            out += std::format(" [{}]={}", ch, cp ? cp->name : "?");
        }
        out.push_back('\n');
    }

    out += std::format("constants ({}):\n", p.constants.size());
    for (size_t k = 0; k < p.constants.size(); ++k) {
        out += std::format("  K{:<4} {}\n", k, FormatConstant(p.constants[k]));
    }

    out += std::format("instructions ({}):\n", p.code.size());
    out += "    pc  line  opcode     operands\n";
    for (size_t pc = 0; pc < p.code.size(); ++pc) {
        const int line = pc < p.lineinfo.size() ? p.lineinfo[pc] : 0;
        const std::string line_text = line > 0 ? std::to_string(line) : "-";
        out += std::format("  {:>4}  {:>4}  {:<10} {}\n", pc, line_text, OpName(p.code[pc].op),
                           FormatOperands(p, pc));
    }
    out.push_back('\n');
}

std::string DumpUnit(const fakelua::InterpUnit &unit) {
    std::string out = "; FakeLua bytecode listing (JIT_INTERP)\n";
    out += std::format("; protos: {}", unit.protos.size());
    out += "\n";
    if (!unit.globals.empty()) {
        std::vector<std::string> names;
        names.reserve(unit.globals.size());
        for (const auto &[name, value]: unit.globals) {
            (void) value;
            names.emplace_back(name);
        }
        std::sort(names.begin(), names.end());
        out += "; file-level locals:";
        for (const auto &n: names) {
            out += " " + n;
        }
        out.push_back('\n');
    }
    out.push_back('\n');
    for (size_t i = 0; i < unit.protos.size(); ++i) {
        if (unit.protos[i]) {
            DumpProto(out, unit, i, *unit.protos[i]);
        }
    }
    return out;
}

// Compile on the given state with only the interpreter backend enabled and
// return the compiled unit through the registered __fakelua_init handle.
bool TryCompileBytecode(fakelua::State *s, const std::string &code, std::string &listing_out,
                        std::string &error_out) {
    fakelua::CompileConfig cfg;
    cfg.debug_mode = false;
    cfg.disable_jit[fakelua::JIT_TCC] = true;
    cfg.disable_jit[fakelua::JIT_GCC] = true;
    cfg.disable_jit[fakelua::JIT_WASM] = true;
    try {
        fakelua::CompileString(s, code, cfg);
    } catch (const std::exception &e) {
        error_out = e.what();
        return false;
    } catch (...) {
        error_out = "unknown C++ exception";
        return false;
    }
    const fakelua::VmFunction init = s->GetVM().GetFunction(fakelua::kInitFunctionName);
    const fakelua::JITHandlePtr handle = init.GetHandle(fakelua::JIT_INTERP);
    const auto *unit = dynamic_cast<const fakelua::InterpUnit *>(handle.get());
    if (unit == nullptr) {
        error_out = "interpreter bytecode unit not found after compilation";
        return false;
    }
    listing_out = DumpUnit(*unit);
    return true;
}

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE
const char *flweb_eval(const char *source) {
    g_output.clear();
    if (source == nullptr) {
        g_output = "[host] null source\n";
        return g_output.c_str();
    }

    fakelua::State *s = EnsureState();

    // 1) Verbatim native translation unit. Pure top-level definitions are
    //    accepted here and named functions become durable VM globals.
    std::string error;
    if (TryCompile(s, source, error)) {
        if (DefinesFileLevelMain(source)) {
            RunMainEntry(s, fakelua::JIT_INTERP);
        }
        return g_output.c_str();
    }
    // Diagnostic of the user's original source; see SelectReportedError for
    // when it is preferred over the wrapped retry's diagnostic.
    const std::string verbatim_error = error;

    // 2) Imperative/mixed snippet: IIFE wrapper plus declaration rewrite.
    const std::string wrapped = WrapInIife(RewriteLineLeadingNamedFunctions(source));
    g_output.clear();
    if (TryCompile(s, wrapped, error)) {
        return g_output.c_str();
    }
    const std::string wrapped_error = error;

    // 3) Safety net: IIFE wrapper without rewriting, in case the conservative
    //    line rewrite touched something it should not have.
    const std::string wrapped_original = WrapInIife(source);
    g_output.clear();
    if (TryCompile(s, wrapped_original, error)) {
        return g_output.c_str();
    }

    g_output += "[error] ";
    g_output += SelectReportedError(verbatim_error, wrapped_error);
    g_output.push_back('\n');
    return g_output.c_str();
}

// JIT front-end: compile Lua to the complete generated C translation unit
// (AOT record mode) without executing it. Returns a pointer to a process-
// local buffer using the line protocol "OK\n<c source>" or "ERROR\n<msg>".
// The pointer is valid until the next call to this function.
EMSCRIPTEN_KEEPALIVE
const char *flweb_generate_c(const char *source) {
    g_c_result.clear();
    if (source == nullptr) {
        g_c_result = "ERROR\nnull source\n";
        return g_c_result.c_str();
    }

    fakelua::State *s = EnsureState();

    // Same dialect normalization ladder as flweb_eval, but record-only.
    const std::string attempts[3] = {
        source,
        WrapInIife(RewriteLineLeadingNamedFunctions(source)),
        WrapInIife(source),
    };

    std::string first_error;
    std::string wrapped_error;
    for (size_t i = 0; i < 3; ++i) {
        const std::string &attempt = attempts[i];
        std::string c_code;
        std::string attempt_error;
        if (TryGenerateC(s, attempt, c_code, attempt_error)) {
            g_c_result.reserve(c_code.size() + 4);
            g_c_result = "OK\n";
            g_c_result += c_code;
            return g_c_result.c_str();
        }
        // Keep the verbatim and wrapped diagnostics for SelectReportedError.
        if (i == 0) {
            first_error = attempt_error;
        } else if (i == 1) {
            wrapped_error = attempt_error;
        }
    }

    g_c_result = "ERROR\n";
    g_c_result += SelectReportedError(first_error, wrapped_error);
    g_c_result.push_back('\n');
    return g_c_result.c_str();
}

// JIT back-end: attach a browser-compiled wasm image produced from the C
// returned by flweb_generate_c.
//
// The guest instance shares this module's linear memory and indirect
// function table, so every guest function pointer is already a table index
// valid for host call_indirect. JS therefore passes:
//   bind_table_idx : table slot holding the guest __fakelua_bind export
//   manifest_addr  : linear-memory address of __fakelua_aot_manifest
//   count          : value of __fakelua_aot_manifest_count
// The call mirrors src/jit/tcc_jit.cpp's manifest loading path. Returns the
// captured print output, prefixed "[error] " on failure.
EMSCRIPTEN_KEEPALIVE
const char *flweb_attach_jit(int bind_table_idx, int manifest_addr, unsigned int count) {
    g_output.clear();
    if (g_state == nullptr) {
        g_output = "[error] no Lua state; compile something first\n";
        return g_output.c_str();
    }
    if (bind_table_idx <= 0 || manifest_addr == 0 || count == 0) {
        g_output = "[error] flweb_attach_jit: invalid arguments\n";
        return g_output.c_str();
    }

    // Must match FlAotFunction emitted by src/compile/c_gen.cpp.
    struct FlAotFunction {
        const char *lua_name;
        const void *addr;
        int params_count;
        int is_vararg;
    };

    try {
        fakelua::State *s = g_state;
        const auto *manifest =
            reinterpret_cast<const FlAotFunction *>(static_cast<uintptr_t>(manifest_addr));

        // Resolve the guest binding entry through the shared indirect table.
        fakelua::BindGeneratedCode(reinterpret_cast<void *>(static_cast<intptr_t>(bind_table_idx)),
                                   s, fakelua::JIT_WASM, "=web_jit");

        const auto handle = std::make_shared<WasmJitHandle>();
        const uint64_t anon_seq = s->NextAnonFnSeq();
        void *init_ptr = nullptr;

        for (unsigned int i = 0; i < count; ++i) {
            const FlAotFunction &e = manifest[i];
            if (e.lua_name == nullptr || e.addr == nullptr) {
                continue;
            }
            const std::string_view lua_name(e.lua_name);
            const std::string vm_name =
                lua_name.starts_with("__fl_func_")
                    ? std::format("{}#{}", lua_name, anon_seq)
                    : std::string(lua_name);
            s->GetVM().RegisterFunction(fakelua::VmFunction(
                vm_name, e.params_count, fakelua::JIT_WASM, const_cast<void *>(e.addr), handle,
                e.is_vararg != 0));
            if (lua_name == "__fakelua_init") {
                init_ptr = const_cast<void *>(e.addr);
            }
        }

        if (init_ptr != nullptr) {
            fakelua::State::ConstAllocScope const_alloc(s);
            fakelua::inter::DispatchCall(s, init_ptr, nullptr, 0, fakelua::JIT_WASM);
        }
        // Standard-style snippet defining "function main": run it, matching
        // flweb_eval. The manifest describes this guest image only, so a
        // main left over from an earlier snippet is not re-run.
        bool image_defines_main = false;
        for (unsigned int i = 0; i < count; ++i) {
            const FlAotFunction &e = manifest[i];
            if (e.lua_name != nullptr && std::string_view(e.lua_name) == "main") {
                image_defines_main = true;
                break;
            }
        }
        if (image_defines_main) {
            RunMainEntry(s, fakelua::JIT_WASM);
        }
        return g_output.c_str();
    } catch (const std::exception &e) {
        g_output += "[error] ";
        g_output += e.what();
        g_output.push_back('\n');
        return g_output.c_str();
    } catch (...) {
        g_output += "[error] unknown C++ exception during JIT attach\n";
        return g_output.c_str();
    }
}

// Test/demo helper: call a registered global through the JIT_WASM dispatch
// slot with two int64 arguments and return its stringified result. The browser
// JIT bridge only fills the WASM slot, so an INTERP flweb_eval call cannot
// reach guest functions through this helper (the interpreter slot treats
// addresses as bytecode).
EMSCRIPTEN_KEEPALIVE
const char *flweb_call_jit_i64(const char *name, long long a, long long b) {
    g_output.clear();
    if (g_state == nullptr || name == nullptr) {
        g_output = "[error] flweb_call_jit_i64: null state/name\n";
        return g_output.c_str();
    }
    try {
        fakelua::CVar r = FakeluaCallByName(
            g_state, static_cast<int>(fakelua::JIT_WASM), name, 2,
            fakelua::inter::NativeToFakeluaLonglong(g_state, a),
            fakelua::inter::NativeToFakeluaLonglong(g_state, b));
        g_output = fakelua::AsVar(r).ToString(false, false);
        g_output.push_back('\n');
        return g_output.c_str();
    } catch (const std::exception &e) {
        g_output += "[error] ";
        g_output += e.what();
        g_output.push_back('\n');
        return g_output.c_str();
    } catch (...) {
        g_output += "[error] unknown C++ exception during JIT call\n";
        return g_output.c_str();
    }
}

// Bytecode listing: compile Lua to interpreter bytecode on a private temporary
// State and return a text disassembly ("OK\n<listing>" / "ERROR\n<msg>").
// The temporary State is destroyed before returning, so generating bytecode
// never registers globals or runs chunk initializers on the page's runtime
// state. The pointer is valid until the next call to this function.
EMSCRIPTEN_KEEPALIVE
const char *flweb_generate_bytecode(const char *source) {
    g_bc_result.clear();
    if (source == nullptr) {
        g_bc_result = "ERROR\nnull source\n";
        return g_bc_result.c_str();
    }

    fakelua::StateConfig state_cfg;
    state_cfg.log_level = fakelua::LogLevel::Off;
    fakelua::State *tmp = fakelua::FakeluaNewState(state_cfg);
    if (tmp != nullptr) {
        // Chunk initializers run during compilation; route their print calls
        // into the discarded capture buffer instead of the process stdout.
        fakelua::RegisterNativeFunction(tmp, "print", 0, /*is_vararg=*/true, &WebPrint);
    }
    if (tmp == nullptr) {
        g_bc_result = "ERROR\ncannot create temporary state\n";
        return g_bc_result.c_str();
    }

    const std::string attempts[3] = {
        source,
        WrapInIife(RewriteLineLeadingNamedFunctions(source)),
        WrapInIife(source),
    };

    std::string first_error;
    std::string wrapped_error;
    bool ok = false;
    for (size_t i = 0; i < 3 && !ok; ++i) {
        std::string listing;
        std::string attempt_error;
        if (TryCompileBytecode(tmp, attempts[i], listing, attempt_error)) {
            g_bc_result = "OK\n";
            if (i != 0) {
                g_bc_result += "; note: snippet compiled inside an implicit wrapper function\n";
            }
            g_bc_result += listing;
            ok = true;
        } else if (i == 0) {
            first_error = attempt_error;
        } else if (i == 1) {
            wrapped_error = attempt_error;
        }
    }
    fakelua::FakeluaDeleteState(tmp);

    if (!ok) {
        g_bc_result = "ERROR\n";
        g_bc_result += SelectReportedError(first_error, wrapped_error);
        g_bc_result.push_back('\n');
    }
    return g_bc_result.c_str();
}

// Drop the whole Lua state (clear all globals) and recreate it lazily.
EMSCRIPTEN_KEEPALIVE
void flweb_reset() {
    if (g_state != nullptr) {
        fakelua::FakeluaDeleteState(g_state);
        g_state = nullptr;
    }
    g_output.clear();
}

} // extern "C"

int main() {
    // The page drives execution through the exported flweb_eval entry point;
    // there is no command-line script to run here.
    return 0;
}
