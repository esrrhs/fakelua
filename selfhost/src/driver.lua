-- 纯 Lua 编译驱动：CLI 解析、目录/多文件收集、AOT 胶水生成、FLSDK001 单 exe 载荷处理与 GCC/TCC 构建链接。

package "driver"

function read_all(path)
    local f = io.open(path, "r")
    if f == nil then
        return nil
    end
    local content = f:read("*a")
    f:close()
    if content == nil then
        content = ""
    end
    return content
end

function write_all(path, content)
    local f = io.open(path, "w")
    if f == nil then
        return false
    end
    f:write(content)
    f:close()
    return true
end

function shell_quote(s)
    return "'" .. string.gsub(s, "'", "'\\''") .. "'"
end

function run_cmd(cmd)
    print(cmd)
    local ok = os.execute(cmd)
    return ok ~= nil and ok ~= false
end

local function c_escape_str(s)
    local out = {}
    local n = 0
    for i = 1, #s do
        local b = string.byte(s, i)
        if b == 92 then
            n = n + 1
            out[n] = "\\\\"
        elseif b == 34 then
            n = n + 1
            out[n] = "\\\""
        elseif b == 10 then
            n = n + 1
            out[n] = "\\n"
        elseif b == 13 then
            n = n + 1
            out[n] = "\\r"
        elseif b == 9 then
            n = n + 1
            out[n] = "\\t"
        else
            n = n + 1
            out[n] = string.char(b)
        end
    end
    return table.concat(out)
end

-- 从运行时头同目录（包内 include/）或仓库 include/fakelua.h 读版本号，供 _VERSION 折叠
function detect_version(hdrp, version_override)
    if version_override ~= nil and version_override ~= "" then
        return version_override
    end
    -- 内嵌运行时头或空目录旁无 fakelua.h：先 os.isfile 再读，避免 io.open ERROR 日志。
    local dir = nil
    if hdrp ~= nil and hdrp ~= "" and hdrp ~= "<embedded>" then
        dir = string.match(hdrp, "^(.*)/[^/]+$")
    end
    local candidates = {}
    if dir ~= nil then
        candidates[#candidates + 1] = dir .. "/fakelua.h"
        candidates[#candidates + 1] = dir .. "/../../include/fakelua.h"
    end
    candidates[#candidates + 1] = "include/fakelua.h"
    for i = 1, #candidates do
        local path = candidates[i]
        if os.isfile(path) then
            local content = read_all(path)
            if content ~= nil then
                local ver = string.match(content, "FAKELUA_VERSION_STRING%s+\"(.-)\"")
                if ver ~= nil then
                    return ver
                end
            end
        end
    end
    return nil
end

-- 符号清单解析：每行 "<kind> <name>"（kind=func|value|root），# 开头为注释
function parse_symbols_text(content)
    local symbols = {}
    if content == nil or content == "" then
        return symbols
    end
    for line in string.gmatch(content, "[^\n]+") do
        local kind, name = string.match(line, "^%s*(%S+)%s+(%S+)%s*$")
        if kind ~= nil and string.sub(line, 1, 1) ~= "#" then
            symbols[name] = kind
        end
    end
    return symbols
end

function read_symbols(path)
    local content = read_all(path)
    if content == nil then
        return nil
    end
    return parse_symbols_text(content)
end

-- 收集输入 Lua 文件：每个输入项可以是单个 .lua 文件或目录（目录内按字节字典序收集全部 .lua）。
function collect_lua_files(inputs)
    local files = {}
    local nfiles = 0
    for i = 1, #inputs do
        local p = inputs[i]
        if os.isdir(p) then
            local entries = os.listdir(p)
            if entries == nil then
                print("selfhost compiler: cannot list directory " .. p)
                return nil
            end
            local dir_files = {}
            local nd = 0
            for j = 1, #entries do
                local name = entries[j]
                if string.sub(name, -4) == ".lua" then
                    local full = os.join(p, name)
                    if os.isfile(full) then
                        nd = nd + 1
                        dir_files[nd] = full
                    end
                end
            end
            if nd == 0 then
                print("selfhost compiler: no .lua file under " .. p)
                return nil
            end
            table.sort(dir_files, function(a, b)
                return parser.str_less(a, b)
            end)
            for j = 1, nd do
                nfiles = nfiles + 1
                files[nfiles] = dir_files[j]
            end
        else
            nfiles = nfiles + 1
            files[nfiles] = p
        end
    end
    if nfiles == 0 then
        print("selfhost compiler: no input files provided")
        return nil
    end
    return files
end

-- AOT 胶水模板（与 cmd/main.cpp 的 BuildAotGlueMain 同一语义；两处各持一份，改一处须改另一处）。
local kGlueHead = [====[
#include "fakelua.h"
#include "jit/code_binding.h"
#include "jit/vm_function.h"
#include "native/table/native_table.h"
#include "state/state.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <vector>

using namespace fakelua;

extern "C" {
typedef struct FlAotFunction {
    const char *lua_name;
    const void *addr;
    int params_count;
    int is_vararg;
} FlAotFunction;
typedef void *(*FlAotBindFn)(void *, void *, void *, const char *, int64_t (*)(void *, const char *, size_t), void *, const void *, void *, int *, const bool *);
]====]

local kGlueMid = [====[
}

namespace {
struct FlAotUnit {
    const char *name;
    FlAotBindFn bind;
    const FlAotFunction *manifest;
    unsigned int manifest_count;
};
std::atomic<bool> g_aot_exit_requested{false};
std::atomic<int> g_aot_exit_code{0};
int ReadAotEntryCode(State *s, const char *name) {
    int code = 0;
    Call(s, JIT_GCC, name, code);
    return code;
}
}// namespace

int main(int argc, char **argv) {
    std::vector<std::string> program_args;
    for (int i = 1; i < argc; ++i) program_args.emplace_back(argv[i]);
    StateConfig cfg;
    cfg.log_level = LogLevel::Warn;
    const FakeluaStateGuard guard{cfg};
    State *s = guard.GetState();
    s->SetProgramArgs(std::move(program_args));
    try {
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *state, CVar *args, int n) -> CVar {
            g_aot_exit_code.store(static_cast<int>(GetNativeIntArg(state, args, n, 0, 0)));
            g_aot_exit_requested.store(true);
            return NativeNil(state);
        });
        // flua.args()：兼容旧样例；新代码优先用 os.argc()/os.argv(i)/os.args()。
        // 与 cmd/main.cpp 的 BuildAotGlueMain 同一语义，改一处须改另一处。
        RegisterNativeFunction(s, "flua.args", 0, false, [](State *state, CVar *, int) -> CVar {
            const auto &pargs = state->GetProgramArgs();
            CVar tbl = table::TableHelper::CreateTable(state);
            for (size_t i = 0; i < pargs.size(); ++i) {
                table::TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaString(state, pargs[i]));
            }
            return tbl;
        });
        const FlAotUnit kUnits[] = {
]====]

local kGlueTail = [====[
        };
        std::vector<const void *> init_addrs;
        init_addrs.reserve(sizeof(kUnits) / sizeof(kUnits[0]));
        for (const auto &unit : kUnits) {
            (void) BindGeneratedCode(reinterpret_cast<void *>(unit.bind), s, JIT_GCC, unit.name);
            const uint64_t anon_seq = s->NextAnonFnSeq();
            for (unsigned i = 0; i < unit.manifest_count; ++i) {
                const auto &e = unit.manifest[i];
                const std::string vm_name = std::string_view(e.lua_name).starts_with("__fl_func_")
                                                  ? std::format("{}#{}", e.lua_name, anon_seq)
                                                  : std::string(e.lua_name);
                s->GetVM().RegisterFunction(VmFunction(vm_name, e.params_count, JIT_GCC,
                                                        const_cast<void *>(e.addr), JITHandlePtr{}, e.is_vararg != 0));
                if (std::strcmp(e.lua_name, "__fakelua_init") == 0) init_addrs.push_back(e.addr);
            }
        }
        if (!init_addrs.empty()) {
            State::ConstAllocScope const_alloc(s);
            for (const void *init_addr : init_addrs) {
                inter::DispatchCall(s, const_cast<void *>(init_addr), nullptr, 0, JIT_GCC);
            }
        }
        if (!HasEntryFunction(s, JIT_GCC, "main.init")) {
            std::fprintf(stderr, "aot: entry 'main.init' not found (script must define package \"main\" with function init)\n");
            return 1;
        }
        const int init_code = ReadAotEntryCode(s, "main.init");
        if (init_code != 0) {
            std::fprintf(stderr, "aot: init returned %d, exit\n", init_code);
            return init_code;
        }
        int exit_code = 0;
        if (HasEntryFunction(s, JIT_GCC, "main.update")) {
            while (!g_aot_exit_requested.load()) {
                const int update_code = ReadAotEntryCode(s, "main.update");
                if (update_code != 0) {
                    exit_code = update_code;
                    break;
                }
            }
        }
        if (exit_code == 0 && g_aot_exit_requested.load()) exit_code = g_aot_exit_code.load();
        if (HasEntryFunction(s, JIT_GCC, "main.fini")) {
            (void) ReadAotEntryCode(s, "main.fini");
        }
        return exit_code;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "aot: %s\n", e.what());
        return 1;
    }
}
]====]

function glue_main(units)
    if units == nil or #units == 0 then
        units = { { name = "<aot>", prefix = "" } }
    end
    local parts = { kGlueHead }
    local np = 1
    for i = 1, #units do
        local pfx = units[i].prefix or ""
        np = np + 1
        parts[np] = "extern const FlAotFunction " .. pfx .. "__fakelua_aot_manifest[];\n"
        np = np + 1
        parts[np] = "extern const unsigned int " .. pfx .. "__fakelua_aot_manifest_count;\n"
        np = np + 1
        parts[np] = "extern void *" .. pfx .. "__fakelua_bind(void *, void *, void *, const char *, int64_t (*)(void *, const char *, size_t), void *, const void *, void *, int *, const bool *);\n"
    end
    np = np + 1
    parts[np] = kGlueMid
    for i = 1, #units do
        local u = units[i]
        local pfx = u.prefix or ""
        local name = u.name or "<aot>"
        np = np + 1
        parts[np] = '            {"' .. c_escape_str(name) .. '", &' .. pfx .. '__fakelua_bind, ' ..
            pfx .. '__fakelua_aot_manifest, ' .. pfx .. '__fakelua_aot_manifest_count},\n'
    end
    np = np + 1
    parts[np] = kGlueTail
    return table.concat(parts)
end

-- 单 exe 形态：compiler_v1/v2 末尾可带 FLSDK001 载荷（tar：lib/*.a + 头 + deps）。
-- --deps 未设时从自身 exe 解出 SDK；链接出的下一代 exe 会继承同一载荷。

local function read_u64_le(bytes)
    local n = 0
    local base = 1
    local i = 1
    while i <= 8 do
        n = n + string.byte(bytes, i) * base
        base = base * 256
        i = i + 1
    end
    return n
end

function self_exe_path()
    -- 必须在本进程内解析：io.popen("readlink /proc/self/exe") 会落到子进程自身。
    local path = os.canonical("/proc/self/exe")
    if path == nil or path == "" then
        return nil
    end
    return path
end

-- 读取 exe 末尾 FLSDK001 载荷信息：返回 payload_size, payload_offset；失败返回 nil。
function sdk_trailer_info(exe_path)
    local f = io.open(exe_path, "rb")
    if f == nil then
        return nil
    end
    local sz = f:seek("end")
    if sz == nil or sz < 16 then
        f:close()
        return nil
    end
    f:seek("set", sz - 8)
    local magic = f:read(8)
    if magic ~= "FLSDK001" then
        f:close()
        return nil
    end
    f:seek("set", sz - 16)
    local size_bytes = f:read(8)
    f:close()
    if size_bytes == nil or #size_bytes ~= 8 then
        return nil
    end
    local payload_size = read_u64_le(size_bytes)
    if payload_size <= 0 or payload_size + 16 > sz then
        return nil
    end
    return payload_size, sz - 16 - payload_size
end

-- 从 self exe 解出 SDK 到 dest_dir，返回 dest_dir/fakelua_aot_deps.txt 路径或 nil。
function extract_embedded_sdk(exe_path, dest_dir)
    local payload_size, payload_off = sdk_trailer_info(exe_path)
    if payload_size == nil then
        print("selfhost driver: no embedded FLSDK001 sdk in " .. exe_path)
        return nil
    end
    if not run_cmd("mkdir -p " .. shell_quote(dest_dir)) then
        return nil
    end
    local tar_path = dest_dir .. "/.sdk.tar"
    -- 用 dd 按偏移抽出载荷，避免 Lua 读数百 MB。
    local dd = "dd if=" .. shell_quote(exe_path) .. " of=" .. shell_quote(tar_path) ..
        " bs=1M iflag=skip_bytes,count_bytes skip=" .. tostring(payload_off) ..
        " count=" .. tostring(payload_size) .. " status=none"
    if not run_cmd(dd) then
        print("selfhost driver: failed to extract sdk tar from " .. exe_path)
        return nil
    end
    if not run_cmd("tar -xf " .. shell_quote(tar_path) .. " -C " .. shell_quote(dest_dir)) then
        print("selfhost driver: failed to untar sdk")
        return nil
    end
    os.execute("rm -f " .. shell_quote(tar_path))
    local deps = dest_dir .. "/fakelua_aot_deps.txt"
    local check = io.open(deps, "r")
    if check == nil then
        print("selfhost driver: extracted sdk missing fakelua_aot_deps.txt")
        return nil
    end
    check:close()
    return deps
end

-- 把 src exe 的 FLSDK001 载荷追加到 dst exe（先剥掉 dst 旧载荷）。
function propagate_embedded_sdk(src_exe, dst_exe)
    local payload_size, payload_off = sdk_trailer_info(src_exe)
    if payload_size == nil then
        print("selfhost driver: cannot propagate sdk; source has no FLSDK001: " .. src_exe)
        return false
    end
    local trailer_len = payload_size + 16
    -- 若 dst 已有载荷，先剥离
    local dst_payload_size = sdk_trailer_info(dst_exe)
    if dst_payload_size ~= nil then
        local f = io.open(dst_exe, "rb")
        if f == nil then
            return false
        end
        local sz = f:seek("end")
        f:close()
        local keep = sz - dst_payload_size - 16
        if keep > 0 then
            if not run_cmd("head -c " .. tostring(keep) .. " " .. shell_quote(dst_exe) .. " > " .. shell_quote(dst_exe .. ".strip")) then
                return false
            end
            if not run_cmd("mv " .. shell_quote(dst_exe .. ".strip") .. " " .. shell_quote(dst_exe)) then
                return false
            end
            os.execute("chmod +x " .. shell_quote(dst_exe))
        end
    end
    local cmd = "tail -c " .. tostring(trailer_len) .. " " .. shell_quote(src_exe) .. " >> " .. shell_quote(dst_exe)
    if not run_cmd(cmd) then
        print("selfhost driver: failed to append sdk trailer to " .. dst_exe)
        return false
    end
    return true
end

function build_executable(prog_paths, glue_path, exe_path, deps_path, workdir, drv)
    local deps_content = read_all(deps_path)
    if deps_content == nil then
        print("selfhost driver: cannot read deps " .. tostring(deps_path))
        return false
    end
    local deps_dir = string.match(deps_path, "^(.*)/[^/]+$")
    if deps_dir == nil then
        deps_dir = "."
    end
    local includes = {}
    local defines = {}
    local libs = {}
    local libflags = {}
    local n_includes = 0
    local n_defines = 0
    local n_libs = 0
    local n_libflags = 0
    -- 不用 string.gmatch 迭代：按字节扫行更稳。
    local pos = 1
    local deps_len = string.len(deps_content)
    while pos <= deps_len do
        local nl = string.find(deps_content, "\n", pos, true)
        local line
        if nl == nil then
            line = string.sub(deps_content, pos)
            pos = deps_len + 1
        else
            line = string.sub(deps_content, pos, nl - 1)
            pos = nl + 1
        end
        if string.sub(line, -1) == "\r" then
            line = string.sub(line, 1, string.len(line) - 1)
        end
        local eq = string.find(line, "=", 1, true)
        if eq ~= nil then
            local key = string.sub(line, 1, eq - 1)
            local value = string.sub(line, eq + 1)
            if key ~= "" and value ~= "" then
                if key == "LIBRARY" then
                    n_libs = n_libs + 1
                    if string.sub(value, 1, 1) == "/" then
                        libs[n_libs] = value
                    else
                        libs[n_libs] = deps_dir .. "/" .. value
                    end
                elseif key == "INCLUDE_DIR" then
                    n_includes = n_includes + 1
                    if string.sub(value, 1, 1) == "/" then
                        includes[n_includes] = value
                    else
                        includes[n_includes] = deps_dir .. "/" .. value
                    end
                elseif key == "DEFINE" then
                    n_defines = n_defines + 1
                    defines[n_defines] = value
                elseif key == "LIBFLAG" then
                    n_libflags = n_libflags + 1
                    libflags[n_libflags] = value
                end
            end
        end
    end
    if n_libs == 0 then
        print("selfhost driver: no LIBRARY entries in " .. deps_path)
        return false
    end
    if drv == nil then
        drv = {}
    end
    local toolchain = drv.toolchain
    if toolchain == nil or toolchain == "" then
        toolchain = "gcc"
    end
    local cc = drv.cc
    local cxx = drv.cxx
    if toolchain == "tcc" then
        if cc == nil or cc == "" then
            cc = "tcc"
        end
    elseif cc == nil or cc == "" then
        cc = "gcc"
    end
    if cxx == nil or cxx == "" then
        cxx = "g++"
    end
    if not run_cmd("mkdir -p " .. shell_quote(workdir)) then
        return false
    end
    local obj_paths = {}
    local n_objs = 0
    for i = 1, #prog_paths do
        local obj = workdir .. "/u" .. tostring(i - 1) .. ".o"
        local opt = (drv.debug_mode == true) and "-O0" or "-O1"
        if not run_cmd(cc .. " " .. opt .. " -c " .. shell_quote(prog_paths[i]) .. " -o " .. shell_quote(obj)) then
            print("selfhost driver: C compile failed on " .. prog_paths[i] .. " (workdir kept: " .. workdir .. ")")
            return false
        end
        n_objs = n_objs + 1
        obj_paths[n_objs] = obj
    end
    local glue_o = workdir .. "/glue.o"
    local opt = (drv.debug_mode == true) and "-O0" or "-O1"
    local glue_cmd = cxx .. " " .. opt .. " -std=c++23"
    for i = 1, n_defines do
        glue_cmd = glue_cmd .. " -D" .. defines[i]
    end
    for i = 1, n_includes do
        glue_cmd = glue_cmd .. " -I" .. shell_quote(includes[i])
    end
    glue_cmd = glue_cmd .. " -c " .. shell_quote(glue_path) .. " -o " .. shell_quote(glue_o)
    if not run_cmd(glue_cmd) then
        print("selfhost driver: glue compile failed (workdir kept: " .. workdir .. ")")
        return false
    end
    local link_cmd = cxx .. " " .. opt .. " -pthread " .. shell_quote(glue_o)
    for i = 1, n_objs do
        link_cmd = link_cmd .. " " .. shell_quote(obj_paths[i])
    end
    local grouped = drv.no_start_group ~= true
    if grouped then
        link_cmd = link_cmd .. " -Wl,--start-group"
    end
    for i = 1, n_libs do
        link_cmd = link_cmd .. " " .. shell_quote(libs[i])
    end
    if grouped then
        link_cmd = link_cmd .. " -Wl,--end-group"
    end
    for i = 1, n_libflags do
        link_cmd = link_cmd .. " " .. libflags[i]
    end
    link_cmd = link_cmd .. " -o " .. shell_quote(exe_path)
    if not run_cmd(link_cmd) then
        print("selfhost driver: link failed (workdir kept: " .. workdir .. ")")
        return false
    end
    if drv.keep_work ~= true then
        os.execute("rm -rf " .. shell_quote(workdir))
    end
    return true
end

-- CLI：兼容原有自举编译参数与完整 flua 宿主参数。程序启动参数经 os.argc()/os.argv(i) 读取。
-- 用法：
--   flua <file.lua | dir/> [script-args...] [--once] [--jit_type=0|1|2] [--mode=default|kernel] [--debug] [--log_level=n]
--   flua <file.lua | dir/>... --aot_out=<exe> [--mode=default|kernel] [--debug] [--toolchain=gcc|tcc]
--   compiler [options] <in.lua | in-dir> <out.c | out-dir> [glue-out] [runtime-hdr] [exe] [deps]
function print_usage()
    print("usage: flua <file.lua | dir/> [options]")
    print("")
    print("Fixed entry points, always package \"main\":")
    print("  package \"main\"")
    print("  function init() ... end      called once at startup")
    print("  function update() ... end    called every frame")
    print("  function fini() ... end      called once before exit")
    print("")
    print("Options:")
    print("  --once                       run init + fini only, without the update loop")
    print("  --jit_type=0|1|2             0=tcc (default), 1=gcc, 2=interp")
    print("  --aot_out=<exe>              compile script(s)/dir to standalone executable")
    print("  --mode=default|kernel        language profile (kernel rejects floats and '/')")
    print("  --debug                      enable debug mode (-O0)")
    print("  --log_level=0..6             min log level (default 3=Warn)")
    print("  --version                    print version and exit")
    print("  --help                       print this usage message")
end

local function has_suffix(s, suf)
    return #s >= #suf and string.sub(s, #s - #suf + 1) == suf
end

function parse_cli()
    local n = os.argc()
    if n == 0 then
        return { action = "help" }
    end
    local inputs = {}
    local n_inputs = 0
    local outp = nil
    local hdrp = nil
    local gluep = nil
    local exep = nil
    local depsp = nil
    local bc_out = nil
    local mode = nil
    local version = nil
    local symbols = nil
    local toolchain = nil
    local cc = nil
    local cxx = nil
    local workdir = nil
    local keep_work = false
    local no_start_group = false
    local once = false
    local debug_mode = false
    local jit_type = 0
    local jit_type_explicit = false
    local log_level = 3
    local has_run_flag = false
    local has_compiler_flag = false
    local has_aot_out = false
    local show_version = false
    local show_help = false
    local positional = {}
    local npos = 0
    local i = 1
    while i <= n do
        local a = os.argv(i)
        if a == nil then
            break
        end
        if a == "--worker" then
            return { action = "worker" }
        elseif a == "--help" or a == "-h" then
            show_help = true
            i = i + 1
        elseif a == "--once" then
            once = true
            has_run_flag = true
            i = i + 1
        elseif a == "--noonce" then
            once = false
            has_run_flag = true
            i = i + 1
        elseif a == "--debug" then
            debug_mode = true
            i = i + 1
        elseif a == "--nodebug" then
            debug_mode = false
            i = i + 1
        elseif a == "--run" then
            has_run_flag = true
            i = i + 1
        elseif a == "--keep-work" then
            keep_work = true
            has_compiler_flag = true
            i = i + 1
        elseif a == "--no-start-group" then
            no_start_group = true
            has_compiler_flag = true
            i = i + 1
        elseif a == "--version" then
            local nxt = os.argv(i + 1)
            if nxt == nil or string.sub(nxt, 1, 1) == "-" or (not has_compiler_flag and npos == 0) then
                show_version = true
                i = i + 1
            else
                version = nxt
                has_compiler_flag = true
                i = i + 2
            end
        elseif string.sub(a, 1, 2) == "--" then
            local eq = string.find(a, "=", 1, true)
            local key = a
            local val = nil
            if eq ~= nil then
                key = string.sub(a, 1, eq - 1)
                val = string.sub(a, eq + 1)
            else
                i = i + 1
                val = os.argv(i)
                if val == nil then
                    print("selfhost compiler: missing value for " .. key)
                    return nil
                end
            end
            if key == "--in" then
                has_compiler_flag = true
                if val ~= "" then
                    n_inputs = n_inputs + 1
                    inputs[n_inputs] = val
                end
            elseif key == "--out" then
                has_compiler_flag = true
                outp = val
            elseif key == "--runtime-hdr" then
                has_compiler_flag = true
                hdrp = val
            elseif key == "--glue-out" then
                has_compiler_flag = true
                gluep = val
            elseif key == "--exe" then
                has_compiler_flag = true
                exep = val
            elseif key == "--aot_out" or key == "--aot-out" then
                has_aot_out = true
                exep = val
            elseif key == "--bc-out" or key == "--bc_out" then
                has_compiler_flag = true
                bc_out = val
            elseif key == "--deps" then
                has_compiler_flag = true
                depsp = val
            elseif key == "--mode" then
                mode = val
            elseif key == "--version" then
                version = val
                has_compiler_flag = true
            elseif key == "--symbols" then
                symbols = val
            elseif key == "--toolchain" then
                toolchain = val
            elseif key == "--cc" then
                cc = val
            elseif key == "--cxx" then
                cxx = val
            elseif key == "--workdir" then
                has_compiler_flag = true
                workdir = val
            elseif key == "--jit_type" or key == "--jit-type" then
                local jt = tonumber(val)
                if jt == nil or math.type(jt) ~= "integer" or jt < 0 or jt > 2 then
                    print("flua: invalid --jit_type=" .. tostring(val) .. " (expected 0=TCC, 1=GCC, 2=INTERP)")
                    return nil
                end
                jit_type = jt
                jit_type_explicit = true
                has_run_flag = true
            elseif key == "--log_level" or key == "--log-level" then
                local lv = tonumber(val)
                if lv == nil or math.type(lv) ~= "integer" or lv < 0 or lv > 6 then
                    print("flua: invalid --log_level=" .. tostring(val) .. " (expected 0..6)")
                    return nil
                end
                log_level = lv
            elseif key == "--once" then
                once = (val == "true" or val == "1")
                has_run_flag = true
            elseif key == "--debug" then
                debug_mode = (val == "true" or val == "1")
            else
                print("selfhost compiler: unknown option " .. key)
                return nil
            end
            i = i + 1
        else
            npos = npos + 1
            positional[npos] = a
            i = i + 1
        end
    end

    if show_help then
        return { action = "help" }
    end
    if show_version then
        return { action = "version" }
    end
    if mode ~= nil and mode ~= "" and mode ~= "default" and mode ~= "kernel" then
        print("flua: invalid --mode=" .. tostring(mode) .. " (expected default or kernel)")
        return nil
    end

    -- 1. --bc-out 模式（单文件字节码导出）
    if bc_out ~= nil and bc_out ~= "" then
        if n_inputs == 0 and npos >= 1 and positional[1] ~= "" then
            n_inputs = 1
            inputs[1] = positional[1]
        end
        return {
            action = "bc",
            inputs = inputs,
            bc_out = bc_out,
            mode = mode,
            version = version,
            symbols = symbols,
        }
    end

    -- 2. --aot_out 模式（与种子 flua --aot_out 一致：全部位置参数都是输入脚本/目录）
    if has_aot_out then
        for j = 1, npos do
            if positional[j] ~= "" then
                n_inputs = n_inputs + 1
                inputs[n_inputs] = positional[j]
            end
        end
        return {
            action = "aot",
            jit_type = jit_type,
            jit_type_explicit = jit_type_explicit,
            inputs = inputs,
            outp = outp,
            hdrp = hdrp,
            gluep = gluep,
            exep = exep,
            depsp = depsp,
            mode = mode,
            version = version,
            symbols = symbols,
            toolchain = toolchain,
            cc = cc,
            cxx = cxx,
            workdir = workdir,
            keep_work = keep_work,
            no_start_group = no_start_group,
            debug_mode = debug_mode,
        }
    end

    -- 3. 判定传统自举编译器位置参数模式 vs flua 直接运行脚本模式
    local is_legacy_compiler = has_compiler_flag
    -- --jit_type 同时用于直接运行和指定自举编译输出的目标后端。
    -- 传统位置参数编译模式（输入、.c 输出、...）优先按编译处理，
    -- 除非同时给出 --run / --once / --noonce。
    local forces_run = has_run_flag
    if forces_run and jit_type_explicit then
        forces_run = false
        for j = 1, n do
            local arg = os.argv(j)
            if arg == nil then break end
            if arg == "--run" or arg == "--once" or arg == "--noonce" then
                forces_run = true
            end
        end
    end
    if not is_legacy_compiler and not forces_run and npos >= 2 then
        if has_suffix(positional[2], ".c") then
            is_legacy_compiler = true
        elseif npos >= 3 and has_suffix(positional[3], ".cpp") then
            is_legacy_compiler = true
        end
    end

    if is_legacy_compiler then
        if n_inputs == 0 and npos >= 1 and positional[1] ~= "" then
            n_inputs = 1
            inputs[1] = positional[1]
        end
        if outp == nil and npos >= 2 then
            outp = positional[2]
        end
        if gluep == nil and npos >= 3 then
            gluep = positional[3]
        end
        if hdrp == nil and npos >= 4 then
            hdrp = positional[4]
        end
        if exep == nil and npos >= 5 then
            exep = positional[5]
        end
        if depsp == nil and npos >= 6 then
            depsp = positional[6]
        end
        if outp == "" then outp = nil end
        if hdrp == "" then hdrp = nil end
        if gluep == "" then gluep = nil end
        if exep == "" then exep = nil end
        if depsp == "" then depsp = nil end
        return {
            action = "aot",
            jit_type = jit_type,
            jit_type_explicit = jit_type_explicit,
            inputs = inputs,
            outp = outp,
            hdrp = hdrp,
            gluep = gluep,
            exep = exep,
            depsp = depsp,
            mode = mode,
            version = version,
            symbols = symbols,
            toolchain = toolchain,
            cc = cc,
            cxx = cxx,
            workdir = workdir,
            keep_work = keep_work,
            no_start_group = no_start_group,
            debug_mode = debug_mode,
        }
    end

    -- 4. flua 直接运行脚本模式：positional[1] 为脚本/目录，positional[2..N] 透传给脚本 os.argv/flua.args
    local prog_args = {}
    if npos >= 1 and positional[1] ~= "" then
        inputs[1] = positional[1]
        for j = 2, npos do
            prog_args[#prog_args + 1] = positional[j]
        end
    end
    return {
        action = "run",
        inputs = inputs,
        program_args = prog_args,
        jit_type = jit_type,
        jit_type_explicit = jit_type_explicit,
        once = once,
        debug_mode = debug_mode,
        log_level = log_level,
        mode = mode,
        version = version,
        symbols = symbols,
        hdrp = hdrp,
    }
end
