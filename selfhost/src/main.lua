-- 纯 Lua 自举编译器主入口：串接 lexer -> parser -> semantic -> type_infer -> codegen，
-- 支持单文件、多文件与目录 AOT 编译（GCC/TCC 编链与单 exe FLSDK001 传递）。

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

function compile_main(source, runtime_header, source_name, opts)
    return compile_source(source, runtime_header, source_name, opts)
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

function init()
    local cli = driver.parse_cli()
    if cli == nil then
        return 1
    end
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
    local base_opts = {
        mode = cli.mode,
        version = driver.detect_version(hdr_for_version, cli.version),
        symbols = nil,
    }
    local sym_path = cli.symbols
    if sym_path ~= nil then
        base_opts.symbols = driver.read_symbols(sym_path)
        if base_opts.symbols == nil then
            print("selfhost compiler: cannot read symbols " .. sym_path)
            return 1
        end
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

function update()
    return 0
end

function fini()
    return 0
end
