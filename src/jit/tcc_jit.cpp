#include "jit/tcc_jit.h"
#include "compile/c_runtime_header.h"
#include "jit/code_binding.h"
#include "jit/tcc_handle.h"
#include "state/state.h"
#include "util/logging.h"

namespace fakelua {

TccJitter::TccJitter(State *s) : s_(s) {
}

void TccJitter::Compile(const ParseResult &pr, const GenResult &gr, const CompileConfig &cfg) {
    LOG_INFO(s_, "engine", "TCC JIT compile start: {}, {} functions", pr.file_name, gr.function_names.size());
    const auto handle = std::make_shared<TCCHandle>(s_, cfg);
    ::TCCState *s = handle->GetTCCState();

    CRuntimeAssemblyOptions rt_opts;
    rt_opts.jit_type = JIT_TCC;
    rt_opts.freestanding = true;
    rt_opts.emit_line_directives = cfg.emit_line_directives;
    const std::string assembled = gr.c_body.empty() ? gr.c_code : AssembleCTranslationUnit(gr.c_body, rt_opts);
    LOG_DEBUG(s_, "engine", "TCC: compiling {} bytes of C code", assembled.size());
    if (tcc_compile_string(s, assembled.c_str()) == -1) {
        ThrowFakeluaException(std::format("TCC compile failed, tcc_compile_string failed for {}", pr.file_name));
    }

    LOG_DEBUG(s_, "engine", "TCC: relocating");
    if (tcc_relocate(s) == -1) {
        ThrowFakeluaException(std::format("TCC compile failed, tcc_relocate failed for {}", pr.file_name));
    }

    handle->SetLuaLoc(BindGeneratedCode(tcc_get_symbol(s, "__fakelua_bind"), s_, JIT_TCC, pr.file_name));

    const uint64_t anon_seq = s_->NextAnonFnSeq();
    void *init_ptr = nullptr;
    if (gr.use_aot_manifest) {
        struct FlAotFunction {
            const char *lua_name;
            const void *addr;
            int params_count;
            int is_vararg;
        };
        auto *manifest = static_cast<const FlAotFunction *>(tcc_get_symbol(s, "__fakelua_aot_manifest"));
        auto *cnt = static_cast<const unsigned int *>(tcc_get_symbol(s, "__fakelua_aot_manifest_count"));
        if (!manifest || !cnt) {
            ThrowFakeluaException(std::format("TCC compile failed, missing __fakelua_aot_manifest in {}", pr.file_name));
        }
        LOG_DEBUG(s_, "engine", "TCC: registering {} manifest functions", *cnt);
        for (unsigned i = 0; i < *cnt; ++i) {
            const auto &e = manifest[i];
            const std::string vm_name = std::string_view(e.lua_name).starts_with("__fl_func_")
                                                ? std::format("{}#{}", e.lua_name, anon_seq)
                                                : std::string(e.lua_name);
            s_->GetVM().RegisterFunction(VmFunction(vm_name, e.params_count, JIT_TCC, const_cast<void *>(e.addr), handle, e.is_vararg != 0));
            if (std::string_view(e.lua_name) == kInitFunctionName) {
                init_ptr = const_cast<void *>(e.addr);
            }
        }
    } else {
        LOG_DEBUG(s_, "engine", "TCC: registering {} functions", gr.function_names.size());
        for (const auto &[name, info]: gr.function_names) {
            const std::string &sym = info.c_symbol_name.empty() ? name : info.c_symbol_name;
            void *func_ptr = tcc_get_symbol(s, sym.c_str());
            if (!func_ptr) {
                ThrowFakeluaException(std::format("TCC compile failed, tcc_get_symbol failed for symbol {} in {}", name, pr.file_name));
            }
            // 生命周期绑定：func_ptr 指向 TCCState 内部的代码页，一旦 TCCState 销毁即失效。
            // 这里把 handle (shared_ptr<TCCHandle>) 一并交给 VmFunction 持有，VmFunction 又
            // 被存放到 State 的 Vm 中（见 src/jit/vm_function.h 的 handle_ 成员）。
            // 因此只要 VmFunction 还活着，func_ptr 就保证可用；State 析构才会一并释放。
            std::string vm_name = name.starts_with("__fl_func_") ? std::format("{}#{}", name, anon_seq) : name;
            if (gr.chunk_local_vm_names.contains(name)) {
                vm_name = std::string(kChunkLocalFunctionPrefix) + name;
            }
            s_->GetVM().RegisterFunction(VmFunction(vm_name, info.params_count, JIT_TCC, func_ptr, handle, info.is_vararg));
            LOG_DEBUG(s_, "engine", "Registered function {} with {} params (vararg: {}) at address {}", vm_name, info.params_count, info.is_vararg, func_ptr);
        }
        init_ptr = tcc_get_symbol(s, kInitFunctionName);
    }
    if (init_ptr) {
        State::ConstAllocScope const_alloc(s_);
        inter::DispatchCall(s_, init_ptr, nullptr, 0, JIT_TCC);
    }

    LOG_INFO(s_, "engine", "TCC JIT compilation finished for {}", pr.file_name);
}

}// namespace fakelua
