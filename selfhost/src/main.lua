-- 纯 Lua 自举编译器与 flua 宿主主入口：
-- 串接 lexer -> parser -> semantic -> type_infer -> codegen / bc_gen，
-- 同时支持：
--   1. 直接运行单文件/多文件/目录脚本（--jit_type=0 TCC 内存 JIT / 1 GCC 内存 JIT / 2 纯 Lua 字节码解释器，--once 与 init/update/fini 生命周期）；
--   2. 单文件、多文件与目录 AOT 编译（--aot_out 及传统自举位置参数，GCC/TCC 编链与单 exe FLSDK001 传递）。

package "main"

local function compile_parts(source, runtime_header, source_name, opts)
    if source_name == nil then
        source_name = "<selfhost>"
    end
    local chunk = parser.parse(lexer.tokenize(source))
    local resolved = semantic.resolve(chunk, opts)
    local ir = type_infer.infer_specializations(chunk, resolved)
    return codegen.generate(chunk, resolved, runtime_header, source_name, opts, ir)
end

local function compile_source(source, runtime_header, source_name, opts)
    return table.concat(compile_parts(source, runtime_header, source_name, opts), "\n")
end

local function compile_bc_source(source, source_name, opts)
    if source_name == nil then
        source_name = "<selfhost>"
    end
    local chunk = parser.parse(lexer.tokenize(source))
    local resolved = semantic.resolve(chunk, opts)
    return bc_gen.generate(chunk, resolved, opts)
end

function compile_main(source, runtime_header, source_name, opts)
    return compile_source(source, runtime_header, source_name, opts)
end

function compile_bc(source, source_name, opts)
    return compile_bc_source(source, source_name, opts)
end

-- 差分测试入口：成功返回 "OK"，失败返回携带错误短语的单字符串（不抛异常），
-- 供 test_selfhost (selfhost_parity) 与种子 CompileFile 逐文件比对接受/拒绝结论。
function compile_check(source, runtime_header, source_name, mode, version, roots)
    local opts = { mode = mode, version = version, roots = roots }
    local ok, result = pcall(compile_parts, source, runtime_header, source_name, opts)
    if not ok then
        return "ERR:" .. tostring(result)
    end
    return "OK"
end

function glue_main(units)
    return driver.glue_main(units)
end

local function sanitize_stem(path)
    local base = os.basename(path)
    if base == nil or base == "" then
        return "unit"
    end
    if string.sub(base, -4) == ".lua" then
        base = string.sub(base, 1, #base - 4)
    end
    local cleaned = string.gsub(base, "[^%w_]", "_")
    if cleaned == "" then
        return "unit"
    end
    return cleaned
end

local function compile_one_unit(in_path, out_c, hdr, base_opts, sym_prefix)
    local source = driver.read_all(in_path)
    if source == nil then
        print("selfhost compiler: cannot read " .. in_path)
        return false
    end
    local opts = {
        mode = base_opts.mode,
        version = base_opts.version,
        symbols = base_opts.symbols,
        out_path = out_c,
        symbol_prefix = sym_prefix,
    }
    local ok, result = pcall(compile_parts, source, hdr, in_path, opts)
    if not ok then
        print("compile error (" .. in_path .. "): " .. tostring(result))
        return false
    end
    if type(result) == "table" and result.streamed then
        return true
    end
    local of = io.open(out_c, "w")
    if of == nil then
        print("selfhost compiler: cannot write " .. out_c)
        return false
    end
    for i = 1, #result do
        if i > 1 then
            of:write("\n")
        end
        of:write(result[i])
    end
    of:close()
    return true
end

local function load_base_opts(cli, hdr_for_version)
    local ver = cli.version
    if ver == nil or ver == "" then
        ver = driver.detect_version(hdr_for_version, nil)
    end
    if ver == nil or ver == "" then
        ver = flua_rt.version()
    end
    local syms = nil
    if cli.symbols ~= nil then
        syms = driver.read_symbols(cli.symbols)
        if syms == nil then
            print("selfhost compiler: cannot read symbols " .. cli.symbols)
            return nil
        end
    end
    return {
        mode = cli.mode,
        version = ver,
        symbols = syms,
    }
end

local function run_bc_export(cli)
    local files = driver.collect_lua_files(cli.inputs)
    if files == nil then
        return 1
    end
    local base_opts = load_base_opts(cli, "<embedded>")
    if base_opts == nil then
        return 1
    end
    local source = driver.read_all(files[1])
    if source == nil then
        print("selfhost compiler: cannot read " .. files[1])
        return 1
    end
    local ok, blob = pcall(compile_bc_source, source, files[1], base_opts)
    if not ok then
        print("compile error (" .. files[1] .. "): " .. tostring(blob))
        return 1
    end
    if not driver.write_all(cli.bc_out, blob) then
        print("selfhost compiler: cannot write " .. cli.bc_out)
        return 1
    end
    flua.set_exit(0)
    return 0
end

local function run_scripts(cli)
    if cli.inputs == nil or #cli.inputs == 0 then
        driver.print_usage()
        flua.set_exit(0)
        return 0
    end
    local files = driver.collect_lua_files(cli.inputs)
    if files == nil then
        flua.set_exit(1)
        return 0
    end
    local hdr = nil
    local hdr_for_version = "<embedded>"
    if cli.jit_type == 0 or cli.jit_type == 1 then
        if cli.hdrp ~= nil then
            hdr = driver.read_all(cli.hdrp)
            if hdr == nil then
                print("flua: cannot read runtime header " .. cli.hdrp)
                flua.set_exit(1)
                return 0
            end
            hdr_for_version = cli.hdrp
        else
            hdr = embedded_runtime.header()
        end
    end
    local base_opts = load_base_opts(cli, hdr_for_version)
    if base_opts == nil then
        flua.set_exit(1)
        return 0
    end

    local vm_id = flua_rt.create_vm(cli.log_level, cli.program_args)
    local load_failed = false
    for i = 1, #files do
        local fpath = files[i]
        local source = driver.read_all(fpath)
        if source == nil then
            print("flua: cannot read " .. fpath)
            load_failed = true
            break
        end
        if cli.jit_type == 2 then
            local ok, blob = pcall(compile_bc_source, source, fpath, base_opts)
            if not ok then
                print("flua: " .. tostring(blob))
                load_failed = true
                break
            end
            local lok, lerr = flua_rt.load_bc(vm_id, blob, fpath)
            if not lok then
                print("flua: " .. tostring(lerr))
                load_failed = true
                break
            end
        else
            local opts = {
                mode = base_opts.mode,
                version = base_opts.version,
                symbols = base_opts.symbols,
                symbol_prefix = "",
            }
            local ok, c_code = pcall(compile_source, source, hdr, fpath, opts)
            if not ok then
                print("flua: " .. tostring(c_code))
                load_failed = true
                break
            end
            local lok, lerr
            if cli.jit_type == 0 then
                lok, lerr = flua_rt.load_tcc(vm_id, c_code, fpath, cli.debug_mode)
            else
                lok, lerr = flua_rt.load_gcc(vm_id, c_code, fpath, cli.debug_mode)
            end
            if not lok then
                print("flua: " .. tostring(lerr))
                load_failed = true
                break
            end
        end
    end

    local exit_code = 1
    if not load_failed then
        exit_code = flua_rt.run_lifecycle(vm_id, cli.jit_type, cli.once)
    end
    flua_rt.destroy_vm(vm_id)
    flua.set_exit(exit_code)
    return 0
end

local function run_aot_compile(cli)
    local inputs = cli.inputs
    local outp = cli.outp
    local hdrp = cli.hdrp
    local gluep = cli.gluep
    local exep = cli.exep
    local depsp = cli.depsp
    if inputs == nil or #inputs == 0 then
        print("selfhost compiler: usage: compiler [options] <in.lua | in-dir> <out.c | out-dir> [glue-out] [runtime-hdr] [exe] [deps]")
        return 1
    end
    local files = driver.collect_lua_files(inputs)
    if files == nil then
        return 1
    end
    local workdir = cli.workdir
    if outp == nil then
        if exep == nil then
            print("selfhost compiler: usage: compiler [options] <in.lua | in-dir> <out.c | out-dir> [glue-out] [runtime-hdr] [exe] [deps]")
            return 1
        end
        if workdir == nil then
            workdir = exep .. ".work"
        end
        if #files == 1 then
            outp = workdir .. "/prog.c"
        else
            outp = workdir .. "/c_units"
        end
        os.execute("mkdir -p " .. driver.shell_quote(workdir))
    end
    local hdr = nil
    local hdr_for_version = hdrp
    if hdrp ~= nil then
        hdr = driver.read_all(hdrp)
        if hdr == nil then
            print("selfhost compiler: cannot read runtime header " .. hdrp)
            return 1
        end
    else
        hdr = embedded_runtime.header()
        -- 不指向仓库相对路径，避免空目录下 detect_version 去试读不存在的文件
        hdr_for_version = "<embedded>"
    end
    local base_opts = load_base_opts(cli, hdr_for_version)
    if base_opts == nil then
        return 1
    end

    local multi = (#files > 1) or os.isdir(outp)
    local c_paths = {}
    local units = {}
    if not multi then
        if not compile_one_unit(files[1], outp, hdr, base_opts, "") then
            return 1
        end
        c_paths[1] = outp
        units[1] = { name = "<aot>", prefix = "" }
    else
        if not driver.run_cmd("mkdir -p " .. driver.shell_quote(outp)) then
            print("selfhost compiler: cannot create output dir " .. outp)
            return 1
        end
        for i = 1, #files do
            local idx = i - 1
            local prefix = "u" .. tostring(idx) .. "_"
            local stem = sanitize_stem(files[i])
            local unit_c = outp .. "/" .. prefix .. stem .. ".c"
            if not compile_one_unit(files[i], unit_c, hdr, base_opts, prefix) then
                return 1
            end
            c_paths[i] = unit_c
            units[i] = { name = os.basename(files[i]), prefix = prefix }
        end
    end

    local glue_for_build = gluep
    local self_exe = nil
    local drv = {
        toolchain = cli.toolchain,
        cc = cli.cc,
        cxx = cli.cxx,
        keep_work = cli.keep_work,
        no_start_group = cli.no_start_group,
        debug_mode = cli.debug_mode,
    }
    if exep ~= nil then
        if workdir == nil then
            workdir = outp .. ".work"
        end
        if glue_for_build == nil then
            glue_for_build = workdir .. "/glue.cpp"
        end
        os.execute("mkdir -p " .. driver.shell_quote(workdir))
        if depsp == nil then
            self_exe = driver.self_exe_path()
            if self_exe == nil then
                print("selfhost driver: cannot resolve /proc/self/exe for embedded sdk")
                return 1
            end
            local sdk_dir = workdir .. "/sdk"
            depsp = driver.extract_embedded_sdk(self_exe, sdk_dir)
            if depsp == nil then
                print("selfhost driver: --deps unset and no embedded sdk; pass --deps or use embed_sdk.sh")
                return 1
            end
            print("selfhost driver: using embedded sdk from " .. self_exe)
        end
    end
    if glue_for_build ~= nil then
        if not driver.write_all(glue_for_build, driver.glue_main(units)) then
            print("selfhost compiler: cannot write glue " .. glue_for_build)
            return 1
        end
    end
    if exep ~= nil then
        if not driver.build_executable(c_paths, glue_for_build, exep, depsp, workdir, drv) then
            print("selfhost driver: failed to build " .. exep)
            return 1
        end
        -- 下一代也必须是单 exe：把本进程的 SDK 载荷传过去。
        if self_exe == nil then
            self_exe = driver.self_exe_path()
        end
        if self_exe ~= nil and driver.sdk_trailer_info(self_exe) ~= nil then
            if not driver.propagate_embedded_sdk(self_exe, exep) then
                print("selfhost driver: built " .. exep .. " but failed to embed sdk trailer")
                return 1
            end
            print("selfhost driver: propagated embedded sdk to " .. exep)
        end
    end
    flua.set_exit(0)
    return 0
end

function init()
    local cli = driver.parse_cli()
    if cli == nil then
        return 1
    end
    if cli.action == "help" then
        driver.print_usage()
        flua.set_exit(0)
        return 0
    elseif cli.action == "version" then
        print("flua " .. flua_rt.version())
        flua.set_exit(0)
        return 0
    elseif cli.action == "bc" then
        return run_bc_export(cli)
    elseif cli.action == "run" then
        return run_scripts(cli)
    end
    return run_aot_compile(cli)
end

function update()
    return 0
end

function fini()
    return 0
end
