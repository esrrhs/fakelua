#include "jit/llvm_jit.h"
#include "compile/c_runtime_header.h"
#include "jit/code_binding.h"
#include "jit/llvm_handle.h"
#include "state/state.h"
#include "util/exception.h"
#include "util/logging.h"

#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/DiagnosticOptions.h>
#include <clang/Basic/FileManager.h>
#include <clang/CodeGen/CodeGenAction.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/CompilerInvocation.h>
#include <clang/Frontend/TextDiagnosticPrinter.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/VirtualFileSystem.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/Host.h>

#include <format>
#include <memory>
#include <string>
#include <vector>

namespace fakelua {

namespace {

constexpr const char *kVirtualInputPath = "/fakelua_jit.c";

llvm::orc::ThreadSafeModule CompileCTextToModule(const std::string &c_code, const std::string &file_name, const CompileConfig &cfg) {
    auto ctx = std::make_unique<llvm::LLVMContext>();

    std::string diag_output;
    llvm::raw_string_ostream diag_stream(diag_output);
    auto diag_opts = llvm::makeIntrusiveRefCnt<clang::DiagnosticOptions>();
    clang::TextDiagnosticPrinter diag_printer(diag_stream, diag_opts.get());
    auto diag_ids = llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>();
    auto diags = llvm::makeIntrusiveRefCnt<clang::DiagnosticsEngine>(diag_ids, diag_opts.get(), &diag_printer, /*ShouldOwnClient=*/false);

    const std::string triple = llvm::sys::getProcessTriple();
    const std::string host_cpu = llvm::sys::getHostCPUName().str();
    const char *opt_flag = cfg.debug_mode ? "-O0" : "-O3";

    std::vector<const char *> args = {
            "-triple",
            triple.c_str(),
            "-x",
            "c",
            "-std=gnu11",
            "-nostdsysteminc",
            "-nobuiltininc",
            opt_flag,
            "-w",
            "-funwind-tables=2",
            "-mrelocation-model",
            "pic",
    };
    if (!cfg.debug_mode && !host_cpu.empty() && host_cpu != "generic") {
        args.push_back("-target-cpu");
        args.push_back(host_cpu.c_str());
    }
    args.push_back(kVirtualInputPath);

    auto invocation = std::make_shared<clang::CompilerInvocation>();
    if (!clang::CompilerInvocation::CreateFromArgs(*invocation, args, *diags)) {
        diag_stream.flush();
        ThrowFakeluaException(std::format("LLVM JIT failed to create Clang invocation for {}: {}", file_name, diag_output));
    }

    auto vfs = llvm::makeIntrusiveRefCnt<llvm::vfs::InMemoryFileSystem>();
    vfs->addFile(kVirtualInputPath, 0, llvm::MemoryBuffer::getMemBufferCopy(c_code, kVirtualInputPath));

    clang::CompilerInstance ci;
    ci.setInvocation(std::move(invocation));
    ci.setDiagnostics(diags.get());
    ci.createFileManager(vfs);
    ci.createSourceManager(ci.getFileManager());

    clang::EmitLLVMOnlyAction action(ctx.get());
    if (!ci.ExecuteAction(action)) {
        diag_stream.flush();
        ThrowFakeluaException(std::format("LLVM JIT Clang compile failed for {}: {}", file_name, diag_output));
    }

    auto mod = action.takeModule();
    if (!mod) {
        diag_stream.flush();
        ThrowFakeluaException(std::format("LLVM JIT produced null module for {}: {}", file_name, diag_output));
    }

    return llvm::orc::ThreadSafeModule(std::move(mod), std::move(ctx));
}

}// namespace

LlvmJitter::LlvmJitter(State *s) : s_(s) {
}

void LlvmJitter::Compile(const ParseResult &pr, const GenResult &gr, const CompileConfig &cfg) {
    LOG_INFO(s_, "engine", "LLVM JIT compile start: {}, {} functions", pr.file_name, gr.function_names.size());
    const auto handle = std::make_shared<LlvmHandle>(s_, cfg);

    LOG_DEBUG(s_, "engine", "LLVM: compiling {} bytes of C code in-process", gr.c_code.size());
    CRuntimeAssemblyOptions rt_opts;
    rt_opts.jit_type = JIT_LLVM;
    rt_opts.freestanding = true;
    rt_opts.emit_line_directives = cfg.emit_line_directives;
    const std::string assembled = gr.c_body.empty() ? gr.c_code : AssembleCTranslationUnit(gr.c_body, rt_opts);
    auto tsm = CompileCTextToModule(assembled, pr.file_name, cfg);

    if (auto err = handle->GetJIT()->addIRModule(std::move(tsm))) {
        std::string msg = llvm::toString(std::move(err));
        ThrowFakeluaException(std::format("LLVM JIT addIRModule failed for {}: {}", pr.file_name, msg));
    }

    handle->SetLuaLoc(BindGeneratedCode(handle->LookupSymbol("__fakelua_bind"), s_, JIT_LLVM, pr.file_name));

    const uint64_t anon_seq = s_->NextAnonFnSeq();
    void *init_ptr = nullptr;
    if (gr.use_aot_manifest) {
        struct FlAotFunction {
            const char *lua_name;
            const void *addr;
            int params_count;
            int is_vararg;
        };
        auto *manifest = static_cast<const FlAotFunction *>(handle->LookupSymbol("__fakelua_aot_manifest"));
        auto *cnt = static_cast<const unsigned int *>(handle->LookupSymbol("__fakelua_aot_manifest_count"));
        if (!manifest || !cnt) {
            ThrowFakeluaException(std::format("LLVM JIT compile failed, missing __fakelua_aot_manifest in {}", pr.file_name));
        }
        LOG_DEBUG(s_, "engine", "LLVM: registering {} manifest functions", *cnt);
        for (unsigned i = 0; i < *cnt; ++i) {
            const auto &e = manifest[i];
            const std::string vm_name = std::string_view(e.lua_name).starts_with("__fl_func_")
                                                ? std::format("{}#{}", e.lua_name, anon_seq)
                                                : std::string(e.lua_name);
            s_->GetVM().RegisterFunction(VmFunction(vm_name, e.params_count, JIT_LLVM, const_cast<void *>(e.addr), handle, e.is_vararg != 0));
            if (std::string_view(e.lua_name) == kInitFunctionName) {
                init_ptr = const_cast<void *>(e.addr);
            }
        }
    } else {
        LOG_DEBUG(s_, "engine", "LLVM: registering {} functions", gr.function_names.size());
        for (const auto &[name, info]: gr.function_names) {
            const std::string &sym = info.c_symbol_name.empty() ? name : info.c_symbol_name;
            void *func_ptr = handle->LookupSymbol(sym);
            if (!func_ptr) {
                ThrowFakeluaException(std::format("LLVM JIT compile failed, lookup failed for symbol {} in {}", name, pr.file_name));
            }
            std::string vm_name = name.starts_with("__fl_func_") ? std::format("{}#{}", name, anon_seq) : name;
            if (gr.chunk_local_vm_names.contains(name)) {
                vm_name = std::string(kChunkLocalFunctionPrefix) + name;
            }
            s_->GetVM().RegisterFunction(VmFunction(vm_name, info.params_count, JIT_LLVM, func_ptr, handle, info.is_vararg));
            LOG_DEBUG(s_, "engine", "Registered LLVM function {} with {} params (vararg: {}) at address {}", vm_name, info.params_count, info.is_vararg, func_ptr);
        }
        init_ptr = handle->LookupSymbol(kInitFunctionName);
    }
    if (init_ptr) {
        State::ConstAllocScope const_alloc(s_);
        inter::DispatchCall(s_, init_ptr, nullptr, 0, JIT_LLVM);
    }

    LOG_INFO(s_, "engine", "LLVM JIT compilation finished for {}", pr.file_name);
}

}// namespace fakelua
