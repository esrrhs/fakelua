// fakelua_web: run Lua snippets in the browser through the FakeLua
// bytecode interpreter (JIT_INTERP). The native TCC/GCC JIT backends are not
// compiled for Emscripten; see the __EMSCRIPTEN__ guards in the core.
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

#include <emscripten.h>

#include <cctype>
#include <exception>
#include <string>

namespace {

fakelua::State *g_state = nullptr;
std::string g_output;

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
    // Interpreter stays enabled; the two native-code JITs are unavailable.
    cfg.disable_jit[fakelua::JIT_TCC] = true;
    cfg.disable_jit[fakelua::JIT_GCC] = true;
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
        return g_output.c_str();
    }

    // 2) Imperative/mixed snippet: IIFE wrapper plus declaration rewrite.
    const std::string wrapped = WrapInIife(RewriteLineLeadingNamedFunctions(source));
    g_output.clear();
    if (TryCompile(s, wrapped, error)) {
        return g_output.c_str();
    }

    // 3) Safety net: IIFE wrapper without rewriting, in case the conservative
    //    line rewrite touched something it should not have.
    const std::string wrapped_original = WrapInIife(source);
    g_output.clear();
    if (TryCompile(s, wrapped_original, error)) {
        return g_output.c_str();
    }

    g_output += "[error] ";
    g_output += error;
    g_output.push_back('\n');
    return g_output.c_str();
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
