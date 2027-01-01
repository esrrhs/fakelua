#include "compile/compiler.h"
#include "bison/parser.h"
#include "compile/c_gen.h"
#include "compile/preprocessor.h"
#include "compile/selfhost_client.h"
#include "compile/semantic_analysis.h"
#include "compile/type_inferencer.h"
#include "interp/codegen.h"
#if !defined(__EMSCRIPTEN__)
// Native JIT backends (TCC/GCC) emit and load host machine code; they cannot
// be built or run in the wasm sandbox. The web build uses JIT_INTERP only.
#include "jit/gcc_jit.h"
#include "jit/tcc_jit.h"
#if defined(FAKELUA_ENABLE_LLVM)
#include "jit/llvm_jit.h"
#endif
#endif
#include "native/runtime/native_runtime.h"
#include "state/state.h"
#include "util/file_util.h"
#include "util/logging.h"
#include <fstream>
#include <sstream>

namespace fakelua {

// 构造函数
Compiler::Compiler(State *s) : s_(s) {
}

// 编译文件接口
ParseResult Compiler::CompileFile(const std::string &file, const CompileConfig &cfg) {
    LOG_INFO(s_, "engine", "start CompileFile {}", file);
    if (!cfg.skip_jit) {
        if (const char *sh = SelfhostCompilerClient::ConfiguredCompilerPath()) {
            std::ifstream ifs(file, std::ios::binary);
            if (!ifs.is_open()) {
                ThrowFakeluaException("Read file failed, failed to open file " + file);
            }
            std::ostringstream oss;
            oss << ifs.rdbuf();
            return CompileViaSelfhost(sh, file, false, oss.str(), cfg);
        }
    }
    MyFlexer f;
    f.SetState(s_);
    f.InputFile(file);
    return Compile(f, cfg);
}

// 编译字符串接口
ParseResult Compiler::CompileString(const std::string &str, const CompileConfig &cfg) {
    LOG_INFO(s_, "engine", "start CompileString");
    if (!cfg.skip_jit) {
        if (const char *sh = SelfhostCompilerClient::ConfiguredCompilerPath()) {
            return CompileViaSelfhost(sh, GenerateTmpFilename("fakelua_str_", ".lua"), true, str, cfg);
        }
    }
    MyFlexer f;
    f.SetState(s_);
    f.InputString(str);
    return Compile(f, cfg);
}

ParseResult Compiler::CompileViaSelfhost(const std::string &compiler_path, const std::string &file_name, bool from_string, const std::string &source, const CompileConfig &cfg) {
    LOG_DEBUG(s_, "engine", "selfhost compile {} via {}", file_name, compiler_path);
    ParseResult pr;
    pr.file_name = file_name;
    pr.from_string = from_string;

    const std::string symbols_text = s_->GetVM().ExportNativeSymbolsText();
    auto out = SelfhostCompilerClient::Instance().Compile(compiler_path, file_name, source, symbols_text, cfg);

    const bool need_c_jit = !cfg.disable_jit[JIT_TCC] || !cfg.disable_jit[JIT_GCC]
#if defined(FAKELUA_ENABLE_LLVM)
                            || !cfg.disable_jit[JIT_LLVM]
#endif
            ;
    const bool want_interp = !cfg.disable_jit[JIT_INTERP];

    if (from_string) {
        // 与种子 CGen 一致：字符串输入的 C #line 标签固定为 "<fakelua-string>"，
        // 使相同字符串生成相同 C（GCC 缓存可复用）；运行期诊断仍绑定各自的临时文件名。
        const std::string from = "\"" + file_name + "\"";
        const std::string to = "\"<fakelua-string>\"";
        size_t pos = 0;
        while ((pos = out.c_code.find(from, pos)) != std::string::npos) {
            const size_t line_start = out.c_code.rfind('\n', pos);
            const size_t ls = line_start == std::string::npos ? 0 : line_start + 1;
            if (out.c_code.compare(ls, 6, "#line ") == 0) {
                out.c_code.replace(pos, from.size(), to);
                pos += to.size();
            } else {
                pos += from.size();
            }
        }
    }

    GenResult gr;
    gr.c_code = std::move(out.c_code);
    {
        constexpr std::string_view kGenMarker = "#line 1 \"<fakelua-generated>\"\n";
        const size_t pos = gr.c_code.find(kGenMarker);
        // 只有标记之前已经带上运行时（定义了 CVar）的 selfhost 产物才拆出函数体，
        // 交给各 JIT 按后端重新拼装运行时。测试用的 worker 桩代码也会带这个标记，
        // 但它自己定义了 CVar 且前面没有运行时；若再拼一次运行时会重复定义 CVar。
        if (pos != std::string::npos && gr.c_code.find("typedef struct CVar") < pos) {
            gr.c_body = gr.c_code.substr(pos + kGenMarker.size());
        }
    }
    // selfhost worker 协议不传递 emit_line_directives，产物总是带 #line。
    // 关闭该选项时在这里去掉所有 #line 行，与 C++ CGen 的行为保持一致。
    if (!cfg.emit_line_directives) {
        auto strip_line_directives = [](std::string &code) {
            std::string out;
            out.reserve(code.size());
            size_t pos = 0;
            while (pos < code.size()) {
                size_t end = code.find('\n', pos);
                if (end == std::string::npos) end = code.size();
                else ++end;
                size_t first = code.find_first_not_of(" \t", pos);
                const bool is_line = first != std::string::npos && first < end && code.compare(first, 6, "#line ") == 0;
                if (!is_line) out.append(code, pos, end - pos);
                pos = end;
            }
            code.swap(out);
        };
        strip_line_directives(gr.c_code);
        strip_line_directives(gr.c_body);
    }
    gr.use_aot_manifest = true;

    if (need_c_jit && !cfg.disable_jit[JIT_TCC]) {
#if !defined(__EMSCRIPTEN__)
        TccJitter jitter(s_);
        jitter.Compile(pr, gr, cfg);
#endif
    }
    if (need_c_jit && !cfg.disable_jit[JIT_GCC]) {
#if !defined(__EMSCRIPTEN__)
        GccJitter jitter(s_);
        jitter.Compile(pr, gr, cfg);
#endif
    }
#if defined(FAKELUA_ENABLE_LLVM)
    if (need_c_jit && !cfg.disable_jit[JIT_LLVM]) {
        LlvmJitter jitter(s_);
        jitter.Compile(pr, gr, cfg);
    }
#endif
    if (want_interp) {
        runtime::LoadBytecodeIntoState(s_, out.bc_blob, pr.file_name);
    }

    if (cfg.record_c_code) {
        constexpr std::string_view kGenMarker = "#line 1 \"<fakelua-generated>\"\n";
        const size_t pos = gr.c_code.find(kGenMarker);
        last_recorded_c_code_ = (pos != std::string::npos) ? gr.c_code.substr(pos + kGenMarker.size()) : gr.c_code;
    }
    if (cfg.aot_mode) {
        last_generated_c_code_ = gr.c_code;
    }

    LOG_INFO(s_, "engine", "selfhost compile finished: {}", pr.file_name);
    return pr;
}

// 核心编译逻辑
ParseResult Compiler::Compile(MyFlexer &f, const CompileConfig &cfg) {
    LOG_DEBUG(s_, "engine", "start compile {}", f.GetFilename());

    ParseResult pr;
    pr.file_name = f.GetFilename();
    pr.from_string = f.IsString();

    // 1. 生成语法树（AST）
    LOG_DEBUG(s_, "engine", "step 1: parsing AST");
    yy::parser parse(&f);
    auto code = parse.parse();
    LOG_DEBUG(s_, "engine", "compile ret {}", code);

    // 检查语法解析结果，解析失败必须抛出异常
    if (code != 0) {
        ThrowFakeluaException(std::format("Parse failed with code {}", code));
    }
    pr.chunk = f.GetChunk();
    LOG_DEBUG(s_, "engine", "AST generated, top-level stmts: {}", pr.chunk && pr.chunk->Type() == SyntaxTreeType::Block ? std::dynamic_pointer_cast<SyntaxTreeBlock>(pr.chunk)->Stmts().size() : 0);

    // 调试模式下遍历语法树，可用于语法树检查
    if (cfg.debug_mode) {
        LOG_DEBUG(s_, "engine", "debug_mode: walking syntax tree");
        WalkSyntaxTree(pr.chunk, [](const SyntaxTreeInterfacePtr &ptr) {});
    }

    if (cfg.skip_jit) {
        LOG_DEBUG(s_, "engine", "skip_jit enabled, returning after parsing");
        return pr;
    }

    // 2. 文件级语句校验：必须在预处理改写语法树之前，此时顶层语句还保持源码里的原始形态
    LOG_DEBUG(s_, "engine", "step 2: semantic analysis - file level stmt check");
    SemanticAnalysis semantic_analysis(s_);
    semantic_analysis.CheckFileLevelStmts(pr);

    // 3. 预处理语法树
    LOG_DEBUG(s_, "engine", "step 3: preprocessing");
    PreProcessor pp(s_);
    pp.Process(pr, cfg);

    // 4. 语义与控制流分析
    LOG_DEBUG(s_, "engine", "step 4: semantic analysis");
    AnalysisResult ar = semantic_analysis.Analyze(pr, cfg);

    // 5. 类型推导（同时识别数学参数）
    LOG_DEBUG(s_, "engine", "step 5: type inference");
    TypeInferencer inferencer(s_);
    InferResult ir = inferencer.InferTypes(pr, ar, cfg);

    // 寄存器高峰已在 step 4 的 SemanticAnalysis::Analyze（CheckRegisterLimits）中按 Alloc* 寿命规则检查。
    const bool need_c = !cfg.disable_jit[JIT_TCC] || !cfg.disable_jit[JIT_GCC] || cfg.record_c_code || cfg.aot_mode
#if defined(FAKELUA_ENABLE_LLVM)
                        || !cfg.disable_jit[JIT_LLVM]
#endif
            ;
    const bool want_interp = !cfg.disable_jit[JIT_INTERP];

    // 6. 转译为C（TCC/GCC 需要；仅解释器时跳过）
    GenResult gr;
    if (need_c) {
        LOG_DEBUG(s_, "engine", "step 6: C code generation");
        CGen cgen(s_);
        gr = cgen.Generate(pr, ir, ar, cfg);
    } else {
        LOG_DEBUG(s_, "engine", "step 6: skip C code generation (interpreter only)");
    }

    // 7. JIT 编译（TCC/GCC）——保持原有「先 C 后端注册」顺序
    LOG_DEBUG(s_, "engine", "step 7: JIT compilation (TCC={}, GCC={})", !cfg.disable_jit[JIT_TCC], !cfg.disable_jit[JIT_GCC]);
    if (need_c && !cfg.disable_jit[JIT_TCC]) {
#if !defined(__EMSCRIPTEN__)
        TccJitter jitter(s_);
        jitter.Compile(pr, gr, cfg);
#endif
    }
    if (need_c && !cfg.disable_jit[JIT_GCC]) {
#if !defined(__EMSCRIPTEN__)
        GccJitter jitter(s_);
        jitter.Compile(pr, gr, cfg);
#endif
    }
#if defined(FAKELUA_ENABLE_LLVM)
    if (need_c && !cfg.disable_jit[JIT_LLVM]) {
        LlvmJitter jitter(s_);
        jitter.Compile(pr, gr, cfg);
    }
#endif

    // 8. INTERP 字节码 + 注册 + init（在 C JIT 之后，避免改变 init 可见顺序）
    if (want_interp) {
        LOG_DEBUG(s_, "engine", "step 8: interpreter Build + RegisterAndInit");
        InterpCodegen icgen(s_);
        icgen.Generate(pr, ar, cfg);
    }

    if (cfg.record_c_code) {
        last_recorded_c_code_ = gr.recorded_c_code;
        LOG_DEBUG(s_, "engine", "record_c_code: {} bytes", gr.recorded_c_code.size());
    }
    if (cfg.aot_mode) {
        last_generated_c_code_ = gr.c_code;
        LOG_DEBUG(s_, "engine", "aot generated_c_code: {} bytes", gr.c_code.size());
    }

    LOG_INFO(s_, "engine", "compile finished: {}, functions: {}", pr.file_name, gr.function_names.size());
    return pr;
}

}// namespace fakelua
