#include "native/runtime/native_runtime.h"

#include "fakelua.h"
#include "interp/func_proto.h"
#include "interp/interpreter.h"
#include "interp/opcode.h"
#include "interp/runtime.h"
#include "jit/code_binding.h"
#if !defined(__EMSCRIPTEN__)
// TCC/GCC native JIT handles and <libtcc.h> are unavailable in the wasm
// build; LoadTcc/LoadGcc become explicit runtime errors below.
#include "jit/gcc_handle.h"
#include "jit/tcc_handle.h"
#include <libtcc.h>
#endif
#include "jit/vm.h"
#include "native/native_common.h"
#include "native/table/native_table.h"
#include "state/const_string.h"
#include "state/state.h"
#include "util/exception.h"
#include "util/file_util.h"
#include "util/logging.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/stat.h>
#endif

namespace fakelua::runtime {

namespace {

struct FlAotFunction {
    const char *lua_name;
    const void *addr;
    int params_count;
    int is_vararg;
};

class BytecodeReader {
public:
    explicit BytecodeReader(std::string_view data) : data_(data) {
    }

    bool CheckMagic(std::string_view magic) {
        if (pos_ + magic.size() > data_.size()) return false;
        const bool ok = std::memcmp(data_.data() + pos_, magic.data(), magic.size()) == 0;
        pos_ += magic.size();
        return ok;
    }

    uint8_t ReadU8() {
        Require(1);
        return static_cast<uint8_t>(data_[pos_++]);
    }

    uint16_t ReadU16() {
        Require(2);
        const uint16_t lo = static_cast<uint8_t>(data_[pos_]);
        const uint16_t hi = static_cast<uint8_t>(data_[pos_ + 1]);
        pos_ += 2;
        return static_cast<uint16_t>(lo | (hi << 8));
    }

    uint32_t ReadU32() {
        Require(4);
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<uint32_t>(static_cast<uint8_t>(data_[pos_ + i])) << (i * 8);
        }
        pos_ += 4;
        return v;
    }

    int32_t ReadI32() {
        return static_cast<int32_t>(ReadU32());
    }

    int64_t ReadI64() {
        Require(8);
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(static_cast<uint8_t>(data_[pos_ + i])) << (i * 8);
        }
        pos_ += 8;
        return static_cast<int64_t>(v);
    }

    std::string ReadString() {
        const uint32_t len = ReadU32();
        Require(len);
        std::string s(data_.data() + pos_, len);
        pos_ += len;
        return s;
    }

private:
    void Require(size_t n) const {
        if (pos_ + n > data_.size()) {
            ThrowFakeluaException("flua_rt.load_bc: truncated bytecode stream");
        }
    }

    std::string_view data_;
    size_t pos_ = 0;
};

class SelfhostRuntimeBridge {
public:
    struct ChildVm {
        StateConfig config;
        std::unique_ptr<FakeluaStateGuard> guard;
        std::atomic<bool> exit_requested{false};
        std::atomic<int> exit_code{0};

        State *GetState() const {
            return guard ? guard->GetState() : nullptr;
        }
    };

    int64_t CreateVm(int log_level, std::vector<std::string> args) {
        auto vm = std::make_unique<ChildVm>();
        vm->config.log_level = static_cast<LogLevel>(log_level);
        vm->guard = std::make_unique<FakeluaStateGuard>(vm->config);
        State *child = vm->GetState();
        child->SetProgramArgs(std::move(args));

        ChildVm *raw = vm.get();
        RegisterNativeFunction(child, "flua.set_exit", 0, true, [raw](State *state, CVar *call_args, int n) -> CVar {
            const int code = static_cast<int>(GetNativeIntArg(state, call_args, n, 0, 0));
            raw->exit_code.store(code, std::memory_order_relaxed);
            raw->exit_requested.store(true, std::memory_order_release);
            return NativeNil(state);
        });
        RegisterNativeFunction(child, "flua.args", 0, false, [](State *state, CVar *, int) -> CVar {
            const auto &pargs = state->GetProgramArgs();
            CVar tbl = table::TableHelper::CreateTable(state);
            for (size_t i = 0; i < pargs.size(); ++i) {
                table::TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaString(state, pargs[i]));
            }
            return tbl;
        });

        std::lock_guard<std::mutex> lock(mu_);
        const int64_t id = next_id_++;
        vms_.emplace(id, std::move(vm));
        return id;
    }

    void DestroyVm(int64_t vm_id) {
        std::unique_ptr<ChildVm> victim;
        {
            std::lock_guard<std::mutex> lock(mu_);
            auto it = vms_.find(vm_id);
            if (it != vms_.end()) {
                victim = std::move(it->second);
                vms_.erase(it);
            }
        }
        victim.reset();
    }

#if defined(__EMSCRIPTEN__)
    // The wasm sandbox cannot allocate executable memory, dlopen host
    // modules or fork+exec a C compiler. The web runner uses JIT_INTERP;
    // these self-host runtime entry points fail with a clear diagnostic.
    void LoadTcc(int64_t /*vm_id*/, const std::string & /*c_code*/, const std::string &file_name, bool /*debug_mode*/) {
        ThrowFakeluaException(std::format("flua_rt.load_tcc is not supported on WebAssembly ({})", file_name));
    }

    void LoadGcc(int64_t /*vm_id*/, const std::string & /*c_code*/, const std::string &file_name, bool /*debug_mode*/) {
        ThrowFakeluaException(std::format("flua_rt.load_gcc is not supported on WebAssembly ({})", file_name));
    }
#else
    void LoadTcc(int64_t vm_id, const std::string &c_code, const std::string &file_name, bool debug_mode) {
        ChildVm *vm = RequireVm(vm_id);
        State *child = vm->GetState();

        CompileConfig cfg;
        cfg.debug_mode = debug_mode;
        const auto handle = std::make_shared<TCCHandle>(child, cfg);
        ::TCCState *t = handle->GetTCCState();

        if (tcc_compile_string(t, c_code.c_str()) == -1) {
            ThrowFakeluaException(std::format("flua_rt.load_tcc: tcc_compile_string failed for {}", file_name));
        }
        if (tcc_relocate(t) == -1) {
            ThrowFakeluaException(std::format("flua_rt.load_tcc: tcc_relocate failed for {}", file_name));
        }

        void *bind = tcc_get_symbol(t, "__fakelua_bind");
        auto *manifest = static_cast<const FlAotFunction *>(tcc_get_symbol(t, "__fakelua_aot_manifest"));
        auto *cnt = static_cast<const unsigned int *>(tcc_get_symbol(t, "__fakelua_aot_manifest_count"));
        if (!bind || !manifest || !cnt) {
            ThrowFakeluaException(std::format("flua_rt.load_tcc: missing manifest or bind symbol for {}", file_name));
        }

        handle->SetLuaLoc(BindGeneratedCode(bind, child, JIT_TCC, file_name));
        child->RetainJitHandle(handle);

        const uint64_t anon_seq = child->NextAnonFnSeq();
        const void *init_addr = nullptr;
        for (unsigned i = 0; i < *cnt; ++i) {
            const auto &e = manifest[i];
            const std::string vm_name = std::string_view(e.lua_name).starts_with("__fl_func_")
                                                ? std::format("{}#{}", e.lua_name, anon_seq)
                                                : std::string(e.lua_name);
            child->GetVM().RegisterFunction(VmFunction(vm_name, e.params_count, JIT_TCC, const_cast<void *>(e.addr), handle, e.is_vararg != 0));
            if (std::strcmp(e.lua_name, kInitFunctionName) == 0) {
                init_addr = e.addr;
            }
        }

        if (init_addr) {
            State::ConstAllocScope const_alloc(child);
            inter::DispatchCall(child, const_cast<void *>(init_addr), nullptr, 0, JIT_TCC);
        }
    }

    void LoadGcc(int64_t vm_id, const std::string &c_code, const std::string &file_name, bool debug_mode) {
        ChildVm *vm = RequireVm(vm_id);
        State *child = vm->GetState();

        const std::string work = GenerateTmpFilename("fakelua_sh_gcc_", ".dir");
        std::error_code ec;
        if (!std::filesystem::create_directories(work, ec) || ec) {
            ThrowFakeluaException(std::format("flua_rt.load_gcc: cannot create workspace {}", work));
        }
        struct WorkGuard {
            std::string path;
            bool transferred = false;
            ~WorkGuard() {
                if (!transferred && !path.empty()) {
                    std::error_code rm_ec;
                    std::filesystem::remove_all(path, rm_ec);
                }
            }
        } wguard{work, false};

        const std::string c_file = (std::filesystem::path(work) / "module.c").string();
#if defined(_WIN32)
        const std::string so_file = (std::filesystem::path(work) / "module.dll").string();
#elif defined(__APPLE__)
        const std::string so_file = (std::filesystem::path(work) / "module.dylib").string();
#else
        const std::string so_file = (std::filesystem::path(work) / "module.so").string();
#endif
        const std::string log_file = (std::filesystem::path(work) / "module.gcc.log").string();

        {
            std::ofstream ofs(c_file, std::ios::binary);
            ofs << c_code;
            if (!ofs) {
                ThrowFakeluaException(std::format("flua_rt.load_gcc: cannot write {}", c_file));
            }
        }

        const char *env_cc = std::getenv("FAKELUA_CC");
#if defined(__APPLE__)
        const std::string cc = (env_cc && *env_cc) ? env_cc : "clang";
#else
        const std::string cc = (env_cc && *env_cc) ? env_cc : "gcc";
#endif
        const std::string opt = debug_mode ? "-O0" : "-O3";
        std::string cmd = cc + " -x c -shared -fPIC " + opt + " -DFAKELUA_JIT_TYPE=" + std::to_string(static_cast<int>(JIT_GCC));
#if defined(__APPLE__)
        cmd += " -undefined dynamic_lookup";
#endif
        cmd += " " + ShellQuote(c_file) + " -o " + ShellQuote(so_file) + " -lm > " + ShellQuote(log_file) + " 2>&1";
        if (std::system(cmd.c_str()) != 0) {
            std::string err_log;
            if (std::ifstream ifs(log_file); ifs.is_open()) {
                err_log.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            }
            ThrowFakeluaException(std::format("flua_rt.load_gcc: gcc compile failed for {}: {}", file_name, err_log));
        }

#if defined(_WIN32)
        HMODULE dl = LoadLibraryA(so_file.c_str());
        if (!dl) {
            ThrowFakeluaException(std::format("flua_rt.load_gcc: LoadLibrary failed for {}", so_file));
        }
        auto sym_of = [dl](const char *name) -> void * { return reinterpret_cast<void *>(GetProcAddress(dl, name)); };
        void *dl_handle = reinterpret_cast<void *>(dl);
#else
        void *dl_handle = dlopen(so_file.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!dl_handle) {
            ThrowFakeluaException(std::format("flua_rt.load_gcc: dlopen failed for {}: {}", so_file, dlerror() ? dlerror() : "unknown"));
        }
        auto sym_of = [dl_handle](const char *name) -> void * { return dlsym(dl_handle, name); };
#endif

        const auto handle = std::make_shared<GCCHandle>(child, c_file, so_file, log_file, dl_handle, work);
        wguard.transferred = true;

        void *bind = sym_of("__fakelua_bind");
        auto *manifest = static_cast<const FlAotFunction *>(sym_of("__fakelua_aot_manifest"));
        auto *cnt = static_cast<const unsigned int *>(sym_of("__fakelua_aot_manifest_count"));
        if (!bind || !manifest || !cnt) {
            ThrowFakeluaException(std::format("flua_rt.load_gcc: missing manifest or bind symbol for {}", file_name));
        }

        handle->SetLuaLoc(BindGeneratedCode(bind, child, JIT_GCC, file_name));
        child->RetainJitHandle(handle);

        const uint64_t anon_seq = child->NextAnonFnSeq();
        const void *init_addr = nullptr;
        for (unsigned i = 0; i < *cnt; ++i) {
            const auto &e = manifest[i];
            const std::string vm_name = std::string_view(e.lua_name).starts_with("__fl_func_")
                                                ? std::format("{}#{}", e.lua_name, anon_seq)
                                                : std::string(e.lua_name);
            child->GetVM().RegisterFunction(VmFunction(vm_name, e.params_count, JIT_GCC, const_cast<void *>(e.addr), handle, e.is_vararg != 0));
            if (std::strcmp(e.lua_name, kInitFunctionName) == 0) {
                init_addr = e.addr;
            }
        }

        if (init_addr) {
            State::ConstAllocScope const_alloc(child);
            inter::DispatchCall(child, const_cast<void *>(init_addr), nullptr, 0, JIT_GCC);
        }
    }
#endif // !__EMSCRIPTEN__

    void LoadBytecode(int64_t vm_id, std::string_view blob, const std::string &file_name) {
        ChildVm *vm = RequireVm(vm_id);
        LoadBytecodeToState(vm->GetState(), blob, file_name);
    }

    static void LoadBytecodeToState(State *child, std::string_view blob, const std::string &file_name) {

        BytecodeReader rd(blob);
        if (!rd.CheckMagic("FLBC0001")) {
            ThrowFakeluaException("flua_rt.load_bc: invalid bytecode magic");
        }

        auto unit = std::make_shared<InterpUnit>();
        unit->state = child;
        unit->file_name = file_name;

        const uint32_t n_globals = rd.ReadU32();
        for (uint32_t i = 0; i < n_globals; ++i) {
            unit->globals[rd.ReadString()] = interp_rt::Nil();
        }

        const uint32_t n_protos = rd.ReadU32();
        unit->protos.reserve(n_protos);
        std::vector<std::vector<uint32_t>> child_indices(n_protos);
        for (uint32_t i = 0; i < n_protos; ++i) {
            auto p = std::make_unique<FuncProto>();
            p->unit = unit.get();
            p->name = rd.ReadString();
            p->param_count = static_cast<int>(rd.ReadU32());
            p->is_vararg = rd.ReadU8() != 0;
            p->max_stack = static_cast<int>(rd.ReadU32());
            p->uses_boxes = rd.ReadU8() != 0;

            const uint32_t n_consts = rd.ReadU32();
            p->constants.reserve(n_consts);
            for (uint32_t c = 0; c < n_consts; ++c) {
                const uint8_t tag = rd.ReadU8();
                CVar cv{};
                if (tag == 0) {
                    cv = interp_rt::Nil();
                } else if (tag == 1) {
                    cv = interp_rt::Bool(rd.ReadU8() != 0);
                } else if (tag == 2) {
                    cv = interp_rt::Int(rd.ReadI64());
                } else if (tag == 3) {
                    const std::string fstr = rd.ReadString();
                    double dv = 0.0;
                    if (fstr == "inf" || fstr == "+inf") {
                        dv = std::numeric_limits<double>::infinity();
                    } else if (fstr == "-inf") {
                        dv = -std::numeric_limits<double>::infinity();
                    } else if (fstr == "nan" || fstr == "-nan") {
                        dv = std::numeric_limits<double>::quiet_NaN();
                    } else {
                        dv = std::strtod(fstr.c_str(), nullptr);
                    }
                    cv = interp_rt::Float(dv);
                } else if (tag == 4) {
                    const std::string s = rd.ReadString();
                    cv.type_ = static_cast<int>(VarType::StringId);
                    cv.data_.i = child->GetConstString().Alloc(s);
                } else {
                    ThrowFakeluaException(std::format("flua_rt.load_bc: unknown constant tag {}", tag));
                }
                p->constants.push_back(cv);
            }

            const uint32_t n_upvals = rd.ReadU32();
            p->upvalues.reserve(n_upvals);
            for (uint32_t u = 0; u < n_upvals; ++u) {
                UpvalDesc uv;
                uv.in_stack = rd.ReadU8() != 0;
                uv.idx = rd.ReadU16();
                p->upvalues.push_back(uv);
            }

            const uint32_t n_children = rd.ReadU32();
            child_indices[i].reserve(n_children);
            for (uint32_t ch = 0; ch < n_children; ++ch) {
                child_indices[i].push_back(rd.ReadU32());
            }

            const uint32_t n_code = rd.ReadU32();
            p->code.reserve(n_code);
            p->lineinfo.reserve(n_code);
            for (uint32_t k = 0; k < n_code; ++k) {
                const uint8_t op = rd.ReadU8();
                if (op >= static_cast<uint8_t>(Op::COUNT)) {
                    ThrowFakeluaException(std::format("flua_rt.load_bc: invalid opcode {}", op));
                }
                Inst inst;
                inst.op = static_cast<Op>(op);
                inst.a = rd.ReadU8();
                inst.b = rd.ReadU8();
                inst.c = rd.ReadU8();
                inst.sbx = rd.ReadI32();
                const int32_t line = rd.ReadI32();
                p->code.push_back(inst);
                p->lineinfo.push_back(line);
            }
            p->call_cache.resize(p->code.size());
            unit->protos.push_back(std::move(p));
        }

        for (uint32_t i = 0; i < n_protos; ++i) {
            auto &dst = unit->protos[i]->child_protos;
            dst.reserve(child_indices[i].size());
            for (uint32_t idx: child_indices[i]) {
                if (idx >= n_protos) {
                    ThrowFakeluaException(std::format("flua_rt.load_bc: child proto index {} out of range", idx));
                }
                dst.push_back(unit->protos[idx].get());
            }
        }

        const uint32_t n_local_funcs = rd.ReadU32();
        for (uint32_t i = 0; i < n_local_funcs; ++i) {
            const std::string lname = rd.ReadString();
            const uint32_t idx = rd.ReadU32();
            if (idx >= n_protos) {
                ThrowFakeluaException("flua_rt.load_bc: local func proto index out of range");
            }
            unit->local_funcs[lname] = unit->protos[idx].get();
        }

        const auto handle = std::static_pointer_cast<JITHandle>(unit);
        child->RetainJitHandle(handle);

        const uint32_t n_exports = rd.ReadU32();
        for (uint32_t i = 0; i < n_exports; ++i) {
            const std::string ename = rd.ReadString();
            const uint32_t idx = rd.ReadU32();
            if (idx >= n_protos) {
                ThrowFakeluaException("flua_rt.load_bc: export proto index out of range");
            }
            FuncProto *p = unit->protos[idx].get();
            child->GetVM().RegisterFunction(VmFunction(ename, p->param_count, JIT_INTERP, TagInterpProto(p), handle, p->is_vararg));
        }

        const int32_t init_idx = rd.ReadI32();
        if (init_idx >= 0) {
            if (static_cast<uint32_t>(init_idx) >= n_protos) {
                ThrowFakeluaException("flua_rt.load_bc: init proto index out of range");
            }
            unit->init_proto = unit->protos[static_cast<size_t>(init_idx)].get();
        }

        auto sync_vm_version = [&]() {
            const uint64_t vm_ver = *child->GetVM().VersionPtr();
            unit->vm_version = vm_ver;
            for (auto &p: unit->protos) {
                p->self_tail_vm_version = vm_ver;
            }
        };
        sync_vm_version();

        if (unit->init_proto) {
            State::ConstAllocScope const_alloc(child);
            InterpreterExecute(child, unit->init_proto, nullptr, 0, nullptr);
            sync_vm_version();
        }
    }

    int RunLifecycle(int64_t vm_id, int jit_type, bool once) {
        ChildVm *vm = RequireVm(vm_id);
        State *child = vm->GetState();
        const auto jit = static_cast<JITType>(jit_type);

        constexpr const char *kInit = "main.init";
        constexpr const char *kUpdate = "main.update";
        constexpr const char *kFini = "main.fini";

        auto report_missing = [](const char *name) -> int {
            std::cerr << "flua: entry '" << name << "' not found.\n"
                      << "      flua always calls init / update / fini from package \"main\"; the script needs:\n"
                      << "        package \"main\"\n"
                      << "        function init() ... end\n"
                      << "        function update() ... end\n"
                      << "        function fini() ... end\n";
            return 1;
        };

        if (!HasEntryFunction(child, jit, kInit)) {
            return report_missing(kInit);
        }
        const bool loop = !once;
        if (loop && !HasEntryFunction(child, jit, kUpdate)) {
            return report_missing(kUpdate);
        }
        if (!HasEntryFunction(child, jit, kFini)) {
            return report_missing(kFini);
        }

        auto read_entry_code = [&](const char *name) -> int {
            int code = 0;
            Call(child, jit, name, code);
            return code;
        };

        int exit_code = 0;
        bool init_ok = false;
        try {
            const int init_code = read_entry_code(kInit);
            if (init_code != 0) {
                exit_code = init_code;
                std::cerr << "flua: init returned " << init_code << ", exit\n";
            } else {
                init_ok = true;
            }
        } catch (const std::exception &e) {
            std::cerr << "flua: init failed: " << e.what() << "\n";
            exit_code = 1;
        }

        if (init_ok && loop) {
            while (!vm->exit_requested.load(std::memory_order_acquire)) {
                int update_code = 0;
                try {
                    update_code = read_entry_code(kUpdate);
                } catch (const std::exception &e) {
                    std::cerr << "flua: update failed: " << e.what() << "\n";
                    exit_code = 1;
                    break;
                }
                if (update_code != 0) {
                    exit_code = update_code;
                    break;
                }
            }
        }

        if (init_ok && exit_code == 0 && vm->exit_requested.load(std::memory_order_acquire)) {
            exit_code = vm->exit_code.load(std::memory_order_relaxed);
        }

        if (init_ok) {
            try {
                (void) read_entry_code(kFini);
            } catch (const std::exception &e) {
                std::cerr << "flua: fini failed: " << e.what() << "\n";
                exit_code = 1;
            }
        }
        return exit_code;
    }

    static CVar MakeResultPair(State *s, bool ok, const std::string &err) {
        CVar multi = inter::AllocMultiCVar(s, 2);
        inter::SetMultiCVarElement(multi, 0, inter::NativeToFakeluaBool(s, ok));
        inter::SetMultiCVarElement(multi, 1, ok ? NativeNil(s) : inter::NativeToFakeluaString(s, err));
        return multi;
    }

private:
    ChildVm *RequireVm(int64_t vm_id) {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = vms_.find(vm_id);
        if (it == vms_.end() || !it->second) {
            ThrowFakeluaException(std::format("flua_rt: invalid vm_id {}", vm_id));
        }
        return it->second.get();
    }

    static std::string ShellQuote(const std::string &s) {
#if defined(_WIN32)
        std::string out = "\"";
        for (char c: s) {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        out += '"';
        return out;
#else
        std::string out = "'";
        for (char c: s) {
            if (c == '\'') out += "'\\''";
            else out += c;
        }
        out += "'";
        return out;
#endif
    }

    std::mutex mu_;
    std::unordered_map<int64_t, std::unique_ptr<ChildVm>> vms_;
    int64_t next_id_ = 1;
};

}// namespace

void LoadBytecodeIntoState(State *s, std::string_view blob, const std::string &file_name) {
    SelfhostRuntimeBridge::LoadBytecodeToState(s, blob, file_name);
}

void RegisterSelfhostRuntimeApi(State *s) {
    auto bridge = std::make_shared<SelfhostRuntimeBridge>();

    RegisterNativeFunction(s, "flua_rt.create_vm", 0, true, [bridge](State *state, CVar *args, int n) -> CVar {
        const int log_level = static_cast<int>(GetNativeIntArg(state, args, n, 0, static_cast<int>(LogLevel::Warn)));
        std::vector<std::string> prog_args;
        if (n >= 2 && args[1].type_ == static_cast<int>(VarType::Table)) {
            for (int64_t i = 1;; ++i) {
                CVar item = table::TableHelper::GetTableInt(state, args[1], i);
                if (item.type_ == static_cast<int>(VarType::Nil)) break;
                prog_args.push_back(inter::FakeluaToNative<std::string>(state, item));
            }
        }
        return inter::NativeToFakeluaInt(state, bridge->CreateVm(log_level, std::move(prog_args)));
    });

    RegisterNativeFunction(s, "flua_rt.destroy_vm", 1, false, [bridge](State *state, CVar *args, int n) -> CVar {
        const int64_t vm_id = GetNativeIntArg(state, args, n, 0, 0);
        bridge->DestroyVm(vm_id);
        return NativeNil(state);
    });

    RegisterNativeFunction(s, "flua_rt.load_tcc", 3, true, [bridge](State *state, CVar *args, int n) -> CVar {
        const int64_t vm_id = GetNativeIntArg(state, args, n, 0, 0);
        const std::string c_code = inter::FakeluaToNative<std::string>(state, inter::GetNativeArg(state, args, n, 1));
        const std::string file_name = inter::FakeluaToNative<std::string>(state, inter::GetNativeArg(state, args, n, 2));
        const bool debug_mode = n >= 4 && inter::FakeluaToNative<bool>(state, args[3]);
        try {
            bridge->LoadTcc(vm_id, c_code, file_name, debug_mode);
            return SelfhostRuntimeBridge::MakeResultPair(state, true, {});
        } catch (const std::exception &e) {
            return SelfhostRuntimeBridge::MakeResultPair(state, false, e.what());
        }
    });

    RegisterNativeFunction(s, "flua_rt.load_gcc", 3, true, [bridge](State *state, CVar *args, int n) -> CVar {
        const int64_t vm_id = GetNativeIntArg(state, args, n, 0, 0);
        const std::string c_code = inter::FakeluaToNative<std::string>(state, inter::GetNativeArg(state, args, n, 1));
        const std::string file_name = inter::FakeluaToNative<std::string>(state, inter::GetNativeArg(state, args, n, 2));
        const bool debug_mode = n >= 4 && inter::FakeluaToNative<bool>(state, args[3]);
        try {
            bridge->LoadGcc(vm_id, c_code, file_name, debug_mode);
            return SelfhostRuntimeBridge::MakeResultPair(state, true, {});
        } catch (const std::exception &e) {
            return SelfhostRuntimeBridge::MakeResultPair(state, false, e.what());
        }
    });

    RegisterNativeFunction(s, "flua_rt.load_bc", 3, false, [bridge](State *state, CVar *args, int n) -> CVar {
        const int64_t vm_id = GetNativeIntArg(state, args, n, 0, 0);
        const std::string blob = inter::FakeluaToNative<std::string>(state, inter::GetNativeArg(state, args, n, 1));
        const std::string file_name = inter::FakeluaToNative<std::string>(state, inter::GetNativeArg(state, args, n, 2));
        try {
            bridge->LoadBytecode(vm_id, blob, file_name);
            return SelfhostRuntimeBridge::MakeResultPair(state, true, {});
        } catch (const std::exception &e) {
            return SelfhostRuntimeBridge::MakeResultPair(state, false, e.what());
        }
    });

    RegisterNativeFunction(s, "flua_rt.run_lifecycle", 3, false, [bridge](State *state, CVar *args, int n) -> CVar {
        const int64_t vm_id = GetNativeIntArg(state, args, n, 0, 0);
        const int jit_type = static_cast<int>(GetNativeIntArg(state, args, n, 1, 0));
        const bool once = inter::FakeluaToNative<bool>(state, inter::GetNativeArg(state, args, n, 2));
        return inter::NativeToFakeluaInt(state, bridge->RunLifecycle(vm_id, jit_type, once));
    });

    RegisterNativeFunction(s, "flua_rt.set_log_level", 1, false, [](State *state, CVar *args, int n) -> CVar {
        const int level = static_cast<int>(GetNativeIntArg(state, args, n, 0, static_cast<int>(LogLevel::Warn)));
        SetDebugLogLevel(state, level);
        return NativeNil(state);
    });

    RegisterNativeFunction(s, "flua_rt.version", 0, false, [](State *state, CVar *, int) -> CVar {
        return inter::NativeToFakeluaString(state, FAKELUA_VERSION_STRING);
    });
}

}// namespace fakelua::runtime
