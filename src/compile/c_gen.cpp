#include "compile/c_gen.h"

#include "var/var_string.h"
#include <algorithm>
#include <map>
#include <ranges>

#include "compile/c_runtime_header.h"
#include "state/state.h"
#include "util/common.h"
#include "util/exception.h"
#include "util/file_util.h"

namespace fakelua {

std::string CGen::StringId(const std::string_view &value) {
    auto [it, inserted] = string_indices_.try_emplace(std::string(value), string_literals_.size());
    if (inserted) {
        string_literals_.emplace_back(value);
        SectionGuard sg(*this, Section::StringDecls);
        Out() << "static int64_t __fakelua_cache_sid_" << it->second << ";\n";
    }
    return "__fakelua_cache_sid_" + std::to_string(it->second);
}

bool CGen::IsFuncLocalName(const std::string &lua_name) const {
    if (!cur_func_info_) {
        return false;
    }
    if (std::ranges::find(cur_func_info_->params, lua_name) != cur_func_info_->params.end()) {
        return true;
    }
    for (const auto &d: all_defs_) {
        if (d->defining_func == cur_func_info_ && d->name == lua_name) {
            return true;
        }
    }
    return false;
}

std::string CGen::FileCIdent(const std::string &lua_name) {
    if (const auto it = file_c_ident_map_.find(lua_name); it != file_c_ident_map_.end()) {
        return it->second;
    }
    std::string base = SanitizeCIdent(lua_name);
    if (base.empty()) {
        base = "flua_id";
    }
    std::string cand = base;
    int n = 0;
    while (!file_c_ident_used_.insert(cand).second) {
        cand = base + "_" + std::to_string(++n);
    }
    file_c_ident_map_[lua_name] = cand;
    return cand;
}

std::string CGen::AllocFuncVarCIdent(FuncInfo *func, const std::string &lua_name) {
    DEBUG_ASSERT(func != nullptr);
    std::string base = SanitizeCIdent(lua_name);
    if (base.empty()) {
        base = "flua_id";
    }
    if (!func->c_ident_map.contains(lua_name)) {
        std::string cand = base;
        int n = 0;
        while (!func->c_ident_used.insert(cand).second) {
            cand = base + "_" + std::to_string(++n);
        }
        func->c_ident_map[lua_name] = cand;
        return cand;
    }
    const std::string shadow_base = "flua_s_" + base;
    int n = 0;
    std::string cand;
    do {
        cand = shadow_base + "_" + std::to_string(++n);
    } while (!func->c_ident_used.insert(cand).second);
    return cand;
}

std::string CGen::DefSlotCIdent(const SyntaxTreeInterface *stmt_ptr, size_t slot, const std::string &fallback_name) {
    if (stmt_ptr != nullptr) {
        if (const auto it = stmt_defs_.find(stmt_ptr); it != stmt_defs_.end() && slot < it->second.size()) {
            const VarDef *def = it->second[slot];
            if (def && def->defining_func != nullptr && !def->c_ident.empty()) {
                return def->c_ident;
            }
        }
    }
    return CIdent(fallback_name);
}

std::string CGen::VarCIdent(const SyntaxTreeVar *var_ptr) {
    if (!var_ptr) {
        return "";
    }
    if (const auto it = var_to_def_map_.find(var_ptr); it != var_to_def_map_.end()) {
        const VarDef *def = it->second;
        if (def && def->defining_func != nullptr && !def->c_ident.empty()) {
            return def->c_ident;
        }
        if (def && def->defining_func == nullptr) {
            return FileCIdent(var_ptr->GetName());
        }
    }
    if (!BindsLocalValue(var_ptr)) {
        return FileCIdent(var_ptr->GetName());
    }
    return CIdent(var_ptr->GetName());
}

std::string CGen::CIdent(const std::string &lua_name) {
    const bool is_local = IsFuncLocalName(lua_name);
    if (!is_local) {
        return FileCIdent(lua_name);
    }
    auto &map = cur_func_info_->c_ident_map;
    auto &used = cur_func_info_->c_ident_used;
    if (const auto it = map.find(lua_name); it != map.end()) {
        return it->second;
    }
    std::string base = SanitizeCIdent(lua_name);
    if (base.empty()) {
        base = "flua_id";
    }
    std::string cand = base;
    int n = 0;
    while (!used.insert(cand).second) {
        cand = base + "_" + std::to_string(++n);
    }
    map[lua_name] = cand;
    return cand;
}

std::vector<std::string> CGen::ParamSlotCIdents(const FuncInfo *func, const std::vector<std::string> &names) {
    const SyntaxTreeInterface *parlist_ptr = nullptr;
    if (func && func->funcbody) {
        const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(func->funcbody);
        if (fb && fb->Parlist()) {
            parlist_ptr = fb->Parlist().get();
        }
    }
    std::vector<std::string> out;
    out.reserve(names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        out.push_back(DefSlotCIdent(parlist_ptr, i, names[i]));
    }
    return out;
}

std::vector<std::string> CGen::CIdents(const std::vector<std::string> &names) {
    std::vector<std::string> out;
    out.reserve(names.size());
    for (const auto &n: names) {
        out.push_back(CIdent(n));
    }
    return out;
}

std::string CGen::LookupFuncCName(const std::string &lua_name) const {
    auto match_parent = [&](const FuncInfo *parent) -> const FuncInfo * {
        const FuncInfo *found = nullptr;
        for (const auto &func: all_funcs_) {
            if (func->name == lua_name && func->parent == parent) {
                found = func.get();
            }
        }
        return found;
    };
    for (const FuncInfo *p = cur_func_info_; p != nullptr; p = p->parent) {
        if (const FuncInfo *f = match_parent(p)) {
            return f->unique_c_name.empty() ? lua_name : f->unique_c_name;
        }
    }
    if (const FuncInfo *f = match_parent(nullptr)) {
        return f->unique_c_name.empty() ? lua_name : f->unique_c_name;
    }
    return lua_name;
}

void CGen::UniquifyFuncCNames() {
    file_c_ident_used_.insert({"__fakelua_bind", "_S", "__fakelua_init_flag__", "fl_const_alloc", "fl_const_alloc_false", "fl_temp_heap", "fl_const_heap", "fl_lua_loc", "fl_active_loc",
                               "fl_vm_version", "fl_lua_file", "fl_lua_frames", "fl_lua_depth", "fl_active_base", "fl_lua_fn_map", "fl_lua_fn_map_n", "__fl_saved_frame", "__fl_frame_ret", "kNil",
                               "kTrue", "kFalse", kInitFunctionName});

    FuncInfo *real_init = nullptr;
    for (auto it = all_funcs_.rbegin(); it != all_funcs_.rend(); ++it) {
        if ((*it)->parent == nullptr && (*it)->name == kInitFunctionName) {
            real_init = it->get();
            break;
        }
    }
    if (real_init) {
        real_init->unique_c_name = kInitFunctionName;
    }

    for (auto &func: all_funcs_) {
        if (func.get() == real_init) {
            continue;
        }
        std::string base;
        if (func->unique_c_name.empty()) {
            base = "flua_fn";
        } else if (func->parent == nullptr) {
            // 顶层用户函数统一加 flua_fn_ 前缀：
            // 1) 规避 C 宿主对 main 的入口签名校验（Clang 报 first parameter of 'main'）；
            // 2) 规避与 libc/头文件同名符号（sin/printf/...）的重定义冲突；
            // 3) 顺带规避其余 C 保留/外部标识符。
            // 嵌套函数在 ResolveScopes 中已取得 __fl_func_N 形式的唯一名，无需再加前缀。
            base = std::string("flua_fn_") + func->unique_c_name;
        } else {
            base = func->unique_c_name;
        }
        if (base == kInitFunctionName) {
            base = std::string("flua_id_") + kInitFunctionName;
        }
        std::string cand = base;
        int n = 0;
        while (!file_c_ident_used_.insert(cand).second) {
            cand = base + "_" + std::to_string(++n);
        }
        func->unique_c_name = cand;
    }
}

// ===========================================================================
// 第一部分：核心调度与编排
// ===========================================================================

// 非表值的 colon 方法调用转发（s:match() ≡ string.match(s, ...)）。
// 返回空串表示不匹配，调用方回退到 FlGetTableStrId。
std::string CGen::TryBuildLibraryMethodCall(const std::string &method_name, const std::vector<std::string> &args) {
    if (!StringLibraryMethods().contains(method_name)) {
        return {};
    }
    std::string arg_list;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) arg_list += ", ";
        arg_list += args[i];
    }
    return std::format("FakeluaCallByName(_S, kFlJitType, \"string.{}\", {}, {})", method_name, args.size(), arg_list);
}

CGen::CGen(State *s) : s_(s) {
}

// 字面量 key 分类辅助

bool CGen::ClassifyLiteralKey(const SyntaxTreeInterfacePtr &exp, LiteralKeyInfo &out) {
    if (!exp) return false;
    const auto exp_node = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    if (!exp_node) return false;

    if (exp_node->GetExpKind() == ExpKind::kString) {
        out.kind = TableKeyKind::kString;
        out.repr = exp_node->ExpValue();
        return true;
    }
    {
        TableKeyKind kind = TableKeyKind::kInt;
        std::string canonical;
        int64_t int_value = 0;
        double float_value = 0;
        if (ClassifyConstNumberExp(exp, kind, canonical, int_value, float_value)) {
            out.kind = kind;
            out.repr = canonical;
            out.int_value = int_value;
            out.float_value = float_value;
            return true;
        }
    }
    if (exp_node->GetExpKind() == ExpKind::kTrue) {
        out.kind = TableKeyKind::kBool;
        out.repr = "true";
        return true;
    }
    if (exp_node->GetExpKind() == ExpKind::kFalse) {
        out.kind = TableKeyKind::kBool;
        out.repr = "false";
        return true;
    }
    return false;
}

// 核心编译入口函数：为输入的 AST、推断结果及配置生成 C 代码

// TCC 把复合字面量初始化编译成 memset 调用。动态运算结果若写成 (CVar){...} 赋值，
// 内层循环每次都会调用 memset。改成逐字段写入，语义保持：未写出的字段清零，flag 未指定时为 0。
std::string RewriteCVarCompoundAssign(const std::string &src) {
    size_t rewrite_counter_ = 0;
    std::string out;
    out.reserve(src.size() + 1024);
    const std::string needle = " = (CVar){";
    size_t i = 0;
    auto copy_literal = [&](size_t &pos) {
        const char quote = src[pos];
        out.push_back(src[pos++]);
        while (pos < src.size()) {
            out.push_back(src[pos]);
            if (src[pos] == '\\' && pos + 1 < src.size()) {
                out.push_back(src[pos + 1]);
                pos += 2;
                continue;
            }
            if (src[pos] == quote) {
                ++pos;
                break;
            }
            ++pos;
        }
    };
    while (i < src.size()) {
        if (src[i] == '"' || src[i] == '\'') {
            copy_literal(i);
            continue;
        }
        if (src.compare(i, needle.size(), needle) != 0) {
            out.push_back(src[i++]);
            continue;
        }
        const size_t pos = i;
        size_t lhs_end = pos;
        size_t lhs_begin = lhs_end;
        while (lhs_begin > 0) {
            const char c = src[lhs_begin - 1];
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '>' || c == '-' || c == '[' || c == ']') {
                --lhs_begin;
                continue;
            }
            break;
        }
        const std::string lhs = src.substr(lhs_begin, lhs_end - lhs_begin);
        const bool decl = lhs_begin >= 5 && src.compare(lhs_begin - 5, 5, "CVar ") == 0;
        if (lhs.empty() || decl) {
            out.append(src, i, needle.size());
            i += needle.size();
            continue;
        }
        size_t j = pos + needle.size();
        int depth = 1;
        while (j < src.size() && depth > 0) {
            if (src[j] == '{') ++depth;
            else if (src[j] == '}') --depth;
            ++j;
        }
        if (depth != 0 || j >= src.size() || src[j] != ';') {
            out.append(src, i, needle.size());
            i += needle.size();
            continue;
        }
        const std::string body = src.substr(pos + needle.size(), (j - 1) - (pos + needle.size()));
        auto field = [&](const std::string &key) -> std::string {
            size_t k = std::string::npos;
            int scan = 0;
            for (size_t p = 0; p + key.size() <= body.size(); ++p) {
                if (body[p] == '{' || body[p] == '(') ++scan;
                else if (body[p] == '}' || body[p] == ')') --scan;
                else if (scan == 0 && body.compare(p, key.size(), key) == 0) {
                    k = p;
                    break;
                }
            }
            if (k == std::string::npos) return {};
            size_t v = k + key.size();
            while (v < body.size() && body[v] == ' ') ++v;
            int d = 0;
            size_t e = v;
            while (e < body.size()) {
                if (body[e] == '(' || body[e] == '{') ++d;
                else if (body[e] == ')' || body[e] == '}') --d;
                else if (body[e] == ',' && d == 0) break;
                ++e;
            }
            auto val = body.substr(v, e - v);
            while (!val.empty() && val.back() == ' ') val.pop_back();
            return val;
        };
        const std::string ty = field(".type_ =");
        if (ty.empty()) {
            out.append(src, i, needle.size());
            i += needle.size();
            continue;
        }
        std::string data_field;
        std::string data_val;
        for (const char *f : {".data_.i =", ".data_.f =", ".data_.b =", ".data_.s =", ".data_.t ="}) {
            auto v = field(f);
            if (!v.empty()) {
                data_field = f;
                data_field.resize(data_field.size() - 2);
                data_val = v;
                break;
            }
        }
        // lhs 已经写入 out，需要从 out 末尾去掉它，再写逐字段赋值。
        if (out.size() >= lhs.size() && out.compare(out.size() - lhs.size(), lhs.size(), lhs) == 0) {
            out.resize(out.size() - lhs.size());
        }
        // 复合字面量赋值先完整求值右侧，再写入左侧；右侧可能读取左侧自身
        // （如 flua_for_ctrl = (CVar){.type_ = VAR_FLOAT, .data_.f = FlCVarToDouble(flua_for_ctrl)}），
        // 因此先把右侧数据值存入临时量，再改写左侧的 type_/flag_。
        // 复合字面量会把未写出的字段清零，这里先清零 data_ 以保持一致。
        const std::string tmp = std::format("__fl_cvar_rw_{}", rewrite_counter_++);
        out += "{ ";
        if (!data_field.empty()) {
            const char *tmp_type = "int64_t";
            if (data_field == ".data_.f") tmp_type = "double";
            else if (data_field == ".data_.b") tmp_type = "bool";
            else if (data_field == ".data_.s") tmp_type = "VarString *";
            else if (data_field == ".data_.t") tmp_type = "VarTable *";
            else if (data_field == ".data_.cl") tmp_type = "VarClosure *";
            else if (data_field == ".data_.m") tmp_type = "VarMulti *";
            out += tmp_type;
            out += " ";
            out += tmp;
            out += " = (";
            out += data_val;
            out += "); ";
        }
        out += lhs;
        out += ".data_.i = 0; ";
        out += lhs;
        out += ".type_ = ";
        out += ty;
        out += "; ";
        out += lhs;
        out += ".flag_ = 0; ";
        if (!data_field.empty()) {
            out += lhs;
            out += data_field;
            out += " = ";
            out += tmp;
            out += "; ";
        }
        out += "}";
        i = j + 1;
    }
    return out;
}

GenResult CGen::Generate(const ParseResult &pr, const InferResult &ir, const AnalysisResult &ar, const CompileConfig &cfg) {
    LOG_DEBUG(s_, "engine", "start CGen::Generate {}", pr.file_name);

    file_name_ = pr.file_name;
    code_file_name_ = pr.from_string ? "<fakelua-string>" : pr.file_name;
    emit_line_directives_ = cfg.emit_line_directives;
    ir_ = ir;
    ar_ = ar;

    // 运行构建主流程。逃逸出 Build 的 spec-miss 说明该处数值特化无可回退路径，
    // 仍是与历史一致的硬编译错误（含同样的 ERROR 日志与报错文本）。
    GenResult gr;
    try {
        gr = Build(pr, cfg);
    } catch (const FakeluaSpecMissException &e) {
        ThrowFakeluaException(std::format("Code generate failed, {}", e.what()));
    }

    LOG_DEBUG(s_, "engine", "CGen::Build complete: {} functions, {} bytes of C code", gr.function_names.size(), gr.c_code.size());

    // 如果开启了调试模式且日志级别为 Debug/Trace，将生成的 C 代码转储到临时文件中以供调试
    if (cfg.debug_mode && s_ && s_->GetLogLevel() <= LogLevel::Debug) {
        const auto dumpfile = GenerateTmpFilename("fakelua_jit_", ".c");
        if (std::ofstream ofs(dumpfile); ofs.is_open()) {
            ofs << gr.c_code;
            ofs.close();
            LOG_DEBUG(s_, "engine", "C code dumped to {}", dumpfile);
        } else {
            LOG_ERROR(s_, "engine", "Failed to open output file: {}", dumpfile);
        }
    }

    LOG_DEBUG(s_, "engine", "end CGen::Generate {}, functions: {}", pr.file_name, gr.function_names.size());
    return gr;
}

// 内部核心流水线：分别生成头文件、全局区、声明区和实现区代码，最后将它们拼接
GenResult CGen::Build(const ParseResult &pr, const CompileConfig &cfg) {
    GenResult gr;

    cur_package_name_.clear();
    if (pr.chunk && pr.chunk->Type() == SyntaxTreeType::Block) {
        const auto blk = std::dynamic_pointer_cast<SyntaxTreeBlock>(pr.chunk);
        const std::vector<SyntaxTreeInterfacePtr> *stmts_to_check = &blk->Stmts();
        for (const auto &stmt: blk->Stmts()) {
            if (stmt && stmt->Type() == SyntaxTreeType::Function) {
                const auto func = std::dynamic_pointer_cast<SyntaxTreeFunction>(stmt);
                if (func && func->Funcname()) {
                    const auto fn = std::dynamic_pointer_cast<SyntaxTreeFuncname>(func->Funcname());
                    if (fn && fn->FuncNameList()) {
                        const auto fnl = std::dynamic_pointer_cast<SyntaxTreeFuncnamelist>(fn->FuncNameList());
                        if (fnl && fnl->Funcnames().size() == 1 && fnl->Funcnames()[0] == kInitFunctionName) {
                            if (func->Funcbody()) {
                                const auto fbody = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(func->Funcbody());
                                if (fbody && fbody->Block()) {
                                    const auto init_blk = std::dynamic_pointer_cast<SyntaxTreeBlock>(fbody->Block());
                                    if (init_blk) {
                                        stmts_to_check = &init_blk->Stmts();
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if (!stmts_to_check->empty()) {
            ExtractPackageName((*stmts_to_check)[0], cur_package_name_);
        }
    }

    // 多文件 AOT（设置了 aot_symbol_prefix）时将生成函数标为 static，避免跨单元符号冲突；
    // 单文件 aot_mode 保持外链接，兼容依赖 tcc_get_symbol 的测试路径。
    aot_mode_ = cfg.aot_mode && !cfg.aot_symbol_prefix.empty();
    aot_symbol_prefix_ = cfg.aot_mode ? cfg.aot_symbol_prefix : std::string();

    // 0. Resolve lexical scopes and closure upvalues
    std::vector<Scope> scopes;
    std::vector<FuncInfo *> func_stack;
    ResolveScopes(pr.chunk, scopes, func_stack, nullptr);
    UniquifyFuncCNames();

    // 1. 生成 C 文件的头文件包含、基础结构体及宏定义
    GenerateHeader();

    // 2. 扫描 AST 并生成全局静态常量、全局变量的初始化代码
    GenerateGlobal(pr.chunk);

    // 3. 扫描 AST 树以搜集所有定义的函数，并为它们生成统一的 C 函数前置声明原型
    GenerateDecls(pr.chunk, gr);
    local_func_names_ = gr.function_names;
    gr.chunk_local_vm_names = chunk_local_vm_names_;

    // 4. 遍历生成所有函数特化与通用的具体 C 代码实现
    GenerateImpl(pr.chunk, gr);

    // 4.5 AOT 模式时在实现区末尾输出函数清单（声明已在前面，可以引用全部符号）
    if (cfg.aot_mode) {
        GenerateAotManifest(gr);
    }

    // 5. 根据配置记录生成的 C 核心区代码，或组合全部代码块输出最终结果
    if (cfg.record_c_code) {
        gr.recorded_c_code = GetSectionStr(Section::Globals) + GetSectionStr(Section::Decls) + GetSectionStr(Section::Impls);
    }
    GenerateBindings();
    gr.c_body = GetSectionStr(Section::Includes) + GetSectionStr(Section::StringDecls) + GetSectionStr(Section::Headers) + GetSectionStr(Section::Globals) + GetSectionStr(Section::Decls) +
                GetSectionStr(Section::Impls) + GetSectionStr(Section::Bindings);
    gr.c_body = RewriteCVarCompoundAssign(gr.c_body);
    {
        CRuntimeAssemblyOptions opts;
        opts.jit_type = JIT_GCC;
        opts.freestanding = false;
        opts.emit_line_directives = cfg.emit_line_directives;
        gr.c_code = AssembleCTranslationUnit(gr.c_body, opts);
    }
    return gr;
}

void CGen::GenerateBindings() {
    SectionGuard sg(*this, Section::Bindings);
    Out() << "static const FlLuaFnMap fl_lua_fn_map[] = {\n";
    int fn_map_n = 0;
    for (const auto &func: all_funcs_) {
        if (!func->funcbody) continue;
        const int line = (func->node) ? static_cast<int>(func->node->Loc().begin.line) : 0;
        const std::string lua_name = LuaCallFrameName(func->name, func->parent == nullptr, cur_package_name_);
        const auto emit_entry = [&](const std::string &c_name, int dispatcher) {
            Out() << "    { (const void *)" << c_name << ", \"" << EscapeCStringLiteral(lua_name) << "\", " << line << ", " << dispatcher << " },\n";
            ++fn_map_n;
        };
        const auto math_it = (func->parent == nullptr) ? ir().math_param_positions.find(func->name) : ir().math_param_positions.end();
        if (math_it != ir().math_param_positions.end()) {
            emit_entry(func->unique_c_name, 1);
            const auto &math_params = math_it->second;
            const int num_specs = 1 << static_cast<int>(math_params.size());
            for (int bitmask = 0; bitmask < num_specs; ++bitmask) {
                emit_entry(SpecFuncName(func->unique_c_name, math_params, bitmask), 0);
            }
            emit_entry(func->unique_c_name + "__dyn", 0);
        } else {
            emit_entry(func->unique_c_name, 0);
        }
    }
    if (fn_map_n == 0) {
        Out() << "    { 0, 0, 0, 0 },\n";
    }
    Out() << "};\n";
    Out() << "static const int fl_lua_fn_map_n = " << fn_map_n << ";\n";
    Out() << "void *" << aot_symbol_prefix_ << "__fakelua_bind(void *s, void *temp, void *constant, const char *file, int64_t (*intern)(void *, const char *, size_t), void *active_loc, const void *vm_ver, void *lua_frames, int *lua_depth, const void *const_alloc) {\n"
          << "    _S = s; fl_temp_heap = temp; fl_const_heap = constant; fl_lua_file = file;\n"
          << "    if (active_loc) { fl_active_loc = (FlLuaLoc *) active_loc; fl_active_base = fl_active_loc; }\n"
          << "    if (vm_ver) fl_vm_version = (const uint64_t *) vm_ver;\n"
          << "    if (lua_frames) fl_lua_frames = (FlLuaFrame *) lua_frames;\n"
          << "    if (lua_depth) fl_lua_depth = lua_depth;\n"
          << "    if (const_alloc) fl_const_alloc = (const bool *) const_alloc;\n"
          << "    FlRegisterFnMapIfNeeded((State *) s, fl_lua_fn_map, fl_lua_fn_map_n, file);\n";
    for (size_t i = 0; i < string_literals_.size(); ++i) {
        Out() << "    __fakelua_cache_sid_" << i << " = intern(s, \"" << EscapeCStringLiteral(string_literals_[i]) << "\", " << string_literals_[i].size() << ");\n";
    }
    Out() << "    return &fl_lua_loc;\n}\n";
}

// AOT 函数清单：与 gr.function_names 一一对应（名字→C 符号地址+签名），
// 独立可执行文件的胶水代码遍历它向 Vm 注册函数，替代运行时逐个 dlsym。
// 按 Lua 名排序输出：function_names 是 unordered_map，顺序不定会导致
// 同一源文件两次 AOT 的生成代码不一致（破坏可复现性，也破坏后续自举不动点比对）。
void CGen::GenerateAotManifest(const GenResult &gr) {
    SectionGuard sg(*this, Section::Impls);
    std::vector<std::pair<std::string, JitFunctionInfo>> entries(gr.function_names.begin(), gr.function_names.end());
    std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    Out() << "\n// ===== AOT Function Manifest =====\n";
    Out() << "typedef struct FlAotFunction { const char *lua_name; const void *addr; int params_count; int is_vararg; } FlAotFunction;\n";
    Out() << "const FlAotFunction " << aot_symbol_prefix_ << "__fakelua_aot_manifest[] = {\n";
    for (const auto &[name, info]: entries) {
        const std::string &sym = info.c_symbol_name.empty() ? name : info.c_symbol_name;
        std::string vm_name = name;
        if (chunk_local_vm_names_.contains(name)) {
            vm_name = std::string(kChunkLocalFunctionPrefix) + name;
        }
        Out() << "    {\"" << EscapeCStringLiteral(vm_name) << "\", (const void *)" << sym << ", " << info.params_count << ", " << (info.is_vararg ? 1 : 0) << "},\n";
    }
    Out() << "};\n";
    Out() << "const unsigned int " << aot_symbol_prefix_ << "__fakelua_aot_manifest_count = " << entries.size() << ";\n";
}

// EmitSpecAccessorBody —— 按 key kind（string / int / float / bool）发射
// spec get/set 访问器内层的 if-else / switch 条件逻辑。
// is_get: true 时生成 get 的 match action，false 时生成 set 的 match action。
void CGen::EmitSpecAccessorBody(const SpecTypeMetadata &meta, bool is_get) {
    // ---- string keys ----
    if (meta.has_string_keys) {
        Out() << "    if (__builtin_expect(!!(k.type_ == VAR_STRINGID), 1)) {\n";

        auto emit_id_match = [&](const TableFieldInfo &f, int index) {
            Out() << "            if (k.data_.i == " << StringId(f.key) << ") { ";
            if (is_get) {
                Out() << "*__finish = true; return s->" << f.c_field_name << "; }\n";
            } else {
                Out() << "s->" << f.c_field_name << " = v; tbl->spec_vals[" << index << "] = v; tbl->spec_keys[" << index << "] = k; *__finish = true; return; }\n";
            }
        };
        std::map<uint32_t, std::vector<int>> hash_cases;
        int string_count = 0;
        for (size_t i = 0; i < meta.fields.size(); ++i) {
            const auto &f = meta.fields[i];
            if (f.key_kind == TableKeyKind::kString) {
                hash_cases[VarString::HashOf(f.key)].push_back(static_cast<int>(i));
                ++string_count;
            }
        }
        if (string_count <= 4) {
            for (size_t i = 0; i < meta.fields.size(); ++i)
                if (meta.fields[i].key_kind == TableKeyKind::kString) emit_id_match(meta.fields[i], static_cast<int>(i));
        } else {
            // Interned strings already have a cached hash. A constant hash
            // switch keeps wide shapes O(1)/O(log N), rather than turning the
            // old immediate-address switch into N runtime-static comparisons.
            // Always guard by canonical identity, including hash collisions.
            Out() << "        switch (((VarString *)k.data_.i)->hash_) {\n";
            for (const auto &[hash, indices]: hash_cases) {
                Out() << "        case " << hash << "u:\n";
                for (int index: indices) emit_id_match(meta.fields[index], index);
                Out() << "            break;\n";
            }
            Out() << "        default: break;\n        }\n";
        }
        Out() << "    } else if (k.type_ == VAR_STRING) {\n";
        Out() << "        VarString *__vs = k.data_.s;\n";
        int f_idx = 0;
        for (const auto &f: meta.fields) {
            if (f.key_kind == TableKeyKind::kString) {
                if (is_get) {
                    Out() << "        if (__vs->size_ == " << f.key.size() << " && memcmp(__vs->data_, \"" << EscapeCStringLiteral(f.key) << "\", " << f.key.size()
                          << ") == 0) { *__finish = true; return s->" << f.c_field_name << "; }\n";
                } else {
                    const auto id = StringId(f.key);
                    Out() << "        if (__vs->size_ == " << f.key.size() << " && memcmp(__vs->data_, \"" << EscapeCStringLiteral(f.key) << "\", " << f.key.size() << ") == 0) { s->" << f.c_field_name
                          << " = v; tbl->spec_vals[" << f_idx << "] = v; tbl->spec_keys[" << f_idx << "] = (CVar){.type_ = VAR_STRINGID, .data_.i = " << id << "}; *__finish = true; return; }\n";
                }
            }
            f_idx++;
        }
        Out() << "    }\n";
    }

    // ---- int keys ----
    if (meta.has_int_keys) {
        Out() << "    if (k.type_ == VAR_INT) {\n";
        Out() << "        switch (k.data_.i) {\n";
        int f_idx = 0;
        for (const auto &f: meta.fields) {
            if (f.key_kind == TableKeyKind::kInt) {
                if (is_get) {
                    Out() << "            case " << FormatCInt64Literal(f.int_value) << ": *__finish = true; return s->" << f.c_field_name << ";\n";
                } else {
                    Out() << "            case " << FormatCInt64Literal(f.int_value) << ": s->" << f.c_field_name << " = v; tbl->spec_vals[" << f_idx << "] = v; tbl->spec_keys[" << f_idx
                          << "] = k; *__finish = true; return;\n";
                }
            }
            f_idx++;
        }
        Out() << "            default: break;\n";
        Out() << "        }\n";
        Out() << "    } else if (k.type_ == VAR_FLOAT) {\n";
        Out() << "        double __fval = k.data_.f;\n";
        f_idx = 0;
        for (const auto &f: meta.fields) {
            if (f.key_kind == TableKeyKind::kInt) {
                if (is_get) {
                    Out() << "        if (FlIntFloatEqual(" << FormatCInt64Literal(f.int_value) << ", __fval)) { *__finish = true; return s->" << f.c_field_name << "; }\n";
                } else {
                    Out() << "        if (FlIntFloatEqual(" << FormatCInt64Literal(f.int_value) << ", __fval)) { s->" << f.c_field_name << " = v; tbl->spec_vals[" << f_idx << "] = v; tbl->spec_keys["
                          << f_idx << "] = k; *__finish = true; return; }\n";
                }
            }
            f_idx++;
        }
        Out() << "    }\n";
    }

    // ---- float keys ----
    if (meta.has_float_keys) {
        Out() << "    if (k.type_ == VAR_FLOAT) {\n";
        Out() << "        double __fval = k.data_.f;\n";
        int f_idx = 0;
        for (const auto &f: meta.fields) {
            if (f.key_kind == TableKeyKind::kFloat) {
                if (is_get) {
                    Out() << "        if (__fval == " << FormatCDoubleLiteral(f.float_value) << ") { *__finish = true; return s->" << f.c_field_name << "; }\n";
                } else {
                    Out() << "        if (__fval == " << FormatCDoubleLiteral(f.float_value) << ") { s->" << f.c_field_name << " = v; tbl->spec_vals[" << f_idx << "] = v; tbl->spec_keys[" << f_idx
                          << "] = k; *__finish = true; return; }\n";
                }
            }
            f_idx++;
        }
        Out() << "    } else if (k.type_ == VAR_INT) {\n";
        Out() << "        int64_t __ival = k.data_.i;\n";
        f_idx = 0;
        for (const auto &f: meta.fields) {
            if (f.key_kind == TableKeyKind::kFloat) {
                if (is_get) {
                    Out() << "        if (FlIntFloatEqual(__ival, " << FormatCDoubleLiteral(f.float_value) << ")) { *__finish = true; return s->" << f.c_field_name << "; }\n";
                } else {
                    Out() << "        if (FlIntFloatEqual(__ival, " << FormatCDoubleLiteral(f.float_value) << ")) { s->" << f.c_field_name << " = v; tbl->spec_vals[" << f_idx
                          << "] = v; tbl->spec_keys[" << f_idx << "] = k; *__finish = true; return; }\n";
                }
            }
            f_idx++;
        }
        Out() << "    }\n";
    }

    // ---- bool keys ----
    if (meta.has_bool_keys) {
        Out() << "    if (k.type_ == VAR_BOOL) {\n";
        Out() << "        bool __bval = k.data_.b;\n";
        int f_idx = 0;
        for (const auto &f: meta.fields) {
            if (f.key_kind == TableKeyKind::kBool) {
                if (is_get) {
                    Out() << "        if (__bval == " << (f.bool_value ? "true" : "false") << ") { *__finish = true; return s->" << f.c_field_name << "; }\n";
                } else {
                    Out() << "        if (__bval == " << (f.bool_value ? "true" : "false") << ") { s->" << f.c_field_name << " = v; tbl->spec_vals[" << f_idx << "] = v; tbl->spec_keys[" << f_idx
                          << "] = k; *__finish = true; return; }\n";
                }
            }
            f_idx++;
        }
        Out() << "    }\n";
    }
}

void CGen::EmitSpecTypeBoilerplate(const std::string &spec_type, const SpecTypeMetadata &meta) {
    // 发射 typedef + 特化 get/set 函数到 Headers section（每个 spec 类型仅一次）。
    SectionGuard sg(*this, Section::Headers);
    const auto get_fn = std::format("FlGetTableStrId_{}", spec_type);
    const auto set_fn = std::format("FlSetTableStrId_{}", spec_type);

    // typedef
    Out() << "typedef struct " << spec_type << " {\n";
    for (const auto &f: meta.fields) {
        Out() << "    CVar " << f.c_field_name << ";\n";
    }
    Out() << "} " << spec_type << ";\n\n";

    // ---- get 函数 ----
    Out() << "static CVar " << get_fn << "(VarTable *tbl, CVar k, bool *__finish) {\n";
    Out() << "    " << spec_type << " *s = (" << spec_type << " *)tbl->spec;\n";
    EmitSpecAccessorBody(meta, /*is_get=*/true);
    Out() << "    *__finish = false;\n";
    Out() << "    return (CVar){VAR_NIL};\n";
    Out() << "}\n\n";

    // ---- set 函数 ----
    Out() << "static void " << set_fn << "(VarTable *tbl, CVar k, CVar v, bool *__finish) {\n";
    Out() << "    " << spec_type << " *s = (" << spec_type << " *)tbl->spec;\n";
    EmitSpecAccessorBody(meta, /*is_get=*/false);
    Out() << "    *__finish = false;\n";
    Out() << "}\n\n";
}

void CGen::GenerateHeader() {
    SectionGuard runtime_header(*this, Section::Headers);
    // 标准库声明、平台/后端适配器与纯 C99 核心运行时头现由 AssembleCTranslationUnit 统一拼装。

    // 前置发射所有 spec 类型的 typedef + 特化 get/set 函数（读取 TypeInferencer 预计算的
    // ir.spec_type_metadata）。CGen 不再在 CompileTableconstructor 里懒发射这些样板代码。
    std::vector<std::string> spec_types;
    for (const auto &[name, meta]: ir().spec_type_metadata) spec_types.push_back(name);
    std::sort(spec_types.begin(), spec_types.end());
    for (const auto &name: spec_types) EmitSpecTypeBoilerplate(name, ir().spec_type_metadata.at(name));
}

void CGen::GenerateGlobal(const SyntaxTreeInterfacePtr &chunk) {
    SectionGuard sg(*this, Section::Globals);
    Out() << "// ===== Global Variables =====\n\n";

    // 静态全局的CVar
    // 定义初始化器宏
    Out() << "static const CVar kNil = (CVar){.type_ = VAR_NIL};\n";
    Out() << "static const CVar kTrue = (CVar){.type_ = VAR_BOOL, .data_.b = true};\n";
    Out() << "static const CVar kFalse = (CVar){.type_ = VAR_BOOL, .data_.b = false};\n";

    // 遍历顶层的 local 变量定义，生成全局常量
    DEBUG_ASSERT(chunk->Type() == SyntaxTreeType::Block);

    repeated_file_underscore_ = false;
    {
        int underscore_count = 0;
        for (const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(chunk); const auto &stmt: block->Stmts()) {
            if (stmt->Type() != SyntaxTreeType::LocalVar) {
                continue;
            }
            const auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
            const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(local_var->Namelist());
            if (!namelist) {
                continue;
            }
            for (const auto &name: namelist->Names()) {
                if (name == "_") {
                    ++underscore_count;
                }
            }
        }
        repeated_file_underscore_ = underscore_count > 1;
    }
    bool emitted_file_underscore = false;

    for (const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(chunk); const auto &stmt: block->Stmts()) {
        if (stmt->Type() == SyntaxTreeType::LocalVar) {
            const auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
            const auto namelist = local_var->Namelist();
            const auto explist = local_var->Explist();

            if (!namelist) {
                continue;
            }

            DEBUG_ASSERT(namelist->Type() == SyntaxTreeType::NameList);

            const auto namelist_ptr = std::dynamic_pointer_cast<SyntaxTreeNamelist>(namelist);
            const auto &names = namelist_ptr->Names();

            static const std::vector<SyntaxTreeInterfacePtr> empty_exps;
            const auto explist_ptr = explist ? std::dynamic_pointer_cast<SyntaxTreeExplist>(explist) : nullptr;
            const auto &exps = explist_ptr ? explist_ptr->Exps() : empty_exps;

            for (size_t i = 0; i < names.size(); ++i) {
                const auto &name = names[i];
                SyntaxTreeInterfacePtr exp = (i < exps.size()) ? exps[i] : nullptr;

                InferredType global_type = ir().global_const_vars.at(name);
                const auto cname = CIdent(name);
                const auto exp_node = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
                if (name == "_" && repeated_file_underscore_) {
                    if (!emitted_file_underscore) {
                        Out() << "static CVar " << cname << ";\n";
                        global_const_table_vars_.insert(cname);
                        emitted_file_underscore = true;
                    }
                    // 复杂初值已搬进 init 函数体；声明处的 nil 占位不能先把上一个 `_` 清掉。
                    if (!(exp && exp->IsMovedInitPlaceholder())) {
                        const std::string cvar_init = exp ? CompileExp(exp) : "(CVar){.type_ = VAR_NIL}";
                        global_initializers_ << "    " << cname << " = " << cvar_init << ";\n";
                    }
                    continue;
                }
                // 文件级数值 local 是常量。再赋值在类型推断阶段就已经报错，这里一律 static const。
                if (global_type == T_INT) {
                    if (!exp_node || exp_node->GetExpKind() == ExpKind::kNil) {
                        Out() << "static const int64_t " << cname << " = 0;\n";
                    } else {
                        Out() << "static const int64_t " << cname << " = " << CompileNumericExp(exp) << ";\n";
                    }
                } else if (global_type == T_FLOAT) {
                    if (!exp_node || exp_node->GetExpKind() == ExpKind::kNil) {
                        Out() << "static const double " << cname << " = 0.0;\n";
                    } else {
                        Out() << "static const double " << cname << " = " << CompileNumericExp(exp) << ";\n";
                    }
                } else {
                    // 非数值字面量：保留 static CVar（不可 C const，因 __fakelua_init 要写一次）。
                    // 文件级绑定：推断期禁整槽再赋；表在 init 里经 SET_TABLE 创建即带 CONST_FLAG。
                    // 记入 global_const_table_vars_，供 CompileVar 识别已声明的文件级 CVar。
                    const std::string cvar_init = exp ? CompileExp(exp) : "(CVar){.type_ = VAR_NIL}";
                    Out() << "static CVar " << cname << ";\n";
                    global_initializers_ << "    " << cname << " = " << cvar_init << ";\n";
                    global_const_table_vars_.insert(cname);
                }
            }
        }
    }

    Out() << "\n";
}

void CGen::GenerateDecls(const SyntaxTreeInterfacePtr &chunk, GenResult &gr) {
    SectionGuard sg(*this, Section::Decls);
    Out() << "\n// ===== Function Declarations =====\n\n";

    for (const auto &func: all_funcs_) {
        const std::string &name = func->unique_c_name;
        FuncInfo *prev = cur_func_info_;
        cur_func_info_ = func.get();
        const auto cparams = ParamSlotCIdents(func.get(), func->params);
        cur_func_info_ = prev;

        const char *linkage = aot_mode_ ? "static " : "";
        // 生成带有 VarClosure *_CL 的函数声明
        Out() << linkage << "CVar " << name << "(VarClosure *_CL";
        for (size_t i = 0; i < cparams.size(); ++i) {
            Out() << ", CVar " << cparams[i];
        }
        Out() << ");\n";

        bool is_vararg = func->is_vararg;
        const std::string lua_key = (func->parent == nullptr && !func->name.empty()) ? func->name : name;
        gr.function_names[lua_key] = JitFunctionInfo{static_cast<int>(func->params.size()), is_vararg, name};
        if (lua_key != name) {
            gr.function_names[name] = JitFunctionInfo{static_cast<int>(func->params.size()), is_vararg, name};
        }
        if (!cur_package_name_.empty() && func->parent == nullptr && func->unique_c_name != kInitFunctionName && !func->name.empty()) {
            std::string pkg_func_name = cur_package_name_ + "." + func->name;
            gr.function_names[pkg_func_name] = JitFunctionInfo{static_cast<int>(func->params.size()), is_vararg, name};
        }
        const bool chunk_local_fn = func->parent == nullptr && func->node != nullptr && func->node->Type() == SyntaxTreeType::LocalFunction && !func->name.empty();
        if (chunk_local_fn) {
            chunk_local_vm_names_.insert(lua_key);
            if (lua_key != name) {
                chunk_local_vm_names_.insert(name);
            }
            if (!cur_package_name_.empty() && func->unique_c_name != kInitFunctionName) {
                chunk_local_vm_names_.insert(cur_package_name_ + "." + func->name);
            }
        }

        // 数学特化只挂在文件级函数上。嵌套函数与文件级函数同名时不能套用那份特化，
        // 否则多返回值的嵌套函数会生成 int64_t __fl_func_N_0() { return FlMakeMulti(...); }。
        if (func->parent == nullptr) {
            if (const auto math_it = ir().math_param_positions.find(func->name); math_it != ir().math_param_positions.end()) {
                const auto &math_params = math_it->second;
                const int num_specs = 1 << static_cast<int>(math_params.size());
                for (int bitmask = 0; bitmask < num_specs; ++bitmask) {
                    const auto spec_name = SpecFuncName(name, math_params, bitmask);
                    const auto spec_ret = GetSpecReturnType(func->name, bitmask);
                    const SyntaxTreeInterface *parlist_ptr = nullptr;
                    if (func->funcbody) {
                        const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(func->funcbody);
                        if (fb && fb->Parlist()) parlist_ptr = fb->Parlist().get();
                    }
                    Out() << linkage << SpecReturnCTypeName(spec_ret) << " " << spec_name << "(";
                    EmitSpecParamList(func->params, cparams, math_params, bitmask, FindSpecFuncContext(func->name, bitmask), parlist_ptr);
                    Out() << ");\n";
                    // 注册特化函数名，使 CompileFunctioncall 能将其识别为
                    // 本地调用（同文件直接调用）。
                    gr.function_names[spec_name] = JitFunctionInfo{static_cast<int>(func->params.size()), is_vararg, spec_name};
                }
                // 动态去优化变体（签名与入口分发器一致），前向声明与定义保持同步。
                Out() << linkage << "CVar " << name << "__dyn(VarClosure *_CL";
                for (size_t i = 0; i < cparams.size(); ++i) {
                    Out() << ", CVar " << cparams[i];
                }
                Out() << ");\n";
            }
        }
    }

    Out() << "\n";
}

std::string CGen::CompileFuncName(const SyntaxTreeInterfacePtr &ptr) {
    DEBUG_ASSERT(ptr->Type() == SyntaxTreeType::FuncName);

    const auto name = std::dynamic_pointer_cast<SyntaxTreeFuncname>(ptr);
    const auto funcnamelistptr = name->FuncNameList();

    DEBUG_ASSERT(funcnamelistptr->Type() == SyntaxTreeType::FuncNameList);
    const auto funcnamelist = std::dynamic_pointer_cast<SyntaxTreeFuncnamelist>(funcnamelistptr);
    const auto &namelist = funcnamelist->Funcnames();

    DEBUG_ASSERT(namelist.size() == 1);

    DEBUG_ASSERT(name->ColonName().empty());

    return namelist[0];
}

[[noreturn]] void CGen::ThrowError(const std::string &msg, const SyntaxTreeInterfacePtr &ptr) {
    ThrowFakeluaException(std::format("Code generate failed, {} at {}", msg, SyntaxTreeLocationStr(file_name_, ptr)));
}

[[noreturn]] void CGen::ThrowSpecMiss(const std::string &msg, const SyntaxTreeInterfacePtr &ptr) {
    // 与 ThrowError 文本保持一致，仅省去 BuildFakeluaErrorMessage 的 ERROR 日志：
    // 这是「试不了原生就回退动态」的常规信号，每个多态函数都可能触发，不应刷错误日志。
    throw FakeluaSpecMissException(std::format("{} at {}", msg, SyntaxTreeLocationStr(file_name_, ptr)));
}

bool CGen::BlockEndsWithReturn(const SyntaxTreeInterfacePtr &block) {
    const auto block_ptr = std::dynamic_pointer_cast<SyntaxTreeBlock>(block);
    const auto &stmts = block_ptr->Stmts();
    if (stmts.empty()) {
        return false;
    }
    return stmts.back()->Type() == SyntaxTreeType::Return;
}

std::vector<std::string> CGen::CompileParList(const SyntaxTreeInterfacePtr &parlist) {
    DEBUG_ASSERT(parlist->Type() == SyntaxTreeType::ParList);
    const auto parlist_ptr = std::dynamic_pointer_cast<SyntaxTreeParlist>(parlist);

    // PreProcessor 已确保不存在变长参数
    DEBUG_ASSERT(!parlist_ptr->VarParams());

    const auto namelist = parlist_ptr->Namelist();
    DEBUG_ASSERT(namelist);
    DEBUG_ASSERT(namelist->Type() == SyntaxTreeType::NameList);
    const auto namelist_ptr = std::dynamic_pointer_cast<SyntaxTreeNamelist>(namelist);
    auto &param_names = namelist_ptr->Names();

    std::set<std::string> param_names_set;
    for (const auto &key: ar().global_const_names) {
        param_names_set.insert(key);
    }

    for (auto &name: param_names) {
        if (param_names_set.contains(name) && name != "_") {
            ThrowError("the param name is duplicated: " + name, namelist_ptr);
        }
        param_names_set.insert(name);
    }

    return param_names;
}

void CGen::GenerateImpl(const SyntaxTreeInterfacePtr &chunk, GenResult &gr) {
    SectionGuard sg(*this, Section::Impls);
    DEBUG_ASSERT(chunk->Type() == SyntaxTreeType::Block);

    auto compile_func = [this](FuncInfo *func) {
        const std::string &name = func->unique_c_name;
        SyntaxTreeInterfacePtr funcbody = func->funcbody;

        if (!funcbody) {
            return;
        }

        FuncInfo *prev_func_info = cur_func_info_;
        cur_func_info_ = func;

        DEBUG_ASSERT(funcbody->Type() == SyntaxTreeType::FuncBody);
        const auto funcbody_ptr = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(funcbody);
        const auto parlist = funcbody_ptr->Parlist();
        std::vector<std::string> func_params;
        if (parlist) {
            func_params = CompileParList(parlist);
        }

        const auto func_block = funcbody_ptr->Block();
        const auto c_func_params = ParamSlotCIdents(func, func_params);
        // 数学特化只挂在文件级函数上。嵌套函数即使与文件级函数同名也不套用那份特化。
        const auto math_it = func->parent == nullptr ? ir().math_param_positions.find(func->name) : ir().math_param_positions.end();
        if (math_it != ir().math_param_positions.end()) {
            const auto &math_params = math_it->second;
            const int num_specs = 1 << static_cast<int>(math_params.size());
            for (int bitmask = 0; bitmask < num_specs; ++bitmask) {
                const auto spec_name = SpecFuncName(name, math_params, bitmask);
                const auto spec_ret = GetSpecReturnType(func->name, bitmask);
                Out() << (aot_mode_ ? "static " : "") << SpecReturnCTypeName(spec_ret) << " " << spec_name << "(";
                EmitSpecParamList(func_params, c_func_params, math_params, bitmask, FindSpecFuncContext(func->name, bitmask), parlist ? parlist.get() : nullptr);
                Out() << ") {\n";
                CompileFuncBody(func->name, func_block, bitmask, sections_[static_cast<size_t>(Section::Impls)]);
                if (!BlockEndsWithReturn(func_block)) {
                    Out() << "    if (kFlTrackFrame && fl_lua_frames && fl_lua_depth) { int __fl_d = *fl_lua_depth - 1; if (__fl_d < 0) __fl_d = 0; *fl_lua_depth = __fl_d; if (__builtin_expect(!!(__fl_d >= kFlLuaStackMax), 0)) fl_lua_frames[kFlLuaStackMax] = __fl_saved_frame; fl_active_loc = __fl_d > 0 ? (FlLuaLoc *)&fl_lua_frames[__fl_d - 1 < kFlLuaStackMax ? __fl_d - 1 : kFlLuaStackMax] : fl_active_base; }\n";
                    if (spec_ret == T_INT) {
                        Out() << "    return 0;\n";
                    } else if (spec_ret == T_FLOAT) {
                        Out() << "    return 0.0;\n";
                    } else {
                        Out() << "    return kNil;\n";
                    }
                }
                Out() << "}\n";
            }
            // 动态去优化变体：与未特化函数同样按 CVar 动态编译。入口分发器在
            // 数学参数为非数值（string/bool/nil 等）时分派到这里，由函数体内的
            // Lua 层 type() 守卫/动态运算决定语义（与 INTERP 后端行为一致），
            // 而不是在函数入口直接抛错导致整个进程 abort。
            const auto dyn_name = name + "__dyn";
            Out() << (aot_mode_ ? "static " : "") << "CVar " << dyn_name << "(VarClosure *_CL";
            for (size_t i = 0; i < c_func_params.size(); ++i) {
                Out() << ", CVar " << c_func_params[i];
            }
            Out() << ") {\n";
            CompileFuncBody(func->name, func_block, -1, sections_[static_cast<size_t>(Section::Impls)]);
            if (!BlockEndsWithReturn(func_block)) {
                Out() << "    if (kFlTrackFrame && fl_lua_frames && fl_lua_depth) { int __fl_d = *fl_lua_depth - 1; if (__fl_d < 0) __fl_d = 0; *fl_lua_depth = __fl_d; if (__builtin_expect(!!(__fl_d >= kFlLuaStackMax), 0)) fl_lua_frames[kFlLuaStackMax] = __fl_saved_frame; fl_active_loc = __fl_d > 0 ? (FlLuaLoc *)&fl_lua_frames[__fl_d - 1 < kFlLuaStackMax ? __fl_d - 1 : kFlLuaStackMax] : fl_active_base; }\n    return kNil;\n";
            }
            Out() << "}\n";
            GenerateEntryDispatcher(name, func->name, c_func_params, math_params, dyn_name);
        } else {
            Out() << (aot_mode_ ? "static " : "") << "CVar " << name << "(VarClosure *_CL";
            for (size_t i = 0; i < c_func_params.size(); ++i) {
                Out() << ", CVar " << c_func_params[i];
            }
            Out() << ") {\n";
            CompileFuncBody(func->name, func_block, -1, sections_[static_cast<size_t>(Section::Impls)]);
            if (!BlockEndsWithReturn(func_block)) {
                Out() << "    if (kFlTrackFrame && fl_lua_frames && fl_lua_depth) { int __fl_d = *fl_lua_depth - 1; if (__fl_d < 0) __fl_d = 0; *fl_lua_depth = __fl_d; if (__builtin_expect(!!(__fl_d >= kFlLuaStackMax), 0)) fl_lua_frames[kFlLuaStackMax] = __fl_saved_frame; fl_active_loc = __fl_d > 0 ? (FlLuaLoc *)&fl_lua_frames[__fl_d - 1 < kFlLuaStackMax ? __fl_d - 1 : kFlLuaStackMax] : fl_active_base; }\n    return kNil;\n";
            }
            Out() << "}\n";
        }

        cur_func_info_ = prev_func_info;
    };

    FuncInfo *init_func = nullptr;
    for (const auto &func: all_funcs_) {
        if (func->unique_c_name == kInitFunctionName) {
            init_func = func.get();
            break;
        }
    }
    if (init_func) {
        compile_func(init_func);
    }
    for (const auto &func: all_funcs_) {
        if (func.get() == init_func) continue;
        compile_func(func.get());
    }
}

void CGen::GenerateEntryDispatcher(const std::string &c_name, const std::string &lua_name, const std::vector<std::string> &func_params, const std::vector<int> &math_param_indices,
                                   const std::string &dyn_name) {
    const int k = static_cast<int>(math_param_indices.size());
    const int num_specs = 1 << k;

    Out() << (aot_mode_ ? "static " : "") << "CVar " << c_name << "(VarClosure *_CL";
    for (size_t i = 0; i < func_params.size(); ++i) {
        Out() << ", CVar " << func_params[i];
    }
    Out() << ") {\n";

    // 任一数学参数不是数值时（string/bool/nil/table 等），spec miss → 去优化到
    // 动态变体执行，对齐 INTERP 后端：函数体内可能存在 type() 守卫提前 return，
    // 或 tonumber() 转换等合法 Lua 语义，入口无权直接判错。
    Out() << "    if (__builtin_expect(!!(";
    for (int i = 0; i < k; ++i) {
        if (i > 0) {
            Out() << " || ";
        }
        const auto &mp_name = func_params[static_cast<size_t>(math_param_indices[i])];
        Out() << std::format("({0}.type_ != VAR_INT && {0}.type_ != VAR_FLOAT)", mp_name);
    }
    Out() << "), 0)) { return " << dyn_name << "(_CL";
    for (size_t i = 0; i < func_params.size(); ++i) {
        Out() << ", " << func_params[i];
    }
    Out() << "); }\n";

    Out() << "    int flua_spec_idx = ";
    for (int i = 0; i < k; ++i) {
        if (i > 0) {
            Out() << " | ";
        }
        const auto &mp_name = func_params[static_cast<size_t>(math_param_indices[i])];
        if (i == 0) {
            Out() << std::format("({}.type_ == VAR_FLOAT ? {} : {})", mp_name, static_cast<int>(kMathParamFloat), static_cast<int>(kMathParamInt));
        } else {
            Out() << std::format("(({}.type_ == VAR_FLOAT ? {} : {}) << {})", mp_name, static_cast<int>(kMathParamFloat), static_cast<int>(kMathParamInt), i);
        }
    }
    Out() << ";\n";

    Out() << "    switch (flua_spec_idx) {\n";
    for (int bitmask = 0; bitmask < num_specs; ++bitmask) {
        const auto spec_name = SpecFuncName(c_name, math_param_indices, bitmask);

        std::string args_str = BuildSpecCallArgs(func_params, math_param_indices, bitmask);

        if (const auto spec_ret = GetSpecReturnType(lua_name, bitmask); spec_ret == T_INT || spec_ret == T_FLOAT) {
            const auto native_tmp = std::format("flua_r_{}", bitmask);
            Out() << std::format("        case {}: {{ {} {} = {}({}); return {}; }}\n", bitmask, SpecReturnCTypeName(spec_ret), native_tmp, spec_name, args_str, BoxNativeValue(native_tmp, spec_ret));
        } else {
            Out() << std::format("        case {}: return {}({});\n", bitmask, spec_name, args_str);
        }
    }
    Out() << "    }\n";
    Out() << "    return kNil;\n";
    Out() << "}\n";
}

std::string CGen::GenTab() const {
    const auto tab_size = static_cast<size_t>(cur_tab_) * 4;
    std::string tabs(tab_size, ' ');
    return tabs;
}

void CGen::EmitFramedReturn(const std::string &expr, const std::string &ctype) {
    const auto tab = GenTab();
    // GCC 不弹帧。-O0 也不会把临时变量消掉，返回值必须直接 return，否则每次调用多一次结构体拷贝。
    Out() << tab << "{ " << ctype << " __fl_frame_ret = " << expr << "; if (kFlTrackFrame && fl_lua_frames && fl_lua_depth) { int __fl_d = *fl_lua_depth - 1; if (__fl_d < 0) __fl_d = 0; *fl_lua_depth = __fl_d; if (__builtin_expect(!!(__fl_d >= kFlLuaStackMax), 0)) fl_lua_frames[kFlLuaStackMax] = __fl_saved_frame; fl_active_loc = __fl_d > 0 ? (FlLuaLoc *)&fl_lua_frames[__fl_d - 1 < kFlLuaStackMax ? __fl_d - 1 : kFlLuaStackMax] : fl_active_base; } return __fl_frame_ret; }\n";
}

void CGen::EmitLuaLine(const SyntaxTreeInterface *node, bool emit_loc_set) {
    if (node == nullptr) {
        return;
    }
    const int line = static_cast<int>(node->Loc().begin.line);
    if (line <= 0) {
        return;
    }
    if (emit_line_directives_) {
        Out() << "#line " << line << " \"" << EscapeCStringLiteral(code_file_name_) << "\"\n";
    }
    if (emit_loc_set) {
        Out() << GenTab() << "if (kFlLuaRecordStmtLine) { if (fl_lua_frames && fl_lua_depth && *fl_lua_depth > 0) { int __fl_top = *fl_lua_depth - 1; if (__fl_top >= kFlLuaStackMax) __fl_top = kFlLuaStackMax; fl_active_loc = (FlLuaLoc *) &fl_lua_frames[__fl_top]; } fl_active_loc->file = fl_lua_file; fl_active_loc->line = " << line << "; }\n";
    }
}

bool CGen::StmtCanThrow(const SyntaxTreeInterfacePtr &stmt) {
    if (!stmt) {
        return false;
    }
    switch (stmt->Type()) {
        case SyntaxTreeType::Break:
        case SyntaxTreeType::Continue:
        case SyntaxTreeType::Goto:
        case SyntaxTreeType::Label:
        case SyntaxTreeType::Empty:
        case SyntaxTreeType::Block:
            return false;
        case SyntaxTreeType::If: {
            const auto if_stmt = std::dynamic_pointer_cast<SyntaxTreeIf>(stmt);
            if (!if_stmt || !IsPureNativeBoolExp(if_stmt->Exp())) {
                return true;
            }
            if (const auto elseifs = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(if_stmt->ElseIfs())) {
                for (size_t i = 0; i < elseifs->ElseifSize(); ++i) {
                    if (!IsPureNativeBoolExp(elseifs->ElseifExp(i))) {
                        return true;
                    }
                }
            }
            return false;
        }
        case SyntaxTreeType::While: {
            const auto while_stmt = std::dynamic_pointer_cast<SyntaxTreeWhile>(stmt);
            return !while_stmt || !IsPureNativeBoolExp(while_stmt->Exp());
        }
        case SyntaxTreeType::Assign: {
            const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(stmt);
            const auto varlist = assign ? std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist()) : nullptr;
            const auto explist = assign ? std::dynamic_pointer_cast<SyntaxTreeExplist>(assign->Explist()) : nullptr;
            if (!varlist || !explist || varlist->Vars().size() != 1 || explist->Exps().size() != 1) {
                return true;
            }
            const auto v_ptr = std::dynamic_pointer_cast<SyntaxTreeVar>(varlist->Vars()[0]);
            if (!v_ptr || v_ptr->GetVarKind() != VarKind::kSimple) {
                return true;
            }
            if (!IsTypedNativeVar(v_ptr->GetName(), v_ptr.get())) {
                return true;
            }
            return !IsPureNativeNumericExp(explist->Exps()[0]);
        }
        case SyntaxTreeType::LocalVar: {
            const auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
            const auto namelist = local_var ? std::dynamic_pointer_cast<SyntaxTreeNamelist>(local_var->Namelist()) : nullptr;
            if (!namelist) {
                return false;
            }
            const auto &names = namelist->Names();
            static const std::vector<SyntaxTreeInterfacePtr> empty_exps;
            const auto explist = local_var->Explist();
            const auto &exps = explist ? std::dynamic_pointer_cast<SyntaxTreeExplist>(explist)->Exps() : empty_exps;
            if (exps.size() > names.size()) {
                return true;
            }
            if (!exps.empty() && (ar().function_call_exps.contains(exps.back().get()) || IsVarargExp(exps.back()))) {
                return true;
            }
            for (size_t i = 0; i < names.size(); ++i) {
                const auto &name = names[i];
                if (ar().global_const_names.contains(name) || IsCapturedInStmt(stmt.get(), name)) {
                    return true;
                }
                if (i < exps.size()) {
                    const auto type = LookupNodeType(exps[i].get());
                    if ((type != T_INT && type != T_FLOAT) || !IsPureNativeNumericExp(exps[i])) {
                        return true;
                    }
                }
            }
            return false;
        }
        case SyntaxTreeType::Return: {
            const auto return_stmt = std::dynamic_pointer_cast<SyntaxTreeReturn>(stmt);
            if (!return_stmt || !return_stmt->Explist()) {
                return false;
            }
            const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(return_stmt->Explist());
            if (!explist || explist->Exps().empty()) {
                return false;
            }
            if (explist->Exps().size() == 1 && cur_spec_ctx_) {
                if (const auto spec_ret = GetSpecReturnType(cur_spec_ctx_->func_name, cur_spec_ctx_->bitmask);
                    (spec_ret == T_INT || spec_ret == T_FLOAT) && IsPureNativeNumericExp(explist->Exps()[0])) {
                    return false;
                }
            }
            return true;
        }
        default:
            return true;
    }
}

InferredType CGen::LookupNodeType(SyntaxTreeInterface *node) const {
    if (cur_spec_ctx_ && cur_spec_ctx_->snapshot) {
        if (const auto it = cur_spec_ctx_->snapshot->find(node); it != cur_spec_ctx_->snapshot->end()) {
            return it->second;
        }
    }
    if (const auto it = ir().main_eval_types.find(node); it != ir().main_eval_types.end()) {
        return it->second;
    }
    return T_UNKNOWN;
}

InferredType CGen::GetSpecReturnType(const std::string &func_name, int bitmask) const {
    const auto it = ir().specialization_return_types.find(func_name);
    DEBUG_ASSERT(it != ir().specialization_return_types.end());
    DEBUG_ASSERT(bitmask >= 0 && bitmask < static_cast<int>(it->second.size()));
    return it->second[static_cast<size_t>(bitmask)];
}

std::string CGen::GetKeyDescriptor(const std::string &key, TableKeyKind kind) {
    if (kind == TableKeyKind::kString) return "S_" + key;
    if (kind == TableKeyKind::kInt) return "I_" + key;
    if (kind == TableKeyKind::kBool) return "B_" + key;
    return "F_" + key;
}

std::string CGen::GetSpecTypeForVar(const SyntaxTreeInterfacePtr &pe) const {
    // 从 TypeInferencer 标注的 ir.var_spec_annotations 中获取流敏感 spec 类型名。
    if (const auto it = ir().var_spec_annotations.find(pe.get()); it != ir().var_spec_annotations.end()) {
        return it->second;
    }
    return "";
}

bool CGen::IsSpecField(const std::string &spec_type, const std::string &key, TableKeyKind kind) const {
    const auto it = ir().spec_type_metadata.find(spec_type);
    if (it == ir().spec_type_metadata.end()) return false;
    return it->second.field_key_descs.contains(GetKeyDescriptor(key, kind));
}

bool CGen::TryMatchSpecKey(const std::string &spec_type, const std::string &key_repr, TableKeyKind kind) const {
    if (spec_type.empty()) return false;
    return IsSpecField(spec_type, key_repr, kind);
}

std::string CGen::GetSpecFieldCName(const std::string &spec_type, const std::string &key, TableKeyKind kind) const {
    const auto it = ir().spec_type_metadata.find(spec_type);
    if (it == ir().spec_type_metadata.end()) return "";
    const auto fit = it->second.c_field_names.find(GetKeyDescriptor(key, kind));
    return fit == it->second.c_field_names.end() ? "" : fit->second;
}

int CGen::GetSpecFieldIndex(const std::string &spec_type, const std::string &key, TableKeyKind kind) const {
    const auto it = ir().spec_type_metadata.find(spec_type);
    if (it == ir().spec_type_metadata.end()) return -1;
    const auto fit = it->second.field_indices.find(GetKeyDescriptor(key, kind));
    return fit == it->second.field_indices.end() ? -1 : fit->second;
}

InferredType CGen::GetSpecFieldType(const std::string &spec_type, const std::string &key, TableKeyKind kind) const {
    const auto it = ir().spec_type_metadata.find(spec_type);
    if (it == ir().spec_type_metadata.end()) return T_UNKNOWN;
    const auto fit = it->second.field_types.find(GetKeyDescriptor(key, kind));
    return fit == it->second.field_types.end() ? T_UNKNOWN : fit->second;
}

void CGen::CompileFuncBody(const std::string &func_name, const SyntaxTreeInterfacePtr &func_block, int spec_bitmask, std::ostream &out) {
    SectionGuard section_guard(*this, Section::Body);
    // 初始化特化上下文：从 ir.spec_func_context 查得当前版本的 snapshot/func_name/bitmask。
    const SpecFuncContext *ctx = nullptr;
    if (spec_bitmask >= 0) {
        if (const auto it = ir().spec_func_context.find(func_name); it != ir().spec_func_context.end()) {
            const auto &ctx_vec = it->second;
            if (static_cast<size_t>(spec_bitmask) < ctx_vec.size()) {
                ctx = &ctx_vec[static_cast<size_t>(spec_bitmask)];
            }
        }
    }
    cur_spec_ctx_ = ctx;

    // 将函数体编译到 body 缓冲区。
    func_temp_decls_.str("");
    func_temp_decls_.clear();
    auto &body_ss = sections_[static_cast<size_t>(Section::Body)];
    body_ss.str("");
    body_ss.clear();

    // 函数体先锚到定义行：prologue（参数装箱、临时声明）里的抛错也有位置。特化原生函数无需打桩。
    EmitLuaLine(cur_func_info_ ? cur_func_info_->node : nullptr, true);

    // Box captured parameters at the start of the function
    if (cur_func_info_) {
        const SyntaxTreeInterface *parlist_ptr = nullptr;
        SyntaxTreeInterfacePtr funcbody = cur_func_info_->funcbody;
        if (funcbody) {
            const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(funcbody);
            if (fb->Parlist()) parlist_ptr = fb->Parlist().get();
        }

        if (parlist_ptr) {
            for (size_t pi = 0; pi < cur_func_info_->params.size(); ++pi) {
                const auto &pname = cur_func_info_->params[pi];
                const auto cpname = DefSlotCIdent(parlist_ptr, pi, pname);
                if (IsSlotCapturedInStmt(parlist_ptr, pi, pname)) {
                    func_temp_decls_ << "    CVar *__box_" << cpname << " = FlAllocUpvalueBox(_S, FlInConstInit());\n";
                    if (cur_spec_ctx_) {
                        if (const auto pit = cur_spec_ctx_->entry_param_types.find(pname); pit != cur_spec_ctx_->entry_param_types.end()) {
                            if (pit->second == T_INT) {
                                func_temp_decls_ << std::format("    FlStoreUpvalueBox(_S, __box_{0}, (CVar){{.type_ = VAR_INT, .data_.i = {0}}});\n", cpname);
                                continue;
                            } else if (pit->second == T_FLOAT) {
                                func_temp_decls_ << std::format("    FlStoreUpvalueBox(_S, __box_{0}, (CVar){{.type_ = VAR_FLOAT, .data_.f = {0}}});\n", cpname);
                                continue;
                            }
                        }
                    }
                    func_temp_decls_ << "    FlStoreUpvalueBox(_S, __box_" << cpname << ", " << cpname << ");\n";
                } else if (cur_spec_ctx_) {
                    const auto eit = cur_spec_ctx_->entry_param_types.find(pname);
                    const auto bit = cur_spec_ctx_->param_types.find(pname);
                    if (eit != cur_spec_ctx_->entry_param_types.end() && bit != cur_spec_ctx_->param_types.end() && bit->second != eit->second) {
                        const std::string in_name = "__fl_param_" + cpname;
                        if (bit->second == T_FLOAT) {
                            func_temp_decls_ << "    double " << cpname << " = (double)" << in_name << ";\n";
                        } else {
                            func_temp_decls_ << "    CVar " << cpname << " = " << BoxNativeValue(in_name, eit->second) << ";\n";
                        }
                    }
                }
            }
        }
    }
    cur_tab_++;
    repeat_depth_ = 0;// 每个函数独立计数，避免跨函数标签名重复
    repeat_label_counter_ = 0;
    repeat_label_stack_.clear();
    for_cont_id_ = 0;
    for_cont_stack_.clear();
    label_uniq_ = 0;
    label_c_stack_.clear();
    CompileStmtBlock(func_block);
    cur_tab_--;

    // 写入调用方提供的输出流。
    if (func_name == kInitFunctionName) {
        // 编译完成加载执行 __fakelua_init 时，初始化文件名并将本编译单元的文件级全局位置变量地址
        // 传给宿主 State，后续运行期只修改 fl_lua_loc.line，抛异常时宿主直接从该地址读取文件与行号。
        // 若宿主已绑定 fl_const_alloc，入口即置位 __fakelua_init_flag__，使 init 中途失败后由
        // ConstAllocScope 析构自动回落到常规堆分配。
        out << "    if (fl_const_alloc != &fl_const_alloc_false) __fakelua_init_flag__ = true;\n";
        out << "    fl_lua_loc.file = fl_lua_file;\n";
        out << "    FakeluaRegisterLuaLoc(_S, kFlJitType, &fl_lua_loc);\n";
    }
    // 普通函数也会递归。GCC 上谁都不在每次调用时压帧，抛错分支带上函数名。
    // TCC 没有 .eh_frame，仍写帧。
    {
        const int def_line = (cur_func_info_ && cur_func_info_->node) ? static_cast<int>(cur_func_info_->node->Loc().begin.line) : 0;
        const std::string_view raw_name = cur_func_info_ ? std::string_view(cur_func_info_->name) : std::string_view{};
        const std::string frame_name = LuaCallFrameName(raw_name, cur_func_info_ && cur_func_info_->parent == nullptr, cur_package_name_);
        out << "    static const FlSpecHint fl_spec_hint = { \"" << EscapeCStringLiteral(frame_name) << "\", " << def_line << " };\n";
        out << "    (void)fl_spec_hint;\n";
        out << "    FlLuaFrame __fl_saved_frame;\n"
            << "    if (kFlTrackFrame && fl_lua_frames && fl_lua_depth) { int __fl_d = *fl_lua_depth; if (__fl_d < 0) __fl_d = 0; int __fl_i = __fl_d < kFlLuaStackMax ? __fl_d : kFlLuaStackMax; FlLuaFrame *__fl_fr = &fl_lua_frames[__fl_i]; if (__builtin_expect(!!(__fl_d >= kFlLuaStackMax), 0)) __fl_saved_frame = *__fl_fr; __fl_fr->file = fl_lua_file; __fl_fr->line = " << def_line << "; __fl_fr->func = \"" << EscapeCStringLiteral(frame_name) << "\"; *fl_lua_depth = __fl_d + 1; fl_active_loc = (FlLuaLoc *)__fl_fr; }\n";
    }
    out << func_temp_decls_.str();
    if (func_name == kInitFunctionName) out << global_initializers_.str();
    out << body_ss.str();
    if (func_name == kInitFunctionName) {
        // init 内 SET_TABLE 已给整棵表树打 CONST_FLAG；此处只标记 init 结束，
        // 之后再 SETTABLE const 表才会抛错。
        out << "    __fakelua_init_flag__ = true;\n";
    }

    // 清除特化上下文。
    cur_spec_ctx_ = nullptr;
    // section_guard 析构时自动恢复 cur_section_。
}

bool CGen::TryInferMathCallBitmask(const std::string &callee_name, const std::vector<SyntaxTreeInterfacePtr> &raw_args, int &bitmask) const {
    if (const auto math_it = ir().math_param_positions.find(callee_name); math_it != ir().math_param_positions.end()) {
        const auto &math_params = math_it->second;
        bitmask = 0;
        for (int i = 0; i < static_cast<int>(math_params.size()); ++i) {
            const int param_pos = math_params[i];
            if (param_pos >= static_cast<int>(raw_args.size())) {
                return false;// fewer args than math params: let slow-path deopt handle it
            }
            const auto &arg = raw_args[static_cast<size_t>(param_pos)];
            DEBUG_ASSERT(arg && arg->Type() == SyntaxTreeType::Exp);
            const auto arg_type = GetType(arg);
            if (arg_type == T_DYNAMIC) {
                return false;
            }
            if (arg_type == T_FLOAT) {
                bitmask |= (1 << i);
            }
        }
        return true;
    }
    ThrowFakeluaException("callee_name should be a math function");
}

bool CGen::TryInferMathCallSpec(const std::string &callee_name, const std::vector<SyntaxTreeInterfacePtr> &raw_args, int &bitmask, InferredType &spec_ret) const {
    [[maybe_unused]] bool ok = TryInferMathCallBitmask(callee_name, raw_args, bitmask);
    DEBUG_ASSERT(ok);
    spec_ret = GetSpecReturnType(callee_name, bitmask);
    return true;
}

InferredType CGen::GetType(const SyntaxTreeInterfacePtr &exp) const {
    if (!exp || exp->Type() != SyntaxTreeType::Exp) {
        return T_DYNAMIC;
    }
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    DEBUG_ASSERT(e);
    // For simple variables, the snapshot can be stale: CGen may degrade a
    // variable to CVar after TypeInferencer's single pass (e.g. assigned both
    // an int and a string in different branches). So we rely solely on CGen's
    // local scope here and fall back to T_DYNAMIC, never the snapshot.
    if (e->GetExpKind() == ExpKind::kPrefixExp) {
        const auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
        if (pe && pe->GetPrefixKind() == PrefixExpKind::kVar) {
            const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe->GetValue());
            if (var && var->GetVarKind() == VarKind::kSimple) {
                const auto &name = var->GetName();
                if (const auto native_type = GetNativeVarType(name, var.get()); native_type == T_INT || native_type == T_FLOAT) {
                    return native_type;
                }
                if (!BindsLocalValue(var.get()) && !(repeated_file_underscore_ && name == "_")) {
                    if (const auto git = ir().global_const_vars.find(name); git != ir().global_const_vars.end()) {
                        if (git->second == T_INT || git->second == T_FLOAT) {
                            return git->second;
                        }
                    }
                }
                return T_DYNAMIC;
            }
        }
    }
    // All other expressions: use the type pre-computed by TypeInferencer.
    if (const auto t = LookupNodeType(exp.get()); t != T_UNKNOWN) {
        return t;
    }
    return T_DYNAMIC;
}

// 尝试将表达式编译为高效的原生 C 数值运算表达式。若中途由于类型不匹配等抛出异常，则回滚半截输出并返回空字符串
std::string CGen::TryCompileNativeExpr(const SyntaxTreeInterfacePtr &exp) {
    CodegenSnapshot snap(*this);
    try {
        auto res = CompileNumericExp(exp);
        if (!res.empty()) {
            snap.Commit();
            return res;
        }
        return {};
    } catch (...) {
        return {};
    }
}

// 将比较运算符映射到对应的 C 操作符。
static const std::unordered_map<BinOpKind, std::string_view> kCmpOpMap = {{BinOpKind::kLess, "<"},       {BinOpKind::kLessEqual, "<="}, {BinOpKind::kMore, ">"},
                                                                          {BinOpKind::kMoreEqual, ">="}, {BinOpKind::kEqual, "=="},     {BinOpKind::kNotEqual, "!="}};

static std::string FormatNativeNumericComparison(const std::string &left, const std::string &right, InferredType left_type, InferredType right_type, BinOpKind op_kind) {
    const auto cmp_it = kCmpOpMap.find(op_kind);
    DEBUG_ASSERT(cmp_it != kCmpOpMap.end());
    if (left_type == right_type) {
        return std::format("({}) {} ({})", left, cmp_it->second, right);
    }

    const bool left_is_int = left_type == T_INT;
    const std::string &integer = left_is_int ? left : right;
    const std::string &floating = left_is_int ? right : left;
    if (op_kind == BinOpKind::kEqual || op_kind == BinOpKind::kNotEqual) {
        const auto eq = std::format("FlIntFloatEqual(({}), ({}))", integer, floating);
        return op_kind == BinOpKind::kEqual ? eq : std::format("!({})", eq);
    }

    // FlCompareIntDouble compares integer against floating.  Reverse the
    // relation when the source operands are float/int.  NaN makes every
    // ordered comparison false, including <= and >=.
    const auto relation =
            left_is_int ? std::format("FlCompareIntDouble(({}), ({})) {} 0", integer, floating, cmp_it->second) : std::format("0 {} FlCompareIntDouble(({}), ({}))", cmp_it->second, integer, floating);
    return std::format("(!isnan(({})) && ({}))", floating, relation);
}

std::string CGen::TryCompileNativeBoolExpr(const SyntaxTreeInterfacePtr &exp, bool require_pure) {
    // 只处理 Exp 节点。
    DEBUG_ASSERT(exp && exp->Type() == SyntaxTreeType::Exp);
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);

    // 透明地解包括括号表达式：(expr) → expr。
    if (e->GetExpKind() == ExpKind::kPrefixExp) {
        const auto pexp = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
        if (!pexp || pexp->GetPrefixKind() != PrefixExpKind::kExp) {
            return {};
        }
        return TryCompileNativeBoolExpr(pexp->GetValue(), require_pure);
    }

    // 处理 not 一元逻辑取反：将 not <bool_expr> 编译为 !(<bool_expr>)。
    if (e->GetExpKind() == ExpKind::kUnop) {
        if (const auto unop = std::dynamic_pointer_cast<SyntaxTreeUnop>(e->Op()); !unop || unop->GetOpKind() != UnOpKind::kNot) {
            return {};
        }
        const auto inner = TryCompileNativeBoolExpr(e->Right(), require_pure);
        if (inner.empty()) {
            return {};
        }
        return std::format("!({})", inner);
    }

    if (e->GetExpKind() != ExpKind::kBinop) {
        return {};
    }
    const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(e->Op());
    DEBUG_ASSERT(op);
    const auto op_kind = op->GetOpKind();

    // and/or 必须走 CompileBinop 的 if/else 短路。原生 &&/|| 在
    // TryCompileNativeSpecCallExpr 先把调用写成语句时会执行被短路的一侧。
    if (op_kind == BinOpKind::kAnd || op_kind == BinOpKind::kOr) {
        return {};
    }

    if (const auto op_it = kCmpOpMap.find(op_kind); op_it != kCmpOpMap.end()) {
        const auto left_type = e->Left() ? GetType(e->Left()) : T_DYNAMIC;
        const auto right_type = e->Right() ? GetType(e->Right()) : T_DYNAMIC;
        if ((left_type != T_INT && left_type != T_FLOAT) || (right_type != T_INT && right_type != T_FLOAT)) {
            return {};
        }
        // while 条件：含「语句 + 临时变量」形态的操作数（#t、函数调用、表索引、
        // 整数整除/取模/移位等）会被提升到 while 之外只求值一次，必须回退通用路径，
        // 由生成的 while(1) 每轮重新 CompileExp 整个条件。
        if (require_pure && (!IsPureNativeNumericExp(e->Left()) || !IsPureNativeNumericExp(e->Right()))) {
            return {};
        }
        CodegenSnapshot snap(*this);
        const auto left_native = TryCompileNativeExpr(e->Left());
        if (left_native.empty()) {
            return {};
        }
        const auto right_native = TryCompileNativeExpr(e->Right());
        if (right_native.empty()) {
            return {};
        }
        snap.Commit();
        return FormatNativeNumericComparison(left_native, right_native, left_type, right_type, op_kind);
    }
    return {};
}

bool CGen::IsPureNativeBoolExp(const SyntaxTreeInterfacePtr &exp) const {
    if (!exp || exp->Type() != SyntaxTreeType::Exp) {
        return false;
    }
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    if (!e) {
        return false;
    }
    if (e->GetExpKind() == ExpKind::kPrefixExp) {
        const auto pexp = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
        if (!pexp || pexp->GetPrefixKind() != PrefixExpKind::kExp) {
            return false;
        }
        return IsPureNativeBoolExp(pexp->GetValue());
    }
    if (e->GetExpKind() == ExpKind::kUnop) {
        const auto unop = std::dynamic_pointer_cast<SyntaxTreeUnop>(e->Op());
        if (!unop || unop->GetOpKind() != UnOpKind::kNot) {
            return false;
        }
        return IsPureNativeBoolExp(e->Right());
    }
    if (e->GetExpKind() != ExpKind::kBinop) {
        return false;
    }
    const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(e->Op());
    if (!op || !kCmpOpMap.contains(op->GetOpKind())) {
        return false;
    }
    const auto lt = e->Left() ? GetType(e->Left()) : T_DYNAMIC;
    const auto rt = e->Right() ? GetType(e->Right()) : T_DYNAMIC;
    if ((lt != T_INT && lt != T_FLOAT) || (rt != T_INT && rt != T_FLOAT)) {
        return false;
    }
    return IsPureNativeNumericExp(e->Left()) && IsPureNativeNumericExp(e->Right());
}

// 判定数值表达式能否编译为「不输出任何语句」的纯 C 表达式。
// 口径必须与 CompileNumericExp / CompileRawNativeArithBinop / CompileRawNativeUnop
// 中每一处向 Out() 写语句（FlLenInt / FlFloorDivInt / FlModInt / FlLShiftInt /
// FlToIntChecked / 特化函数调用 …）的分支保持一致：这里判纯的表达式，那边只能
// 返回一个随 C 变量读取自然重新求值的表达式子串，否则就是漏判。
bool CGen::IsPureNativeNumericExp(const SyntaxTreeInterfacePtr &exp) const {
    if (!exp || exp->Type() != SyntaxTreeType::Exp) {
        return false;
    }
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);

    // 数值常量（字面量、文件级只读常量折叠）→ C 字面量。
    TableKeyKind const_kind = TableKeyKind::kInt;
    std::string canonical;
    int64_t int_value = 0;
    double float_value = 0;
    if (ClassifyConstNumberExp(exp, const_kind, canonical, int_value, float_value)) {
        return true;
    }

    switch (e->GetExpKind()) {
        case ExpKind::kNumber:
            // 数值字面量；非数值的情形在比较分支类型检查处已被拒绝，走不到这里。
            return true;
        case ExpKind::kPrefixExp: {
            const auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
            if (!pe) return false;
            switch (pe->GetPrefixKind()) {
                case PrefixExpKind::kExp:
                    // 括号表达式：看内层。
                    return IsPureNativeNumericExp(pe->GetValue());
                case PrefixExpKind::kVar: {
                    const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe->GetValue());
                    // 简单 local / 参数 / 文件级常量读的是 C 变量，嵌在 while 条件里
                    // 每轮重新读，语义正确。表索引 t[i] / t.x 在 CompileNumericExp 中
                    // 不支持（会抛异常回退），统一判不纯。
                    return var && var->GetVarKind() == VarKind::kSimple;
                }
                case PrefixExpKind::kFunctionCall:
                    // TryCompileNativeSpecCallExpr：先输出调用语句再读临时变量。
                    return false;
            }
            return false;
        }
        case ExpKind::kBinop: {
            const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(e->Op());
            if (!op) return false;
            const auto op_kind = op->GetOpKind();
            // 数值路径下 and/or 会编译「丢弃左值副作用语句 / 三元」，且本身是短路语义，
            // 保守判不纯。
            if (op_kind == BinOpKind::kAnd || op_kind == BinOpKind::kOr) {
                return false;
            }
            const auto result_type = LookupNodeType(e.get());
            switch (op_kind) {
                // 只产生表达式（含 FL_INT_* 宏与强转），递归要求两侧纯。
                case BinOpKind::kPlus:
                case BinOpKind::kMinus:
                case BinOpKind::kStar:
                case BinOpKind::kSlash:
                case BinOpKind::kPow:
                    return IsPureNativeNumericExp(e->Left()) && IsPureNativeNumericExp(e->Right());
                // 浮点整除是 floor(a/b) 表达式；整数整除发 FlFloorDivInt 语句。
                case BinOpKind::kDoubleSlash:
                    return result_type != T_INT && IsPureNativeNumericExp(e->Left()) && IsPureNativeNumericExp(e->Right());
                // 整数/浮点取模都发 FlModInt / FlModFloat 语句。
                case BinOpKind::kMod:
                    return false;
                // 位运算：T_INT 操作数只有强转表达式；T_FLOAT 操作数发 FlToIntChecked
                // 语句。结果与操作数都为整型时才纯。
                case BinOpKind::kBitAnd:
                case BinOpKind::kXor:
                case BinOpKind::kBitOr: {
                    const auto lt = e->Left() ? GetType(e->Left()) : T_DYNAMIC;
                    const auto rt = e->Right() ? GetType(e->Right()) : T_DYNAMIC;
                    return lt == T_INT && rt == T_INT && IsPureNativeNumericExp(e->Left()) && IsPureNativeNumericExp(e->Right());
                }
                // 左/右移位固定发 FlLShiftInt / FlRShiftInt 语句。
                case BinOpKind::kLeftShift:
                case BinOpKind::kRightShift:
                    return false;
                default:
                    // 比较/连接等不出现在 CompileNumericExp 成功路径中。
                    return false;
            }
        }
        case ExpKind::kUnop: {
            const auto op = std::dynamic_pointer_cast<SyntaxTreeUnop>(e->Op());
            if (!op) return false;
            const auto op_kind = op->GetOpKind();
            switch (op_kind) {
                case UnOpKind::kMinus:
                    // FL_INT_SUB(0, x) / (-(x))，纯表达式。
                    return IsPureNativeNumericExp(e->Right());
                case UnOpKind::kBitNot: {
                    // 整型操作数是 ~(int64_t)x；浮点操作数先发 FlToIntChecked 语句。
                    const auto rt = e->Right() ? GetType(e->Right()) : T_DYNAMIC;
                    return rt == T_INT && IsPureNativeNumericExp(e->Right());
                }
                case UnOpKind::kNumberSign:
                    // #x：FlLenInt 语句 + 临时变量，while 条件陈旧问题的头号来源。
                    return false;
                default:
                    return false;
            }
        }
        default:
            return false;
    }
}

const SpecFuncContext *CGen::FindSpecFuncContext(const std::string &func_name, int bitmask) const {
    if (bitmask < 0) {
        return nullptr;
    }
    if (const auto it = ir().spec_func_context.find(func_name); it != ir().spec_func_context.end()) {
        if (static_cast<size_t>(bitmask) < it->second.size()) {
            return &it->second[static_cast<size_t>(bitmask)];
        }
    }
    return nullptr;
}

bool CGen::IsWidenedSpecParam(const SpecFuncContext *ctx, const std::string &lua_name, bool is_captured) {
    if (!ctx || is_captured) {
        return false;
    }
    const auto eit = ctx->entry_param_types.find(lua_name);
    const auto bit = ctx->param_types.find(lua_name);
    return eit != ctx->entry_param_types.end() && bit != ctx->param_types.end() && bit->second != eit->second;
}

void CGen::EmitSpecParamList(const std::vector<std::string> &lua_params, const std::vector<std::string> &c_params, const std::vector<int> &math_params, int bitmask,
                             const SpecFuncContext *spec_ctx, const SyntaxTreeInterface *parlist_ptr) {
    for (size_t i = 0; i < c_params.size(); ++i) {
        if (i > 0) {
            Out() << ", ";
        }
        if (const auto mp_it = std::ranges::find(math_params, static_cast<int>(i)); mp_it != math_params.end()) {
            const int mp_idx = static_cast<int>(mp_it - math_params.begin());
            const bool is_cap = (parlist_ptr != nullptr && i < lua_params.size()) && IsSlotCapturedInStmt(parlist_ptr, i, lua_params[i]);
            const bool widened = (i < lua_params.size()) && IsWidenedSpecParam(spec_ctx, lua_params[i], is_cap);
            Out() << MathParamCTypeName(MathParamKindOf(bitmask, mp_idx)) << " " << (widened ? ("__fl_param_" + c_params[i]) : c_params[i]);
        } else {
            Out() << "CVar " << c_params[i];
        }
    }
}

std::string CGen::BuildSpecCallArgs(const std::vector<std::string> &params, const std::vector<int> &math_params, int bitmask) {
    std::string args;
    for (size_t i = 0; i < params.size(); ++i) {
        if (i > 0) {
            args += ", ";
        }
        if (const auto mp_it = std::ranges::find(math_params, static_cast<int>(i)); mp_it != math_params.end()) {
            const int mp_idx = static_cast<int>(mp_it - math_params.begin());
            const auto kind = MathParamKindOf(bitmask, mp_idx);
            args += params[i] + (kind == kMathParamFloat ? ".data_.f" : ".data_.i");
        } else {
            args += params[i];
        }
    }
    return args;
}

// ===========================================================================
// 第二部分：语句编译
// ===========================================================================

void CGen::CompileStmtBlock(const SyntaxTreeInterfacePtr &block) {
    DEBUG_ASSERT(block->Type() == SyntaxTreeType::Block);
    const auto block_ptr = std::dynamic_pointer_cast<SyntaxTreeBlock>(block);
    label_c_stack_.emplace_back();
    auto &cur = label_c_stack_.back();
    for (const auto &stmts = block_ptr->Stmts(); auto &stmt: stmts) {
        if (!stmt || stmt->Type() != SyntaxTreeType::Label) continue;
        const auto label_stmt = std::dynamic_pointer_cast<SyntaxTreeLabel>(stmt);
        const auto &name = label_stmt->GetName();
        if (cur.contains(name)) {
            ThrowError("label '" + name + "' already defined", stmt);
        }
        cur[name] = "flua_L_" + name + "_" + std::to_string(++label_uniq_);
    }
    for (const auto &stmts = block_ptr->Stmts(); auto &stmt: stmts) {
        CompileStmt(stmt);
    }
    label_c_stack_.pop_back();
}

bool CGen::IsPackageHeaderStmt(const SyntaxTreeInterfacePtr &stmt) const {
    if (cur_package_name_.empty()) return false;
    std::string ignored;
    return ExtractPackageName(stmt, ignored);
}

void CGen::CompileStmt(const SyntaxTreeInterfacePtr &stmt) {
    if (IsPackageHeaderStmt(stmt)) {
        return;
    }
    const auto prev_stmt_node = cur_stmt_node_;
    cur_stmt_node_ = stmt.get();
    EmitLuaLine(stmt.get(), StmtCanThrow(stmt));
    switch (stmt->Type()) {
        case SyntaxTreeType::Return:
            CompileStmtReturn(stmt);
            break;
        case SyntaxTreeType::LocalVar:
            CompileStmtLocalVar(stmt);
            break;
        case SyntaxTreeType::Assign:
            CompileStmtAssign(stmt);
            break;
        case SyntaxTreeType::FunctionCall:
            CompileFunctioncall(stmt);
            break;
        case SyntaxTreeType::Block:
            Out() << GenTab() << "{\n";
            cur_tab_++;
            CompileStmtBlock(stmt);
            cur_tab_--;
            Out() << GenTab() << "}\n";
            break;
        case SyntaxTreeType::While:
            CompileStmtWhile(stmt);
            break;
        case SyntaxTreeType::Repeat:
            CompileStmtRepeat(stmt);
            break;
        case SyntaxTreeType::If:
            CompileStmtIf(stmt);
            break;
        case SyntaxTreeType::Break:
            CompileStmtBreak(stmt);
            break;
        case SyntaxTreeType::Continue:
            CompileStmtContinue(stmt);
            break;
        case SyntaxTreeType::ForLoop:
            CompileStmtForLoop(stmt);
            break;
        case SyntaxTreeType::ForIn:
            CompileStmtForIn(stmt);
            break;
        case SyntaxTreeType::LocalFunction:
            CompileStmtLocalFunction(stmt);
            break;
        case SyntaxTreeType::Empty:
            break;
        case SyntaxTreeType::Goto:
            CompileStmtGoto(stmt);
            break;
        case SyntaxTreeType::Label:
            CompileStmtLabel(stmt);
            break;
        default:
            ThrowError(std::format("not support stmt type: {}", SyntaxTreeTypeToString(stmt->Type())), stmt);
    }
    cur_stmt_node_ = prev_stmt_node;
}

void CGen::CompileStmtReturn(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::Return);
    const auto return_stmt = std::dynamic_pointer_cast<SyntaxTreeReturn>(stmt);

    auto explist = return_stmt->Explist();
    if (!explist) {
        // 默认返回 nil
        explist = std::make_shared<SyntaxTreeExplist>(return_stmt->Loc());
        const auto exp = std::make_shared<SyntaxTreeExp>(return_stmt->Loc());
        exp->SetExpKind(ExpKind::kNil);
        std::dynamic_pointer_cast<SyntaxTreeExplist>(explist)->AddExp(exp);
    }

    const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist);
    DEBUG_ASSERT(!explist_ptr->Exps().empty());

    if (explist_ptr->Exps().size() == 1) {
        const auto exp = explist_ptr->Exps()[0];
        // 若当前处于原生返回类型的特化函数中，直接将返回表达式编译为原生数值并返回，
        // 跳过 CompileExp 的装箱步骤，消除一次 CVar 封箱拆箱开销。
        if (cur_spec_ctx_) {
            if (const auto spec_ret = GetSpecReturnType(cur_spec_ctx_->func_name, cur_spec_ctx_->bitmask); spec_ret == T_INT || spec_ret == T_FLOAT) {
                const auto native_ret = CompileNumericExp(exp);
                EmitFramedReturn(native_ret, spec_ret == T_INT ? "int64_t" : "double");
                return;
            }
        }
        // 始终通过 CompileExp 编译返回表达式。
        const std::string ret = CompileExp(exp, true);
        EmitFramedReturn(ret, "CVar");
    } else {
        const auto &exps = explist_ptr->Exps();
        bool last_is_func = ar().function_call_exps.contains(exps.back().get());
        bool last_is_vararg = IsVarargExp(exps.back());
        std::string last_callee = last_is_func ? ar().callee_names.at(exps.back().get()) : "";
        bool is_last_single_return_local = !last_callee.empty() && ar().function_max_returns.contains(last_callee) && ar().function_max_returns.at(last_callee) == 1;

        if ((last_is_func && !is_last_single_return_local) || last_is_vararg) {
            std::vector<std::string> prefix_args;
            for (size_t i = 0; i < exps.size() - 1; ++i) {
                prefix_args.push_back(CompileExp(exps[i], false));
            }
            std::string last_arg = CompileExp(exps.back(), true);
            std::string prefix_arr_name = std::format("flua_ret_prefix_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << prefix_arr_name << "[" << prefix_args.size() << "];\n";
            for (size_t i = 0; i < prefix_args.size(); ++i) {
                Out() << GenTab() << prefix_arr_name << "[" << i << "] = " << prefix_args[i] << ";\n";
            }
            EmitFramedReturn(std::format("FlCombineMulti(_S, {}, {}, {})", prefix_args.size(), prefix_arr_name, last_arg), "CVar");
        } else {
            std::string call = std::format("FlMakeMultiFromArray(_S, {0}, (const CVar[{0}]){{", exps.size());
            for (size_t i = 0; i < exps.size(); ++i) {
                if (i > 0) call += ", ";
                call += CompileExp(exps[i], false);
            }
            call += "})";
            EmitFramedReturn(call, "CVar");
        }
    }
}

void CGen::CompileStmtLocalVar(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::LocalVar);
    const auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
    const auto namelist = local_var->Namelist();

    DEBUG_ASSERT(namelist);
    DEBUG_ASSERT(namelist->Type() == SyntaxTreeType::NameList);
    const auto namelist_ptr = std::dynamic_pointer_cast<SyntaxTreeNamelist>(namelist);
    const auto &names = namelist_ptr->Names();

    static const std::vector<SyntaxTreeInterfacePtr> empty_exps;
    const auto explist = local_var->Explist();
    const auto &exps = explist ? std::dynamic_pointer_cast<SyntaxTreeExplist>(explist)->Exps() : empty_exps;

    bool last_is_func = !exps.empty() && ar().function_call_exps.contains(exps.back().get());
    bool last_is_vararg = !exps.empty() && IsVarargExp(exps.back());
    std::string callee = last_is_func ? ar().callee_names.at(exps.back().get()) : "";
    bool is_single_return_local = !callee.empty() && ar().function_max_returns.contains(callee) && ar().function_max_returns.at(callee) == 1;

    if (names.size() > exps.size() && ((last_is_func && !is_single_return_local) || last_is_vararg)) {
        // Compile prior expressions first (M - 1 expressions)
        for (size_t i = 0; i < exps.size() - 1; ++i) {
            const auto &name = names[i];
            const auto cname = DefSlotCIdent(stmt.get(), i, name);
            if (ar().global_const_names.contains(name) && name != "_") {
                ThrowError("local variable conflicts with global constant: " + name, stmt);
            }
            if (IsSlotCapturedInStmt(stmt.get(), i, name)) {
                const std::string init = CompileExp(exps[i]);
                EmitCapturedBoxDecl(cname, init);
                continue;
            }
            // All prior expressions map one-to-one to variables
            const auto type = LookupNodeType(exps[i].get());
            if (type == T_INT || type == T_FLOAT) {
                const auto native_expr = CompileNumericExp(exps[i]);
                const std::string type_str = (type == T_INT) ? "int64_t" : "double";
                Out() << GenTab() << type_str << " " << cname << " = " << native_expr << ";\n";
            } else {
                const std::string init = CompileExp(exps[i]);
                Out() << GenTab() << "CVar " << cname << " = " << init << ";\n";
            }
        }

        // Compile the last function call and store in a temporary variable
        const std::string call_expr = CompileExp(exps.back(), true);
        const auto tmp_res = std::format("flua_call_res_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << tmp_res << ";\n";
        Out() << GenTab() << tmp_res << " = " << call_expr << ";\n";

        // Assign unboxed values to remaining variables
        for (size_t i = exps.size() - 1; i < names.size(); ++i) {
            const auto &name = names[i];
            const auto cname = DefSlotCIdent(stmt.get(), i, name);
            if (ar().global_const_names.contains(name) && name != "_") {
                ThrowError("local variable conflicts with global constant: " + name, stmt);
            }
            if (IsSlotCapturedInStmt(stmt.get(), i, name)) {
                EmitCapturedBoxDecl(cname, std::format("FlUnboxMulti({}, {})", tmp_res, i - (exps.size() - 1)));
            } else {
                Out() << GenTab() << "CVar " << cname << " = FlUnboxMulti(" << tmp_res << ", " << (i - (exps.size() - 1)) << ");\n";
            }
        }
    } else {
        // Standard one-to-one compilation path (or fallback path where extra variables get nil)
        for (size_t i = 0; i < names.size(); ++i) {
            const auto &name = names[i];
            const auto cname = DefSlotCIdent(stmt.get(), i, name);

            if (ar().global_const_names.contains(name) && name != "_") {
                ThrowError("local variable conflicts with global constant: " + name, stmt);
            }

            if (IsSlotCapturedInStmt(stmt.get(), i, name)) {
                const std::string init = (i < exps.size()) ? CompileExp(exps[i]) : "kNil";
                EmitCapturedBoxDecl(cname, init);
                continue;
            }

            const auto type = (i < exps.size()) ? LookupNodeType(exps[i].get()) : T_DYNAMIC;
            if (type == T_INT || type == T_FLOAT) {
                const auto native_expr = CompileNumericExp(exps[i]);
                const std::string type_str = (type == T_INT) ? "int64_t" : "double";
                Out() << GenTab() << type_str << " " << cname << " = " << native_expr << ";\n";
            } else if (i < exps.size()) {
                const auto init_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(exps[i]);
                bool is_degraded_expression = false;
                if (init_exp && LookupNodeType(exps[i].get()) == T_DYNAMIC) {
                    if (const auto kind = init_exp->GetExpKind(); kind == ExpKind::kNumber) {
                        is_degraded_expression = true;
                    } else if (kind == ExpKind::kBinop && init_exp->Left() && init_exp->Right()) {
                        const auto lt = LookupNodeType(init_exp->Left().get());
                        const auto rt = LookupNodeType(init_exp->Right().get());
                        is_degraded_expression = IsNumericInferredType(lt) && IsNumericInferredType(rt);
                    } else if (kind == ExpKind::kUnop && init_exp->Right()) {
                        const auto ot = LookupNodeType(init_exp->Right().get());
                        is_degraded_expression = IsNumericInferredType(ot);
                    }
                }
                if (!is_degraded_expression) {
                    DEBUG_ASSERT(GetType(exps[i]) != T_INT && GetType(exps[i]) != T_FLOAT);
                }
                const std::string init = CompileExp(exps[i]);
                Out() << GenTab() << "CVar " << cname << " = " << init << ";\n";
            } else {
                Out() << GenTab() << "CVar " << cname << " = kNil;\n";
            }
        }

        // Compile extra expressions for side effects (when exps.size() > names.size())
        // In Lua, all expressions are evaluated even if their results are not assigned.
        for (size_t i = names.size(); i < exps.size(); ++i) {
            const std::string init = CompileExp(exps[i]);
            Out() << GenTab() << init << ";\n";
        }
    }
}

void CGen::CompileStmtAssign(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::Assign);
    const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(stmt);

    const auto varlist = assign->Varlist();
    DEBUG_ASSERT(varlist->Type() == SyntaxTreeType::VarList);
    const auto varlist_ptr = std::dynamic_pointer_cast<SyntaxTreeVarlist>(varlist);
    const auto &vars = varlist_ptr->Vars();

    const auto explist = assign->Explist();
    DEBUG_ASSERT(explist && explist->Type() == SyntaxTreeType::ExpList);
    const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist);
    const auto &exps = explist_ptr->Exps();

    // PreprocessSplitAssign 保证此时恰好有 1 个变量和 1 个表达式
    DEBUG_ASSERT(vars.size() == 1);
    DEBUG_ASSERT(exps.size() == 1);

    DEBUG_ASSERT(vars[0]->Type() == SyntaxTreeType::Var);
    const auto v_ptr = std::dynamic_pointer_cast<SyntaxTreeVar>(vars[0]);

    // PreprocessTableAssign 将方括号/点号赋值重写为 FAKELUA_SET_TABLE 调用，
    // 所以只有简单变量赋值能到达此处。
    DEBUG_ASSERT(v_ptr->GetVarKind() == VarKind::kSimple);
    if (const auto &name = v_ptr->GetName(); IsTypedNativeVar(name, v_ptr.get())) {
        // 被赋值变量是原生类型（int64_t / double）变量：
        const auto cname = VarCIdent(v_ptr.get());
        const auto var_type = GetNativeVarType(name, v_ptr.get());
        if (const auto native_rhs = TryCompileNativeExpr(exps[0]); !native_rhs.empty()) {
            // RHS 可以直接编译为原生数值表达式——无需临时 CVar。
            // 若 RHS 类型与目标变量类型不同（如 double → int64_t），插入显式强制转换。
            if (const auto rhs_type = GetType(exps[0]); rhs_type == T_FLOAT && var_type == T_INT) {
                Out() << GenTab() << cname << " = (int64_t)(" << native_rhs << ");\n";
            } else if (rhs_type == T_INT && var_type == T_FLOAT) {
                Out() << GenTab() << cname << " = (double)(" << native_rhs << ");\n";
            } else {
                Out() << GenTab() << cname << " = " << native_rhs << ";\n";
            }
        } else {
            // RHS 无法编译为原生数值（如调用返回 CVar 的函数）：
            //   (1) 将 RHS 编译为 CVar 临时变量；
            //   (2) 运行时检查 CVar 类型，拆包为原生类型赋值；非数值则抛出运行时错误。
            const std::string rhs = CompileExp(exps[0]);
            const auto tmp = std::format("flua_assign_tmp_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << tmp << ";\n";
            Out() << GenTab() << tmp << " = " << rhs << ";\n";
            if (var_type == T_FLOAT) {
                // 运行时检查：CVar 必须是数值类型，否则报错。
                Out() << GenTab() << "if (__builtin_expect(!!(" << tmp << ".type_ == VAR_FLOAT), 1)) {\n";
                cur_tab_++;
                Out() << GenTab() << cname << " = " << tmp << ".data_.f;\n";
                cur_tab_--;
                Out() << GenTab() << "} else if (" << tmp << ".type_ == VAR_INT) {\n";
                cur_tab_++;
                Out() << GenTab() << cname << " = (double)" << tmp << ".data_.i;\n";
                cur_tab_--;
                Out() << GenTab() << "} else {\n";
                cur_tab_++;
                Out() << GenTab() << "FlRaise(_S, \"attempt to assign non-numeric value to typed float variable\");\n";
                cur_tab_--;
                Out() << GenTab() << "}\n";
            } else {
                // 运行时检查：CVar 必须是数值类型，否则报错。
                Out() << GenTab() << "if (__builtin_expect(!!(" << tmp << ".type_ == VAR_INT), 1)) {\n";
                cur_tab_++;
                Out() << GenTab() << cname << " = " << tmp << ".data_.i;\n";
                cur_tab_--;
                Out() << GenTab() << "} else if (" << tmp << ".type_ == VAR_FLOAT) {\n";
                cur_tab_++;
                Out() << GenTab() << cname << " = (int64_t)" << tmp << ".data_.f;\n";
                cur_tab_--;
                Out() << GenTab() << "} else {\n";
                cur_tab_++;
                Out() << GenTab() << "FlRaise(_S, \"attempt to assign non-numeric value to typed int variable\", &fl_spec_hint);\n";
                cur_tab_--;
                Out() << GenTab() << "}\n";
            }
        }
    } else {
        const std::string rhs = CompileExp(exps[0]);
        if (const auto dit = var_to_def_map_.find(v_ptr.get()); dit != var_to_def_map_.end() && dit->second->is_captured) {
            if (const auto box_ptr = CompileUpvaluePointer(dit->second); box_ptr != "0") {
                Out() << GenTab() << "FlStoreUpvalueBox(_S, " << box_ptr << ", " << rhs << ");\n";
                return;
            }
        }
        Out() << GenTab() << CompileVar(v_ptr) << " = " << rhs << ";\n";
        // CONST_FLAG 由 init 内 SET_TABLE 创建时打上，不在赋值处注入
    }
}

std::string CGen::CompileCondBoolExpr(const SyntaxTreeInterfacePtr &exp, const std::string &tmp_prefix) {
    if (auto native_cond = TryCompileNativeBoolExpr(exp); !native_cond.empty()) {
        return native_cond;
    }

    auto cur_exp = exp;
    while (cur_exp && cur_exp->Type() == SyntaxTreeType::Exp) {
        const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(cur_exp);
        if (e && e->GetExpKind() == ExpKind::kPrefixExp) {
            const auto pexp = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
            if (pexp && pexp->GetPrefixKind() == PrefixExpKind::kExp) {
                cur_exp = pexp->GetValue();
                continue;
            }
        }
        break;
    }

    if (cur_exp && cur_exp->Type() == SyntaxTreeType::Exp) {
        const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(cur_exp);
        if (e && e->GetExpKind() == ExpKind::kUnop) {
            if (const auto unop = std::dynamic_pointer_cast<SyntaxTreeUnop>(e->Op()); unop && unop->GetOpKind() == UnOpKind::kNot) {
                return std::format("!({})", CompileCondBoolExpr(e->Right(), tmp_prefix));
            }
        }
        if (e && e->GetExpKind() == ExpKind::kBinop) {
            const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(e->Op());
            if (op) {
                const auto op_kind = op->GetOpKind();
                static const std::unordered_map<BinOpKind, std::string> kCmpFunctions = {
                        {BinOpKind::kLess, "FlCmpLt"},      {BinOpKind::kLessEqual, "FlCmpLe"}, {BinOpKind::kMore, "FlCmpGt"},
                        {BinOpKind::kMoreEqual, "FlCmpGe"}, {BinOpKind::kEqual, "FlCmpEq"},     {BinOpKind::kNotEqual, "FlCmpNe"},
                };
                if (auto it = kCmpFunctions.find(op_kind); it != kCmpFunctions.end()) {
                    const auto left_expr = CompileExp(e->Left());
                    const auto right_expr = CompileExp(e->Right());
                    const bool needs_hint = (op_kind != BinOpKind::kEqual && op_kind != BinOpKind::kNotEqual);
                    return needs_hint ? std::format("{}({}, {}, &fl_spec_hint)", it->second, left_expr, right_expr) : std::format("{}({}, {})", it->second, left_expr, right_expr);
                }
            }
        }
    }

    const auto cond = CompileExp(exp);
    return std::format("FlIsTrue({})", cond);
}

void CGen::CompileStmtWhile(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::While);
    const auto while_stmt = std::dynamic_pointer_cast<SyntaxTreeWhile>(stmt);

    // while 循环会消耗自己的 continue，进入前屏蔽外层 repeat 的深度，
    // 否则内层 continue 会错误地跳到外层 repeat 的 until 标签。
    int saved_repeat_depth = repeat_depth_;
    repeat_depth_ = 0;
    auto saved_for_cont = for_cont_stack_;
    for_cont_stack_.clear();

    // require_pure：原生 while 条件是生成代码里的一个 C 表达式，每轮只重新读取 C
    // 变量；条件编译过程中输出的语句位于 while 之外、只执行一次。因此只接受纯表达式
    // 操作数，#t / 函数调用 / 表索引 / 整数整除取模等一律走下方每轮重新求值的通用路径。
    if (const auto native_cond = TryCompileNativeBoolExpr(while_stmt->Exp(), true); !native_cond.empty()) {
        Out() << GenTab() << "while (" << native_cond << ") {\n";
        cur_tab_++;
        CompileStmtBlock(while_stmt->Block());
        cur_tab_--;
        Out() << GenTab() << "}\n";
        repeat_depth_ = saved_repeat_depth;
        for_cont_stack_ = std::move(saved_for_cont);
        return;
    }

    Out() << GenTab() << "while (1) {\n";
    cur_tab_++;
    const auto cond_bool = CompileCondBoolExpr(while_stmt->Exp(), "flua_wbt");
    Out() << GenTab() << std::format("if (!({})) break;\n", cond_bool);
    CompileStmtBlock(while_stmt->Block());
    cur_tab_--;
    Out() << GenTab() << "}\n";

    repeat_depth_ = saved_repeat_depth;
    for_cont_stack_ = std::move(saved_for_cont);
}

void CGen::CompileStmtRepeat(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::Repeat);
    const auto repeat_stmt = std::dynamic_pointer_cast<SyntaxTreeRepeat>(stmt);

    ++repeat_depth_;
    int my_label = ++repeat_label_counter_;
    repeat_label_stack_.push_back(my_label);
    Out() << GenTab() << "do {\n";
    // Lua 语义：until 条件可访问块内声明的 local 变量 —— 先编译块，再编译条件。
    cur_tab_++;

    CompileStmtBlock(repeat_stmt->Block());
    // until 条件检查处：continue 会跳转到此 label，而非跳过 until 条件
    Out() << "flua_until_" << my_label << ": ;\n";
    const auto cond_bool = CompileCondBoolExpr(repeat_stmt->Exp(), "flua_rbt");
    Out() << GenTab() << std::format("if ({}) break;\n", cond_bool);

    cur_tab_--;
    Out() << GenTab() << "} while (1);\n";
    repeat_depth_--;
    repeat_label_stack_.pop_back();
}

void CGen::CompileStmtIf(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::If);
    const auto if_stmt = std::dynamic_pointer_cast<SyntaxTreeIf>(stmt);

    // 流敏感 spec 类型已由 TypeInferencer 的前向分析标注到 ir.var_spec_annotations，
    // 各分支直接顺序编译即可，不再需要快照 / 汇合。

    const auto cond_bool = CompileCondBoolExpr(if_stmt->Exp(), "flua_ibt");
    Out() << GenTab() << std::format("if ({}) {{\n", cond_bool);
    cur_tab_++;
    CompileStmtBlock(if_stmt->Block());
    cur_tab_--;
    Out() << GenTab() << "}";

    int elseif_depth = 0;
    if (const auto elseifs_node = if_stmt->ElseIfs()) {
        const auto elseif_list = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(elseifs_node);
        for (size_t i = 0; i < elseif_list->ElseifSize(); ++i) {
            Out() << " else {\n";
            cur_tab_++;
            elseif_depth++;

            const auto econd_bool = CompileCondBoolExpr(elseif_list->ElseifExp(i), "flua_ibt");
            Out() << GenTab() << std::format("if ({}) {{\n", econd_bool);
            cur_tab_++;
            CompileStmtBlock(elseif_list->ElseifBlock(i));
            cur_tab_--;
            Out() << GenTab() << "}";
        }
    }

    if (const auto else_block = if_stmt->ElseBlock()) {
        Out() << " else {\n";
        cur_tab_++;
        CompileStmtBlock(else_block);
        cur_tab_--;
        Out() << GenTab() << "}";
    }

    for (int i = 0; i < elseif_depth; ++i) {
        Out() << "\n";
        cur_tab_--;
        Out() << GenTab() << "}";
    }

    Out() << "\n";
}

void CGen::CompileStmtBreak(const SyntaxTreeInterfacePtr &stmt) {
    Out() << GenTab() << "break;\n";
}

void CGen::CompileStmtContinue(const SyntaxTreeInterfacePtr &stmt) {
    if (repeat_depth_ > 0 && !repeat_label_stack_.empty()) {
        // 在 repeat-until 循环内，continue 应跳转到 until 条件检查处，而非 C 的 continue（会跳过 until 条件）
        Out() << GenTab() << "goto flua_until_" << repeat_label_stack_.back() << ";\n";
    } else if (!for_cont_stack_.empty()) {
        // 动态 numeric for 用 while(1) + 后置步进；C continue 会跳过步进导致死循环。
        Out() << GenTab() << "goto flua_for_cont_" << for_cont_stack_.back() << ";\n";
    } else {
        Out() << GenTab() << "continue;\n";
    }
}

void CGen::CompileStmtGoto(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::Goto);
    const auto goto_stmt = std::dynamic_pointer_cast<SyntaxTreeGoto>(stmt);
    const auto &label = goto_stmt->GetLabel();
    for (int i = static_cast<int>(label_c_stack_.size()) - 1; i >= 0; --i) {
        const auto it = label_c_stack_[static_cast<size_t>(i)].find(label);
        if (it != label_c_stack_[static_cast<size_t>(i)].end()) {
            Out() << GenTab() << "goto " << it->second << ";\n";
            return;
        }
    }
    ThrowError("no visible label '" + label + "' for <goto>", stmt);
}

void CGen::CompileStmtLabel(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::Label);
    const auto label_stmt = std::dynamic_pointer_cast<SyntaxTreeLabel>(stmt);
    const auto &name = label_stmt->GetName();
    if (label_c_stack_.empty()) {
        ThrowError("label '" + name + "' outside a block", stmt);
    }
    const auto it = label_c_stack_.back().find(name);
    if (it == label_c_stack_.back().end()) {
        ThrowError("label '" + name + "' is not visible in this block", stmt);
    }
    Out() << it->second << ": ;\n";
}

void CGen::CompileStmtForLoop(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::ForLoop);
    const auto for_stmt = std::dynamic_pointer_cast<SyntaxTreeForLoop>(stmt);

    // for 循环会消耗自己的 continue，进入前屏蔽外层 repeat 的深度，
    // 否则内层 continue 会错误地跳到外层 repeat 的 until 标签。
    int saved_repeat_depth = repeat_depth_;
    repeat_depth_ = 0;

    const bool begin_int = for_stmt->ExpBegin() && LookupNodeType(for_stmt->ExpBegin().get()) == T_INT;
    const bool step_int = !for_stmt->ExpStep() || LookupNodeType(for_stmt->ExpStep().get()) == T_INT;
    const auto end_type = for_stmt->ExpEnd() ? LookupNodeType(for_stmt->ExpEnd().get()) : T_DYNAMIC;
    const bool typed_int_for = begin_int && step_int && (end_type == T_INT || end_type == T_FLOAT);
    if (typed_int_for) {
        auto saved_for_cont = for_cont_stack_;
        for_cont_stack_.clear();
        CompileTypedNumericForLoop(for_stmt, T_INT);
        for_cont_stack_ = std::move(saved_for_cont);
        repeat_depth_ = saved_repeat_depth;
        return;
    }

    // T_FLOAT 快路径：所有边界为数值（T_INT 或 T_FLOAT）但并非全为 T_INT。
    const bool step_is_numeric = !for_stmt->ExpStep() || LookupNodeType(for_stmt->ExpStep().get()) == T_INT || LookupNodeType(for_stmt->ExpStep().get()) == T_FLOAT;
    const bool typed_float_for = !typed_int_for && for_stmt->ExpBegin() && for_stmt->ExpEnd() &&
                                 (LookupNodeType(for_stmt->ExpBegin().get()) == T_INT || LookupNodeType(for_stmt->ExpBegin().get()) == T_FLOAT) &&
                                 (LookupNodeType(for_stmt->ExpEnd().get()) == T_INT || LookupNodeType(for_stmt->ExpEnd().get()) == T_FLOAT) && step_is_numeric;
    if (typed_float_for) {
        auto saved_for_cont = for_cont_stack_;
        for_cont_stack_.clear();
        CompileTypedNumericForLoop(for_stmt, T_FLOAT);
        for_cont_stack_ = std::move(saved_for_cont);
        repeat_depth_ = saved_repeat_depth;
        return;
    }

    CompileDynamicForLoop(for_stmt);

    repeat_depth_ = saved_repeat_depth;
}

void CGen::CompileTypedNumericForLoop(const std::shared_ptr<SyntaxTreeForLoop> &for_stmt, InferredType loop_type) {
    const auto ctrl_var = std::format("flua_for_ctrl_{}", tmp_var_counter_++);
    const auto end_var = std::format("flua_for_end_{}", tmp_var_counter_++);
    const auto step_var = std::format("flua_for_step_{}", tmp_var_counter_++);

    const std::string type_str = (loop_type == T_INT) ? "int64_t" : "double";
    const std::string zero_str = (loop_type == T_INT) ? "0" : "0.0";
    const std::string step_default = (loop_type == T_INT) ? "1" : "1.0";
    const std::string cast_prefix = (loop_type == T_INT) ? "" : "(double)";

    bool is_constant_step = false;
    double step_double_val = 1.0;
    int64_t step_int_val = 1;
    if (!for_stmt->ExpStep()) {
        is_constant_step = true;
        step_double_val = 1.0;
        step_int_val = 1;
    } else {
        TableKeyKind step_kind = TableKeyKind::kInt;
        std::string step_canonical;
        int64_t step_ival = 0;
        double step_fval = 0;
        if (ClassifyConstNumberExp(for_stmt->ExpStep(), step_kind, step_canonical, step_ival, step_fval)) {
            is_constant_step = true;
            if (loop_type == T_INT) {
                step_int_val = (step_kind == TableKeyKind::kInt) ? step_ival : static_cast<int64_t>(step_fval);
                if (step_int_val == 0) {
                    ThrowError("'for' step is zero", for_stmt->ExpStep());
                }
            } else {
                step_double_val = (step_kind == TableKeyKind::kInt) ? static_cast<double>(step_ival) : step_fval;
                if (step_double_val == 0.0) {
                    ThrowError("'for' step is zero", for_stmt->ExpStep());
                }
            }
        }
    }

    const auto stop_var = std::format("flua_for_stop_{}", tmp_var_counter_++);
    const auto skip_var = std::format("flua_for_skip_{}", tmp_var_counter_++);
    const bool float_end_to_int = loop_type == T_INT && for_stmt->ExpEnd() && LookupNodeType(for_stmt->ExpEnd().get()) == T_FLOAT;

    func_temp_decls_ << "    " << type_str << " " << ctrl_var << ";\n";
    func_temp_decls_ << "    " << type_str << " " << end_var << ";\n";
    if (!is_constant_step) {
        func_temp_decls_ << "    " << type_str << " " << step_var << ";\n";
    }
    if (loop_type == T_INT) {
        func_temp_decls_ << "    int " << stop_var << ";\n";
    }
    if (float_end_to_int) {
        func_temp_decls_ << "    int " << skip_var << ";\n";
    }
    const auto started_var = std::format("flua_for_started_{}", tmp_var_counter_++);
    if (loop_type == T_FLOAT) {
        func_temp_decls_ << "    int " << started_var << ";\n";
    }

    const auto native_begin = CompileNumericExp(for_stmt->ExpBegin());
    Out() << GenTab() << ctrl_var << " = " << cast_prefix << "(" << native_begin << ");\n";
    const auto native_end = CompileNumericExp(for_stmt->ExpEnd());
    if (float_end_to_int) {
        const std::string step_expr = is_constant_step ? FormatCInt64Literal(step_int_val) : step_var;
        if (!is_constant_step) {
            const auto native_step = CompileNumericExp(for_stmt->ExpStep());
            Out() << GenTab() << step_var << " = " << native_step << ";\n";
            Out() << GenTab() << "if (__builtin_expect(!!(" << step_var << " == 0), 0)) { FlRaise(_S, \"'for' step is zero\", &fl_spec_hint); }\n";
        }
        Out() << GenTab() << skip_var << " = FlForLimitToInt(" << native_end << ", " << step_expr << ", &" << end_var << ");\n";
        Out() << GenTab() << "if (!" << skip_var << ") {\n";
        cur_tab_++;
    } else {
        Out() << GenTab() << end_var << " = " << cast_prefix << "(" << native_end << ");\n";
    }

    auto emit_float_for = [&](const std::string &prep, const std::string &incr_and_next) {
        Out() << GenTab() << started_var << " = 0;\n";
        // Lua 5.4 浮点 for：FORPREP 用严格 < 决定整段跳过（NaN 不跳过），
        // FORLOOP 在步进后再用 <=。C continue 走 for 的 incr 子句，所以把
        // 步进塞进后续条件，首轮靠 !started 进入。
        Out() << GenTab() << "for (; " << prep << " && (!" << started_var << " || (" << incr_and_next << ")); " << started_var << " = 1) {\n";
    };

    if (is_constant_step) {
        if (loop_type == T_INT) {
            Out() << GenTab() << stop_var << " = 0;\n";
            if (step_int_val > 0) {
                Out() << GenTab() << "for (; " << ctrl_var << " <= " << end_var << " && !" << stop_var << "; " << ctrl_var << " >= FL_INT64_MAX - " << FormatCInt64Literal(step_int_val - 1) << " ? ("
                      << stop_var << " = 1) : (" << ctrl_var << " += " << FormatCInt64Literal(step_int_val) << ")) {\n";
            } else {
                Out() << GenTab() << "for (; " << ctrl_var << " >= " << end_var << " && !" << stop_var << "; " << ctrl_var << " <= (-9223372036854775807LL - 1LL) - ("
                      << FormatCInt64Literal(step_int_val + 1) << ") ? (" << stop_var << " = 1) : (" << ctrl_var << " += " << FormatCInt64Literal(step_int_val) << ")) {\n";
            }
        } else if (step_double_val > 0.0) {
            const std::string incr = (step_double_val == 1.0) ? (ctrl_var + "++") : (ctrl_var + " += " + FormatCDoubleLiteral(step_double_val));
            emit_float_for("!(" + end_var + " < " + ctrl_var + ")", incr + ", " + ctrl_var + " <= " + end_var);
        } else {
            const std::string incr = (step_double_val == -1.0) ? (ctrl_var + "--") : (ctrl_var + " += " + FormatCDoubleLiteral(step_double_val));
            emit_float_for("!(" + ctrl_var + " < " + end_var + ")", incr + ", " + end_var + " <= " + ctrl_var);
        }
    } else if (!float_end_to_int) {
        const auto native_step = CompileNumericExp(for_stmt->ExpStep());
        Out() << GenTab() << step_var << " = " << cast_prefix << "(" << native_step << ");\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << step_var << " == " << zero_str << "), 0)) { FlRaise(_S, \"'for' step is zero\", &fl_spec_hint); }\n";
        if (loop_type == T_INT) {
            Out() << GenTab() << stop_var << " = 0;\n";
            Out() << GenTab() << "for (; ((" << step_var << " > 0) ? (" << ctrl_var << " <= " << end_var << ") : (" << ctrl_var << " >= " << end_var << ")) && !" << stop_var << "; " << stop_var
                  << " = !FlForIntAdvance(&" << ctrl_var << ", " << step_var << ")) {\n";
        } else {
            emit_float_for("!((" + step_var + " > " + zero_str + ") ? (" + end_var + " < " + ctrl_var + ") : (" + ctrl_var + " < " + end_var + "))",
                           ctrl_var + " += " + step_var + ", (" + step_var + " > " + zero_str + ") ? (" + ctrl_var + " <= " + end_var + ") : (" + end_var + " <= " + ctrl_var + ")");
        }
    } else {
        Out() << GenTab() << stop_var << " = 0;\n";
        Out() << GenTab() << "for (; ((" << step_var << " > 0) ? (" << ctrl_var << " <= " << end_var << ") : (" << ctrl_var << " >= " << end_var << ")) && !" << stop_var << "; " << stop_var
              << " = !FlForIntAdvance(&" << ctrl_var << ", " << step_var << ")) {\n";
    }
    cur_tab_++;
    const auto loop_cname = DefSlotCIdent(for_stmt.get(), 0, for_stmt->Name());
    if (IsSlotCapturedInStmt(for_stmt.get(), 0, for_stmt->Name())) {
        EmitCapturedBoxDecl(loop_cname, BoxNativeValue(ctrl_var, loop_type));
    } else {
        const auto inferred = LookupNodeType(for_stmt.get());
        // 循环变量被赋成非数值时快照是 T_DYNAMIC，必须发 CVar。
        // end 是 float 的整数 for：快照可能是 T_FLOAT，仍发 int64_t，避免 `double + CVar`。
        const bool use_native = (inferred == loop_type) || (loop_type == T_INT && inferred == T_FLOAT);
        if (use_native) {
            Out() << GenTab() << type_str << " " << loop_cname << " = " << ctrl_var << ";\n";
        } else {
            Out() << GenTab() << "CVar " << loop_cname << " = " << BoxNativeValue(ctrl_var, loop_type) << ";\n";
        }
    }
    // 用内层作用域包裹循环体，避免 local 同名变量与循环变量在同一 C 作用域中重复声明。
    Out() << GenTab() << "{\n";
    cur_tab_++;
    CompileStmtBlock(for_stmt->Block());
    cur_tab_--;
    Out() << GenTab() << "}\n";
    cur_tab_--;
    Out() << GenTab() << "}\n";
    if (float_end_to_int) {
        cur_tab_--;
        Out() << GenTab() << "}\n";
    }
}

void CGen::CompileDynamicForLoop(const std::shared_ptr<SyntaxTreeForLoop> &for_stmt) {
    const auto ctrl_var = std::format("flua_for_ctrl_{}", tmp_var_counter_++);
    const auto end_var = std::format("flua_for_end_{}", tmp_var_counter_++);
    const auto step_var = std::format("flua_for_step_{}", tmp_var_counter_++);
    const auto step_pos_var = std::format("flua_for_step_pos_{}", tmp_var_counter_++);
    const auto cmp_var = std::format("flua_for_cmp_{}", tmp_var_counter_++);
    const auto skip_var = std::format("flua_for_skip_{}", tmp_var_counter_++);
    const auto is_int_var = std::format("flua_for_is_int_{}", tmp_var_counter_++);
    const auto lim_var = std::format("flua_for_lim_{}", tmp_var_counter_++);

    func_temp_decls_ << "    CVar " << ctrl_var << ";\n";
    func_temp_decls_ << "    CVar " << end_var << ";\n";
    func_temp_decls_ << "    CVar " << step_var << ";\n";
    func_temp_decls_ << "    bool " << step_pos_var << ";\n";
    func_temp_decls_ << "    CVar " << cmp_var << ";\n";
    func_temp_decls_ << "    int " << skip_var << ";\n";
    func_temp_decls_ << "    int " << is_int_var << ";\n";
    func_temp_decls_ << "    int64_t " << lim_var << ";\n";

    const auto begin_expr = CompileExp(for_stmt->ExpBegin());
    Out() << GenTab() << ctrl_var << " = " << begin_expr << ";\n";

    const auto end_expr = CompileExp(for_stmt->ExpEnd());
    Out() << GenTab() << end_var << " = " << end_expr << ";\n";

    if (for_stmt->ExpStep()) {
        const auto step_expr = CompileExp(for_stmt->ExpStep());
        Out() << GenTab() << step_var << " = " << step_expr << ";\n";
    } else {
        Out() << GenTab() << step_var << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = 1};\n";
    }

    Out() << GenTab() << "if (__builtin_expect(!!(" << step_var << ".type_ == VAR_INT), 1)) {\n";
    Out() << GenTab() << "    if (__builtin_expect(!!(" << step_var << ".data_.i == 0), 0)) { FlRaise(_S, \"'for' step is zero\", &fl_spec_hint); }\n";
    Out() << GenTab() << "    " << step_pos_var << " = (" << step_var << ".data_.i > 0);\n";
    Out() << GenTab() << "} else if (" << step_var << ".type_ == VAR_FLOAT) {\n";
    Out() << GenTab() << "    if (__builtin_expect(!!(" << step_var << ".data_.f == 0.0), 0)) { FlRaise(_S, \"'for' step is zero\", &fl_spec_hint); }\n";
    Out() << GenTab() << "    " << step_pos_var << " = (" << step_var << ".data_.f > 0.0);\n";
    Out() << GenTab() << "} else { FlRaise(_S, \"'for' step must be a number\", &fl_spec_hint); " << step_pos_var << " = 1; }\n";

    // Lua 5.4 FORPREP：init+step 都是整数走 forlimit；否则转 float，用严格 < 跳过（NaN 不跳）。
    Out() << GenTab() << is_int_var << " = (" << ctrl_var << ".type_ == VAR_INT && " << step_var << ".type_ == VAR_INT);\n";
    Out() << GenTab() << skip_var << " = 0;\n";
    Out() << GenTab() << "if (" << is_int_var << ") {\n";
    cur_tab_++;
    Out() << GenTab() << "if (" << end_var << ".type_ == VAR_INT) {\n";
    Out() << GenTab() << "    " << lim_var << " = " << end_var << ".data_.i;\n";
    Out() << GenTab() << "} else if (" << end_var << ".type_ == VAR_FLOAT) {\n";
    Out() << GenTab() << "    " << skip_var << " = FlForLimitToInt(" << end_var << ".data_.f, " << step_var << ".data_.i, &" << lim_var << ");\n";
    Out() << GenTab() << "} else { FlRaise(_S, \"'for' limit must be a number\", &fl_spec_hint); " << lim_var << " = 0; }\n";
    Out() << GenTab() << "if (!" << skip_var << ") {\n";
    Out() << GenTab() << "    " << end_var << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = " << lim_var << "};\n";
    Out() << GenTab() << "    " << skip_var << " = (" << step_var << ".data_.i > 0) ? (" << ctrl_var << ".data_.i > " << lim_var << ") : (" << ctrl_var << ".data_.i < " << lim_var << ");\n";
    Out() << GenTab() << "}\n";
    cur_tab_--;
    Out() << GenTab() << "} else {\n";
    cur_tab_++;
    Out() << GenTab() << "if (" << step_pos_var << ") {\n";
    cur_tab_++;
    Out() << GenTab() << std::format("{2} = FlOpLt(({0}), ({1}), &fl_spec_hint);\n", end_var, ctrl_var, cmp_var);
    cur_tab_--;
    Out() << GenTab() << "} else {\n";
    cur_tab_++;
    Out() << GenTab() << std::format("{2} = FlOpLt(({0}), ({1}), &fl_spec_hint);\n", ctrl_var, end_var, cmp_var);
    cur_tab_--;
    Out() << GenTab() << "}\n";
    Out() << GenTab() << skip_var << " = FlIsTrue(" << cmp_var << ");\n";
    Out() << GenTab() << ctrl_var << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(" << ctrl_var << ")};\n";
    Out() << GenTab() << end_var << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(" << end_var << ")};\n";
    Out() << GenTab() << step_var << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(" << step_var << ")};\n";
    cur_tab_--;
    Out() << GenTab() << "}\n";

    Out() << GenTab() << "if (!" << skip_var << ") {\n";
    cur_tab_++;
    Out() << GenTab() << "while (1) {\n";
    cur_tab_++;

    const auto &loop_var_name = for_stmt->Name();
    const auto loop_cname = DefSlotCIdent(for_stmt.get(), 0, loop_var_name);
    if (IsSlotCapturedInStmt(for_stmt.get(), 0, loop_var_name)) {
        EmitCapturedBoxDecl(loop_cname, ctrl_var);
    } else {
        Out() << GenTab() << "CVar " << loop_cname << " = " << ctrl_var << ";\n";
    }

    const int for_cont_id = ++for_cont_id_;
    for_cont_stack_.push_back(for_cont_id);

    Out() << GenTab() << "{\n";
    cur_tab_++;
    CompileStmtBlock(for_stmt->Block());
    cur_tab_--;
    Out() << GenTab() << "}\n";

    // Lua continue 必须落到步进处；C continue 会回到 while(1) 并跳过步进。
    Out() << "flua_for_cont_" << for_cont_id << ":\n";
    Out() << GenTab() << "if (" << is_int_var << ") {\n";
    cur_tab_++;
    Out() << GenTab() << "if (!FlForIntAdvance(&" << ctrl_var << ".data_.i, " << step_var << ".data_.i)) break;\n";
    Out() << GenTab() << "if (" << step_pos_var << ") {\n";
    cur_tab_++;
    Out() << GenTab() << "if (" << ctrl_var << ".data_.i > " << end_var << ".data_.i) break;\n";
    cur_tab_--;
    Out() << GenTab() << "} else {\n";
    cur_tab_++;
    Out() << GenTab() << "if (" << ctrl_var << ".data_.i < " << end_var << ".data_.i) break;\n";
    cur_tab_--;
    Out() << GenTab() << "}\n";
    cur_tab_--;
    Out() << GenTab() << "} else {\n";
    cur_tab_++;
    Out() << GenTab() << ctrl_var << ".data_.f += " << step_var << ".data_.f;\n";
    Out() << GenTab() << "if (" << step_pos_var << ") {\n";
    cur_tab_++;
    Out() << GenTab() << "if (!(" << ctrl_var << ".data_.f <= " << end_var << ".data_.f)) break;\n";
    cur_tab_--;
    Out() << GenTab() << "} else {\n";
    cur_tab_++;
    Out() << GenTab() << "if (!(" << end_var << ".data_.f <= " << ctrl_var << ".data_.f)) break;\n";
    cur_tab_--;
    Out() << GenTab() << "}\n";
    cur_tab_--;
    Out() << GenTab() << "}\n";

    cur_tab_--;
    Out() << GenTab() << "}\n";
    cur_tab_--;
    Out() << GenTab() << "}\n";
    for_cont_stack_.pop_back();
}

CGen::PairsIpairsKind CGen::TryMatchPairsIpairs(const std::shared_ptr<SyntaxTreeExplist> &explist_ptr, const std::vector<std::string> &names, SyntaxTreeInterfacePtr &out_tbl_arg) {
    if (explist_ptr->Exps().size() != 1 || names.size() > 2) return PairsIpairsKind::kNone;
    const auto exp = explist_ptr->Exps()[0];
    if (!exp || exp->Type() != SyntaxTreeType::Exp) return PairsIpairsKind::kNone;
    const auto exp_ptr = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    if (!exp_ptr || exp_ptr->GetExpKind() != ExpKind::kPrefixExp || !exp_ptr->Right()) return PairsIpairsKind::kNone;
    const auto pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(exp_ptr->Right());
    if (!pe_ptr || pe_ptr->GetPrefixKind() != PrefixExpKind::kFunctionCall) return PairsIpairsKind::kNone;
    const auto fc_ptr = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(pe_ptr->GetValue());
    if (!fc_ptr || !fc_ptr->Name().empty()) return PairsIpairsKind::kNone;
    const auto func_pe = fc_ptr->prefixexp();
    if (!func_pe || func_pe->Type() != SyntaxTreeType::PrefixExp) return PairsIpairsKind::kNone;
    const auto func_pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(func_pe);
    if (!func_pe_ptr || func_pe_ptr->GetPrefixKind() != PrefixExpKind::kVar) return PairsIpairsKind::kNone;
    const auto func_var = std::dynamic_pointer_cast<SyntaxTreeVar>(func_pe_ptr->GetValue());
    if (!func_var) return PairsIpairsKind::kNone;
    const auto func_name = func_var->GetName();
    if (func_name != "pairs" && func_name != "ipairs") return PairsIpairsKind::kNone;
    if (var_to_def_map_.contains(func_var.get())) return PairsIpairsKind::kNone;
    const auto args_node = fc_ptr->Args();
    if (!args_node || args_node->Type() != SyntaxTreeType::Args) return PairsIpairsKind::kNone;
    const auto args_ptr = std::dynamic_pointer_cast<SyntaxTreeArgs>(args_node);
    if (!args_ptr || args_ptr->GetArgsKind() != ArgsKind::kExpList) return PairsIpairsKind::kNone;
    const auto args_explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(args_ptr->Explist());
    if (!args_explist || args_explist->Exps().size() != 1) return PairsIpairsKind::kNone;
    out_tbl_arg = args_explist->Exps()[0];
    return func_name == "pairs" ? PairsIpairsKind::kPairs : PairsIpairsKind::kIpairs;
}

void CGen::CompileStmtForIn(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::ForIn);
    const auto for_in = std::dynamic_pointer_cast<SyntaxTreeForIn>(stmt);

    // for-in 循环会消耗自己的 continue，进入前屏蔽外层 repeat 的深度，
    // 否则内层 continue 会错误地跳到外层 repeat 的 until 标签。
    int saved_repeat_depth = repeat_depth_;
    repeat_depth_ = 0;
    auto saved_for_cont = for_cont_stack_;
    for_cont_stack_.clear();

    const auto namelist = for_in->Namelist();
    DEBUG_ASSERT(namelist->Type() == SyntaxTreeType::NameList);
    const auto namelist_ptr = std::dynamic_pointer_cast<SyntaxTreeNamelist>(namelist);
    const auto &names = namelist_ptr->Names();
    DEBUG_ASSERT(!names.empty());

    const auto explist = for_in->Explist();
    DEBUG_ASSERT(explist->Type() == SyntaxTreeType::ExpList);
    const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist);

    auto HandleLoopVar = [&](size_t slot, const std::string &vname, const std::string &src_tmp) {
        const auto vcname = DefSlotCIdent(for_in.get(), slot, vname);
        if (IsSlotCapturedInStmt(for_in.get(), slot, vname)) {
            EmitCapturedBoxDecl(vcname, src_tmp);
        } else {
            Out() << GenTab() << "CVar " << vcname << " = " << src_tmp << ";\n";
        }
    };

    SyntaxTreeInterfacePtr tbl_exp_node;
    const auto kind = TryMatchPairsIpairs(explist_ptr, names, tbl_exp_node);

    if (kind == PairsIpairsKind::kIpairs) {
        const auto tbl_expr = CompileExp(tbl_exp_node);

        const auto tbl_var = std::format("flua_fi_tbl_{}", tmp_var_counter_++);
        const auto idx_var = std::format("flua_fi_idx_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << tbl_var << ";\n";
        func_temp_decls_ << "    int64_t " << idx_var << ";\n";

        Out() << GenTab() << tbl_var << " = " << tbl_expr << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << tbl_var << ".type_ != VAR_TABLE), 0)) { FlRaise(_S, \"for in: not a table\", &fl_spec_hint); }\n";
        Out() << GenTab() << "for (" << idx_var << " = 1; ; " << idx_var << "++) {\n";
        cur_tab_++;

        const auto tmp_v = std::format("flua_fi_v_{}", tmp_var_counter_++);
        Out() << GenTab() << "CVar " << tmp_v << " = FlGetTableInt(" << tbl_var << ", " << idx_var << ", &fl_spec_hint);\n";
        Out() << GenTab() << "if (" << tmp_v << ".type_ == VAR_NIL) { break; }\n";
        const auto tmp_k = std::format("flua_fi_k_{}", tmp_var_counter_++);
        Out() << GenTab() << "CVar " << tmp_k << " = (CVar){.type_ = VAR_INT, .data_.i = " << idx_var << "};\n";

        HandleLoopVar(0, names[0], tmp_k);
        if (names.size() >= 2) {
            HandleLoopVar(1, names[1], tmp_v);
        }

        Out() << GenTab() << "{\n";
        cur_tab_++;
        CompileStmtBlock(for_in->Block());
        cur_tab_--;
        Out() << GenTab() << "}\n";

        cur_tab_--;
        Out() << GenTab() << "}\n";
    } else if (kind == PairsIpairsKind::kPairs) {
        const auto tbl_expr = CompileExp(tbl_exp_node);

        const auto tbl_var = std::format("flua_fi_tbl_{}", tmp_var_counter_++);
        const auto sz_var = std::format("flua_fi_sz_{}", tmp_var_counter_++);
        const auto idx_var = std::format("flua_fi_idx_{}", tmp_var_counter_++);

        func_temp_decls_ << "    CVar " << tbl_var << ";\n";
        func_temp_decls_ << "    uint32_t " << sz_var << ";\n";
        func_temp_decls_ << "    uint32_t " << idx_var << ";\n";

        Out() << GenTab() << tbl_var << " = " << tbl_expr << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << tbl_var << ".type_ != VAR_TABLE), 0)) { FlRaise(_S, \"for in: not a table\", &fl_spec_hint); }\n";
        Out() << GenTab() << "FlEnsureNativeSpecSnapshotInline(" << tbl_var << ".data_.t);\n";
        Out() << GenTab() << sz_var << " = " << tbl_var << ".data_.t->count_ + " << tbl_var << ".data_.t->spec_count + " << tbl_var << ".data_.t->arr_size_;\n";

        Out() << GenTab() << "for (" << idx_var << " = 0; " << idx_var << " < " << sz_var << "; " << idx_var << "++) {\n";
        cur_tab_++;

        const auto &key_name = names[0];
        const auto tmp_k = std::format("flua_fi_k_{}", tmp_var_counter_++);
        Out() << GenTab() << "CVar " << tmp_k << ";\n";
        std::string tmp_v = "";
        if (names.size() >= 2) {
            tmp_v = std::format("flua_fi_v_{}", tmp_var_counter_++);
            Out() << GenTab() << "CVar " << tmp_v << ";\n";
            Out() << GenTab() << std::format("FlGetTableEntry({}, {}, &{}, &{});\n", tbl_var, idx_var, tmp_k, tmp_v);
            Out() << GenTab() << std::format("if ({} == VAR_NIL) {{ continue; }}\n", tmp_v + ".type_");
        } else {
            const auto dummy_val = std::format("flua_fi_dummy_val_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << dummy_val << ";\n";
            Out() << GenTab() << std::format("FlGetTableEntry({}, {}, &{}, &{});\n", tbl_var, idx_var, tmp_k, dummy_val);
            Out() << GenTab() << std::format("if ({} == VAR_NIL) {{ continue; }}\n", dummy_val + ".type_");
        }

        HandleLoopVar(0, key_name, tmp_k);
        if (names.size() >= 2) {
            HandleLoopVar(1, names[1], tmp_v);
        }

        Out() << GenTab() << "{\n";
        cur_tab_++;
        CompileStmtBlock(for_in->Block());
        cur_tab_--;
        Out() << GenTab() << "}\n";

        cur_tab_--;
        Out() << GenTab() << "}\n";
    } else {
        std::string iter_f = std::format("flua_fi_f_{}", tmp_var_counter_++);
        std::string iter_s = std::format("flua_fi_s_{}", tmp_var_counter_++);
        std::string iter_var = std::format("flua_fi_var_{}", tmp_var_counter_++);

        func_temp_decls_ << "    CVar " << iter_f << ";\n";
        func_temp_decls_ << "    CVar " << iter_s << ";\n";
        func_temp_decls_ << "    CVar " << iter_var << ";\n";

        const auto &exps = explist_ptr->Exps();
        if (exps.size() == 1) {
            std::string exp0_compiled = CompileExp(exps[0], true);
            std::string tmp_exp0 = std::format("flua_fi_exp0_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << tmp_exp0 << ";\n";
            Out() << GenTab() << tmp_exp0 << " = " << exp0_compiled << ";\n";

            Out() << GenTab() << "if (" << tmp_exp0 << ".type_ == VAR_MULTI) {\n";
            Out() << GenTab() << "    " << iter_f << " = FlUnboxMulti(" << tmp_exp0 << ", 0);\n";
            Out() << GenTab() << "    " << iter_s << " = FlUnboxMulti(" << tmp_exp0 << ", 1);\n";
            Out() << GenTab() << "    " << iter_var << " = FlUnboxMulti(" << tmp_exp0 << ", 2);\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    " << iter_f << " = " << tmp_exp0 << ";\n";
            Out() << GenTab() << "    " << iter_s << " = kNil;\n";
            Out() << GenTab() << "    " << iter_var << " = kNil;\n";
            Out() << GenTab() << "}\n";
        } else if (exps.size() == 2) {
            std::string e0 = CompileExp(exps[0], false);
            std::string e1 = CompileExp(exps[1], true);
            std::string tmp_e1 = std::format("flua_fi_e1_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << tmp_e1 << ";\n";
            Out() << GenTab() << iter_f << " = FlUnboxMulti(" << e0 << ", 0);\n";
            Out() << GenTab() << tmp_e1 << " = " << e1 << ";\n";
            Out() << GenTab() << iter_s << " = FlUnboxMulti(" << tmp_e1 << ", 0);\n";
            Out() << GenTab() << iter_var << " = FlUnboxMulti(" << tmp_e1 << ", 1);\n";
        } else {
            std::string e0 = CompileExp(exps[0], false);
            std::string e1 = CompileExp(exps[1], false);
            const bool last_of_three = exps.size() == 3;
            std::string e2 = CompileExp(exps[2], last_of_three);
            Out() << GenTab() << iter_f << " = FlUnboxMulti(" << e0 << ", 0);\n";
            Out() << GenTab() << iter_s << " = FlUnboxMulti(" << e1 << ", 0);\n";
            Out() << GenTab() << iter_var << " = FlUnboxMulti(" << e2 << ", 0);\n";
            for (size_t i = 3; i < exps.size(); ++i) {
                // 同 CompileCallArgs：CompileExp 可能先发语句宏，必须先求值再拼接输出。
                const std::string discarded_exp = CompileExp(exps[i], i + 1 == exps.size());
                Out() << GenTab() << "(void)(" << discarded_exp << ");\n";
            }
        }

        Out() << GenTab() << "while (true) {\n";
        cur_tab_++;

        std::string iter_res = std::format("flua_fi_res_{}", tmp_var_counter_++);
        Out() << GenTab() << "CVar " << iter_res << " = FlCallClosure2(_S, " << iter_f << ", " << iter_s << ", " << iter_var << ", &fl_spec_hint);\n";
        if (cur_stmt_node_ != nullptr) {
            EmitLuaLine(cur_stmt_node_);
        }
        std::vector<std::string> loop_var_tmps;
        for (size_t i = 0; i < names.size(); ++i) {
            std::string vtmp = std::format("flua_fi_v_{}_{}", i, tmp_var_counter_++);
            Out() << GenTab() << "CVar " << vtmp << " = FlUnboxMulti(" << iter_res << ", " << i << ");\n";
            loop_var_tmps.push_back(vtmp);
        }

        Out() << GenTab() << "if (" << loop_var_tmps[0] << ".type_ == VAR_NIL) { break; }\n";
        Out() << GenTab() << iter_var << " = " << loop_var_tmps[0] << ";\n";

        for (size_t i = 0; i < names.size(); ++i) {
            HandleLoopVar(i, names[i], loop_var_tmps[i]);
        }

        Out() << GenTab() << "{\n";
        cur_tab_++;
        CompileStmtBlock(for_in->Block());
        cur_tab_--;
        Out() << GenTab() << "}\n";

        cur_tab_--;
        Out() << GenTab() << "}\n";
    }

    repeat_depth_ = saved_repeat_depth;
    for_cont_stack_ = std::move(saved_for_cont);
}

// ===========================================================================
// 第三部分：表达式编译
// ===========================================================================

// 编译表达式：将 AST 表达式节点转换为相应的 C 语言表达式字符串（如字面量、前缀表达式、二元/一元运算等）
std::string CGen::CompileExp(const SyntaxTreeInterfacePtr &exp, bool preserve_multi) {
    DEBUG_ASSERT(exp->Type() == SyntaxTreeType::Exp);
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    const auto exp_kind = e->GetExpKind();
    const auto &value = e->ExpValue();

    DEBUG_ASSERT(exp_kind != ExpKind::kVarParams && "VarParams should have been caught by PreProcessor");

    switch (exp_kind) {
        case ExpKind::kNil:
            return (cur_section_ == Section::Globals) ? "(CVar){.type_ = VAR_NIL}" : "kNil";
        case ExpKind::kFalse:
            return (cur_section_ == Section::Globals) ? "(CVar){.type_ = VAR_BOOL, .data_.b = false}" : "kFalse";
        case ExpKind::kTrue:
            return (cur_section_ == Section::Globals) ? "(CVar){.type_ = VAR_BOOL, .data_.b = true}" : "kTrue";
        case ExpKind::kNumber: {
            int64_t ival = 0;
            if (TryParseLuaIntLiteral(value, ival)) {
                return std::format("(CVar){{.type_ = VAR_INT, .data_.i = {}}}", FormatCInt64Literal(ival));
            }
            return std::format("(CVar){{.type_ = VAR_FLOAT, .data_.f = {}}}", FormatCDoubleLiteral(ToFloat(value)));
        }
        case ExpKind::kString:
            return std::format("(CVar){{.type_ = VAR_STRINGID, .data_.i = {}}}", StringId(value));
        case ExpKind::kPrefixExp:
            return CompilePrefixexp(e->Right(), preserve_multi);
        case ExpKind::kTableConstructor:
            return CompileTableconstructor(e->Right());
        case ExpKind::kFunctionDef: {
            const auto func_def = std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(e->Right());
            FuncInfo *func = func_map_[func_def.get()];
            if (func->captured_vars.empty()) {
                return std::format("FlMakeClosure0(_S, (void*){}, {}, {})", func->unique_c_name, func->params.size(), func->is_vararg ? "true" : "false");
            }
            if (func->captured_vars.size() == 1) {
                return std::format("FlMakeClosure1(_S, (void*){}, {}, {}, {})", func->unique_c_name, func->params.size(), func->is_vararg ? "true" : "false",
                                   CompileUpvaluePointer(func->captured_vars[0]));
            }
            std::string closure_expr = std::format("FlMakeClosureFromArray(_S, (void*){}, {}, {}, {}, ", func->unique_c_name, func->captured_vars.size(), func->params.size(), func->is_vararg ? "true" : "false");
            if (func->captured_vars.empty()) {
                closure_expr += "(CVar **)0)";
            } else {
                closure_expr += "(CVar *[" + std::to_string(func->captured_vars.size()) + "]){";
                for (size_t i = 0; i < func->captured_vars.size(); ++i) {
                    if (i > 0) closure_expr += ", ";
                    closure_expr += CompileUpvaluePointer(func->captured_vars[i]);
                }
                closure_expr += "})";
            }
            return closure_expr;
        }
        case ExpKind::kBinop:
            return CompileBinop(e, e->Op());
        case ExpKind::kUnop:
            return CompileUnop(e, e->Op());
        default:
            ThrowError("unsupported expression kind", e);
    }
}

std::string CGen::CompilePrefixexp(const SyntaxTreeInterfacePtr &pe, bool preserve_multi) {
    DEBUG_ASSERT(pe->Type() == SyntaxTreeType::PrefixExp);
    const auto pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(pe);

    const auto pe_kind = pe_ptr->GetPrefixKind();
    const auto value = pe_ptr->GetValue();

    DEBUG_ASSERT(pe_kind == PrefixExpKind::kVar || pe_kind == PrefixExpKind::kFunctionCall || pe_kind == PrefixExpKind::kExp);

    if (pe_kind == PrefixExpKind::kVar) {
        const auto var_str = CompileVar(value);
        // 若变量是 vararg 隐式参数（类型可能为 VarType::Multi），且调用方不需要保留 Multi，
        // 则取第一个值，等同于函数调用在非末尾位置的处理（FlUnboxMulti(x, 0)）。
        if (!preserve_multi) {
            const auto var_node = std::dynamic_pointer_cast<SyntaxTreeVar>(value);
            if (var_node && var_node->GetVarKind() == VarKind::kSimple && var_node->GetName().rfind("__fakelua_vararg_", 0) == 0) {
                return std::format("FlUnboxMulti({}, 0)", var_str);
            }
        }
        return var_str;
    } else if (pe_kind == PrefixExpKind::kFunctionCall) {
        std::string call = CompileFunctioncall(value);
        if (preserve_multi) {
            return call;
        }
        std::string callee = ar().callee_names.contains(value.get()) ? ar().callee_names.at(value.get()) : "";
        bool is_single_return_local = !callee.empty() && ar().function_max_returns.contains(callee) && ar().function_max_returns.at(callee) == 1;
        if (is_single_return_local) {
            return call;
        }
        return std::format("FlUnboxMulti({}, 0)", call);
    } else /*if (pe_kind == PrefixExpKind::kExp)*/ {
        // Lua 语义：圆括号表达式 `(exp)` 始终截断为单个值。
        return CompileExp(value, false);
    }
}

std::string CGen::CompileTableconstructor(const SyntaxTreeInterfacePtr &tc) {
    DEBUG_ASSERT(cur_section_ != Section::Globals);

    DEBUG_ASSERT(tc->Type() == SyntaxTreeType::TableConstructor);
    const auto tc_ptr = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(tc);

    // Duplicate-key detection and key classification are done by TypeInferencer
    // (BuildCtorFields throws on duplicate keys; table_spec_infos stores the
    // classified layout). CGen just consumes the result.


    const auto var_name = std::format("flua_tbl_{}", tmp_var_counter_++);

    func_temp_decls_ << "    " << "CVar " << var_name << ";\n";

    // table 特化：TypeInferencer 已在 table_spec_infos 中预分类所有静态 key 的构造器
    // （BuildCtorFields 对重复 key 抛出异常；can_specialize 表示可特化）。
    // CGen 直接消费，无需再次遍历 AST。
    if (const auto spec_it = ir().table_spec_infos.find(tc.get()); spec_it != ir().table_spec_infos.end() && spec_it->second.can_specialize && !spec_it->second.fields.empty()) {
        const auto &fields = spec_it->second.fields;
        {
            const auto spec_type = ComputeTableSpecName(fields);
            const auto get_fn = std::format("FlGetTableStrId_{}", spec_type);
            const auto set_fn = std::format("FlSetTableStrId_{}", spec_type);

            // 发射 table 分配宏（对应的 typedef 与 get/set 函数由 GenerateHeader 发射）。
            Out() << GenTab() << var_name << " = FlNewTableSpec(FlFastAlloc(_S, sizeof(" << spec_type << "), FlInConstInit()), " << get_fn << ", " << set_fn << ", " << fields.size() << ");\n";

            // 填充 spec_keys/spec_vals (以正确的左到右语法顺序)
            int cur_array_idx = 1;
            const auto fieldlist = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(tc_ptr->Fieldlist());
            for (const auto &field: fieldlist->Fields()) {
                const auto fp = std::dynamic_pointer_cast<SyntaxTreeField>(field);
                if (!fp) continue;

                const auto value_str = CompileExp(fp->Value());

                if (fp->GetFieldKind() == FieldKind::kObject) {
                    const auto key_name = fp->Name();
                    const auto id = StringId(key_name);
                    Out() << GenTab() << std::format("FlSetTableStrId({}, {}, {}, &fl_spec_hint);\n", var_name, id, value_str);
                } else {
                    if (fp->Key() == nullptr) {
                        Out() << GenTab() << std::format("FlSetTableInt({}, {}, {}, &fl_spec_hint);\n", var_name, cur_array_idx, value_str);
                        cur_array_idx++;
                    } else {
                        const auto key_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(fp->Key());
                        if (key_exp) {
                            LiteralKeyInfo key_info;
                            if (ClassifyLiteralKey(fp->Key(), key_info)) {
                                switch (key_info.kind) {
                                    case TableKeyKind::kString: {
                                        const auto id = StringId(key_info.repr);
                                        Out() << GenTab() << std::format("FlSetTableStrId({}, {}, {}, &fl_spec_hint);\n", var_name, id, value_str);
                                        break;
                                    }
                                    case TableKeyKind::kInt: {
                                        Out() << GenTab() << std::format("FlSetTableInt({}, {}, {}, &fl_spec_hint);\n", var_name, FormatCInt64Literal(key_info.int_value), value_str);
                                        break;
                                    }
                                    case TableKeyKind::kFloat: {
                                        Out() << GenTab() << std::format("FlSetTable({}, (CVar){{.type_ = VAR_FLOAT, .data_.f = {}}}, {}, &fl_spec_hint);\n", var_name, FormatCDoubleLiteral(key_info.float_value), value_str);
                                        break;
                                    }
                                    case TableKeyKind::kBool:
                                        Out() << GenTab() << std::format("FlSetTable({}, {}, {}, &fl_spec_hint);\n", var_name, key_info.repr == "true" ? "kTrue" : "kFalse", value_str);
                                        break;
                                }
                            }
                        }
                    }
                }
            }

            // Phase 2: 对合并布局中本字面量不包含的 optional 字段显式 nil 初始化。
            // temp allocator 不清零，若漏初始化则 spec_keys/spec_vals/struct 字段为垃圾，
            // 导致 pairs 迭代读到未定义内存。nil 值会被 for-in 的 `if (val == VAR_NIL) continue` 跳过。
            for (size_t f_idx = 0; f_idx < fields.size(); ++f_idx) {
                if (fields[f_idx].optional) {
                    Out() << GenTab() << std::format("{{ CVar __flsv = kNil; FlCheckConstTable(({1}), &fl_spec_hint); ((({0} *)({1}).data_.t->spec)->{2}) = __flsv; ({1}).data_.t->spec_vals[({3})] = __flsv; }}\n", spec_type, var_name, fields[f_idx].c_field_name, f_idx);
                    Out() << GenTab() << std::format("{}.data_.t->spec_keys[{}] = kNil;\n", var_name, f_idx);
                }
            }

            return var_name;
        }
    }

    // 普通路径：无特化，使用 hash 操作
    Out() << GenTab() << var_name << " = FlNewTable();\n";
    if (const auto fieldlist = tc_ptr->Fieldlist()) {
        DEBUG_ASSERT(fieldlist->Type() == SyntaxTreeType::FieldList);
        const auto fieldlist_ptr = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(fieldlist);

        std::shared_ptr<SyntaxTreeField> last_array_field = nullptr;
        for (const auto &field: fieldlist_ptr->Fields()) {
            const auto field_ptr = std::dynamic_pointer_cast<SyntaxTreeField>(field);
            if (field_ptr->GetFieldKind() == FieldKind::kArray && !field_ptr->Key()) {
                last_array_field = field_ptr;
            }
        }

        int array_idx = 1;
        for (const auto &field: fieldlist_ptr->Fields()) {
            DEBUG_ASSERT(field->Type() == SyntaxTreeType::Field);
            const auto field_ptr = std::dynamic_pointer_cast<SyntaxTreeField>(field);
            const auto fkind = field_ptr->GetFieldKind();

            const auto value_exp = field_ptr->Value();
            bool is_func = ar().function_call_exps.contains(value_exp.get());
            bool is_vararg = IsVarargExp(value_exp);
            bool is_expand = (field_ptr == last_array_field) && (is_func || is_vararg);
            const auto value_str = CompileExp(value_exp, is_expand);

            if (fkind == FieldKind::kObject) {
                const auto name = field_ptr->Name();
                const auto id = StringId(name);
                Out() << GenTab() << std::format("FlSetTableStrId({}, {}, {}, &fl_spec_hint);\n", var_name, id, value_str);
            } else {
                DEBUG_ASSERT(fkind == FieldKind::kArray);
                if (const auto key = field_ptr->Key()) {
                    if (const auto key_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(key); key_exp && key_exp->GetExpKind() == ExpKind::kString) {
                        const auto id = StringId(key_exp->ExpValue());
                        Out() << GenTab() << std::format("FlSetTableStrId({}, {}, {}, &fl_spec_hint);\n", var_name, id, value_str);
                    } else {
                        if (const auto key_type = GetType(key); key_type == T_INT) {
                            if (const auto native_key = TryCompileNativeExpr(key); !native_key.empty()) {
                                Out() << GenTab() << std::format("FlSetTableInt({}, {}, {}, &fl_spec_hint);\n", var_name, native_key, value_str);
                            } else {
                                const auto key_str = CompileExp(key);
                                Out() << GenTab() << std::format("FlSetTable({}, {}, {}, &fl_spec_hint);\n", var_name, key_str, value_str);
                            }
                        } else {
                            const auto key_str = CompileExp(key);
                            Out() << GenTab() << std::format("FlSetTable({}, {}, {}, &fl_spec_hint);\n", var_name, key_str, value_str);
                        }
                    }
                } else {
                    if (is_expand) {
                        Out() << GenTab() << std::format("FlTableExpandMulti({}, {}, {}, &fl_spec_hint);\n", var_name, array_idx, value_str);
                    } else {
                        Out() << GenTab() << std::format("FlSetTableInt({}, {}, {}, &fl_spec_hint);\n", var_name, array_idx, value_str);
                        ++array_idx;
                    }
                }
            }
        }
    }

    return var_name;
}

// CompileBinop —— 二元运算符的代码生成
// 生成策略：
//   1. and / or（短路运算符）：
//      Lua 的 and/or 不返回布尔值，而是返回某一操作数本身。
//      必须先求左操作数并保存，再通过 IsTrue 判断真假，
//      仅在必要时才求右操作数（保证短路语义）。
//   2. 原生算术快路径（native fast path）：
//      若两侧操作数类型均已知（T_INT/T_FLOAT，通过 GetType 推断），
//      则将两侧直接编译为原生数值（CompileNumericExp），
//      生成 C 表达式（如 (a) + (b)），并通过 BoxNativeValue 装箱为 CVar 后返回。
//      这条路径消除了 OpAdd/OpSub 等宏的运行时类型分支开销。
// 注意：
// 和 % 需要处理除零及 Lua 向下取整语义（FlFloorDivInt / FlModInt / FlModFloat）。
//   3. 通用慢速路径（slow path）：
//      两侧均编译为 CVar，调用 OpXxx 宏（处理运行时类型判断和装拆箱）。
//      适用于操作数类型未知或运算符不支持原生路径（如字符串连接 ..）的情形。
std::string CGen::CompileBinop(const SyntaxTreeInterfacePtr &exp, const SyntaxTreeInterfacePtr &op) {
    DEBUG_ASSERT(cur_section_ != Section::Globals);

    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    const auto left = e->Left();
    const auto right = e->Right();
    const auto op_ptr = std::dynamic_pointer_cast<SyntaxTreeBinop>(op);
    const auto op_kind = op_ptr->GetOpKind();
    // Derive the result type from the operand types (consulted via GetType, which
    // respects CGen's local-scope knowledge such as degraded CVar variables — the
    // snapshot can stale for those). This applies the canonical type rule, not a
    // fresh AST walk.
    // Operand types are obtained from the snapshot via GetType, which also respects
    // CGen's local-scope knowledge (e.g. degraded CVar variables). They are only used
    // for the native-path guard and boxing — never to walk the AST.
    const auto lt = GetType(left);
    const auto rt = GetType(right);

    // --- and / or：短路运算，Lua 语义为返回决定性操作数的值 ---
    if (op_kind == BinOpKind::kAnd || op_kind == BinOpKind::kOr) {
        const auto left_str = CompileExp(left);

        const auto left_tmp = std::format("flua_left_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << left_tmp << ";\n";
        const auto tmp = std::format("flua_op_{}", tmp_var_counter_++);
        func_temp_decls_ << "    " << "CVar " << tmp << ";\n";

        Out() << GenTab() << std::format("{} = {};\n", left_tmp, left_str);

        const bool is_and = (op_kind == BinOpKind::kAnd);
        Out() << GenTab() << std::format("if ({}(FlIsTrue({}))) {{\n", is_and ? "!" : "", left_tmp);
        cur_tab_++;
        Out() << GenTab() << std::format("{} = {};\n", tmp, left_tmp);
        cur_tab_--;
        Out() << GenTab() << "} else {\n";
        cur_tab_++;
        const auto right_str = CompileExp(right);
        Out() << GenTab() << std::format("{} = {};\n", tmp, right_str);
        cur_tab_--;
        Out() << GenTab() << "}\n";

        return tmp;
    }

    // Native arithmetic fast path: both operands must be numeric. The result type
    // (T_INT/T_FLOAT) is derived from the operand types via the canonical type rule.
    if (lt != T_DYNAMIC && rt != T_DYNAMIC) {
        const auto result_type =
                (op_kind == BinOpKind::kSlash || op_kind == BinOpKind::kPow)                                                                                                             ? T_FLOAT
                : (op_kind == BinOpKind::kBitAnd || op_kind == BinOpKind::kXor || op_kind == BinOpKind::kBitOr || op_kind == BinOpKind::kLeftShift || op_kind == BinOpKind::kRightShift) ? T_INT
                : (lt == T_INT && rt == T_INT)                                                                                                                                           ? T_INT
                                                                                                                                                                                         : T_FLOAT;
        if (auto native_str = CompileNativeArithBinop(left, right, op_kind, result_type); !native_str.empty()) {
            return native_str;
        }
    }

    // Native comparison fast path: ==, ~=, <, <=, >, >= in expression context.
    if (auto native_str = CompileNativeCmpBinop(left, right, op_kind); !native_str.empty()) {
        return native_str;
    }

    const auto left_str = CompileExp(left);
    const auto right_str = CompileExp(right);

    const auto tmp = std::format("flua_op_{}", tmp_var_counter_++);
    func_temp_decls_ << "    " << "CVar " << tmp << ";\n";

    const auto l = std::format("({})", left_str);
    const auto r = std::format("({})", right_str);

    // Lookup table for binary operators that use the OpXxx macro pattern.
    static const std::unordered_map<BinOpKind, std::pair<std::string_view, bool>> kBinOpFuncs = {
            {BinOpKind::kPlus, {"FlOpAdd", true}},
            {BinOpKind::kMinus, {"FlOpSub", true}},
            {BinOpKind::kStar, {"FlOpMul", true}},
            {BinOpKind::kSlash, {"FlOpDiv", true}},
            {BinOpKind::kDoubleSlash, {"FlOpFloorDiv", true}},
            {BinOpKind::kPow, {"FlOpPow", true}},
            {BinOpKind::kMod, {"FlOpMod", true}},
            {BinOpKind::kBitAnd, {"FlOpBitAnd", true}},
            {BinOpKind::kXor, {"FlOpBitXor", true}},
            {BinOpKind::kBitOr, {"FlOpBitOr", true}},
            {BinOpKind::kRightShift, {"FlOpRightShift", true}},
            {BinOpKind::kLeftShift, {"FlOpLeftShift", true}},
            {BinOpKind::kConcat, {"FlOpConcat", true}},
            {BinOpKind::kLess, {"FlOpLt", true}},
            {BinOpKind::kLessEqual, {"FlOpLe", true}},
            {BinOpKind::kMore, {"FlOpGt", true}},
            {BinOpKind::kMoreEqual, {"FlOpGe", true}},
            {BinOpKind::kEqual, {"FlOpEq", false}},
            {BinOpKind::kNotEqual, {"FlOpNe", false}},
    };

    if (const auto it = kBinOpFuncs.find(op_kind); it != kBinOpFuncs.end()) {
        // TCC 几乎不做内联：原先由宏展开的动态算术在这里直接展开为语句，避免每次运算一次函数调用。
        const auto a = std::format("flua_inl_a_{}", tmp_var_counter_++);
        const auto b = std::format("flua_inl_b_{}", tmp_var_counter_++);
        auto begin_ab = [&]() {
            func_temp_decls_ << "    CVar " << a << ";\n";
            func_temp_decls_ << "    CVar " << b << ";\n";
            Out() << GenTab() << a << " = " << l << ";\n";
            Out() << GenTab() << b << " = " << r << ";\n";
        };
        const std::string both_int = "__builtin_expect(!!(" + a + ".type_ == VAR_INT && " + b + ".type_ == VAR_INT), 1)";
        auto arith = [&](const char *sign) {
            begin_ab();
            Out() << GenTab() << "if (" << both_int << ") {\n";
            Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) " << a
                  << ".data_.i " << sign << " (uint64_t) " << b << ".data_.i)};\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    FlCheckNum(" << a << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    FlCheckNum(" << b << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(" << a << ") " << sign
                  << " FlCVarToDouble(" << b << ")};\n";
            Out() << GenTab() << "}\n";
        };
        if (op_kind == BinOpKind::kPlus) {
            arith("+");
        } else if (op_kind == BinOpKind::kMinus) {
            arith("-");
        } else if (op_kind == BinOpKind::kStar) {
            arith("*");
        } else if (op_kind == BinOpKind::kSlash) {
            begin_ab();
            Out() << GenTab() << "FlCheckNum(" << a << ", &fl_spec_hint);\n";
            Out() << GenTab() << "FlCheckNum(" << b << ", &fl_spec_hint);\n";
            Out() << GenTab() << tmp << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = FlCVarToDouble(" << a << ") / FlCVarToDouble(" << b << ")};\n";
        } else if (op_kind == BinOpKind::kPow) {
            begin_ab();
            Out() << GenTab() << "FlCheckNum(" << a << ", &fl_spec_hint);\n";
            Out() << GenTab() << "FlCheckNum(" << b << ", &fl_spec_hint);\n";
            Out() << GenTab() << tmp << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = pow(FlCVarToDouble(" << a << "), FlCVarToDouble(" << b << "))};\n";
        } else if (op_kind == BinOpKind::kDoubleSlash) {
            begin_ab();
            Out() << GenTab() << "if (" << both_int << ") {\n";
            Out() << GenTab() << "    int64_t __fl_ai = " << a << ".data_.i;\n";
            Out() << GenTab() << "    int64_t __fl_bi = " << b << ".data_.i;\n";
            Out() << GenTab() << "    if (__builtin_expect(!!(__fl_bi == 0), 0)) { FlRaise(_S, \"floor division by zero\", &fl_spec_hint); }\n";
            Out() << GenTab() << "    if (__fl_bi == -1) {\n";
            Out() << GenTab() << "        " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) (0ULL - (uint64_t) __fl_ai)};\n";
            Out() << GenTab() << "    } else {\n";
            Out() << GenTab() << "        int64_t __fl_q = __fl_ai / __fl_bi;\n";
            Out() << GenTab() << "        int64_t __fl_r = __fl_ai % __fl_bi;\n";
            Out() << GenTab() << "        if (__fl_r != 0 && ((__fl_r ^ __fl_bi) < 0)) { __fl_q -= 1; }\n";
            Out() << GenTab() << "        " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = __fl_q};\n";
            Out() << GenTab() << "    }\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    FlCheckNum(" << a << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    FlCheckNum(" << b << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = floor(FlCVarToDouble(" << a << ") / FlCVarToDouble(" << b << "))};\n";
            Out() << GenTab() << "}\n";
        } else if (op_kind == BinOpKind::kMod) {
            begin_ab();
            Out() << GenTab() << "if (" << both_int << ") {\n";
            Out() << GenTab() << "    int64_t __fl_ai = " << a << ".data_.i;\n";
            Out() << GenTab() << "    int64_t __fl_bi = " << b << ".data_.i;\n";
            Out() << GenTab() << "    if (__builtin_expect(!!(__fl_bi == 0), 0)) { FlRaise(_S, \"modulo by zero\", &fl_spec_hint); }\n";
            Out() << GenTab() << "    if (__fl_bi == -1) {\n";
            Out() << GenTab() << "        " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = 0};\n";
            Out() << GenTab() << "    } else {\n";
            Out() << GenTab() << "        int64_t __fl_m = __fl_ai % __fl_bi;\n";
            Out() << GenTab() << "        if (__fl_m != 0 && ((__fl_m ^ __fl_bi) < 0)) { __fl_m += __fl_bi; }\n";
            Out() << GenTab() << "        " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = __fl_m};\n";
            Out() << GenTab() << "    }\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    FlCheckNum(" << a << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    FlCheckNum(" << b << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    double __fl_af = FlCVarToDouble(" << a << ");\n";
            Out() << GenTab() << "    double __fl_bf = FlCVarToDouble(" << b << ");\n";
            Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = __fl_af - __fl_bf * floor(__fl_af / __fl_bf)};\n";
            Out() << GenTab() << "}\n";
        } else if (op_kind == BinOpKind::kBitAnd || op_kind == BinOpKind::kXor || op_kind == BinOpKind::kBitOr) {
            const char *sign = op_kind == BinOpKind::kBitAnd ? "&" : (op_kind == BinOpKind::kXor ? "^" : "|");
            begin_ab();
            Out() << GenTab() << "{ int64_t __fl_ai = FlCheckInt(" << a << ", &fl_spec_hint); int64_t __fl_bi = FlCheckInt(" << b << ", &fl_spec_hint);\n";
            Out() << GenTab() << "  " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((uint64_t) __fl_ai " << sign << " (uint64_t) __fl_bi)}; }\n";
        } else if (op_kind == BinOpKind::kRightShift || op_kind == BinOpKind::kLeftShift) {
            const bool is_right = op_kind == BinOpKind::kRightShift;
            begin_ab();
            Out() << GenTab() << "{ int64_t __fl_ai = FlCheckInt(" << a << ", &fl_spec_hint); int64_t __fl_bi = FlCheckInt(" << b << ", &fl_spec_hint);\n";
            Out() << GenTab() << "  uint64_t __fl_ua = (uint64_t) __fl_ai; int64_t __fl_sr;\n";
            if (is_right) {
                Out() << GenTab() << "  if (__fl_bi < 0) { uint64_t __fl_nb = 0ULL - (uint64_t) __fl_bi; __fl_sr = (__fl_nb >= 64ULL) ? 0 : (int64_t) (__fl_ua << __fl_nb); }\n";
                Out() << GenTab() << "  else { __fl_sr = ((uint64_t) __fl_bi >= 64ULL) ? 0 : (int64_t) (__fl_ua >> (uint64_t) __fl_bi); }\n";
            } else {
                Out() << GenTab() << "  if (__fl_bi < 0) { uint64_t __fl_nb = 0ULL - (uint64_t) __fl_bi; __fl_sr = (__fl_nb >= 64ULL) ? 0 : (int64_t) (__fl_ua >> __fl_nb); }\n";
                Out() << GenTab() << "  else { __fl_sr = ((uint64_t) __fl_bi >= 64ULL) ? 0 : (int64_t) (__fl_ua << (uint64_t) __fl_bi); }\n";
            }
            Out() << GenTab() << "  " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = __fl_sr}; }\n";
        } else if (it->second.second) {
            Out() << GenTab() << std::format("{} = {}({}, {}, &fl_spec_hint);\n", tmp, it->second.first, l, r);
        } else {
            Out() << GenTab() << std::format("{} = {}({}, {});\n", tmp, it->second.first, l, r);
        }
    } else {
        ThrowError("binary operator not supported", op);
    }

    return tmp;
}

std::string CGen::CompileUnop(const SyntaxTreeInterfacePtr &exp, const SyntaxTreeInterfacePtr &op) {
    DEBUG_ASSERT(cur_section_ != Section::Globals);

    const auto op_ptr = std::dynamic_pointer_cast<SyntaxTreeUnop>(op);
    const auto op_kind = op_ptr->GetOpKind();
    const auto right = std::dynamic_pointer_cast<SyntaxTreeExp>(exp)->Right();

    if (op_kind == UnOpKind::kMinus) {
        TableKeyKind kind = TableKeyKind::kInt;
        std::string canonical;
        int64_t int_value = 0;
        double float_value = 0;
        if (ClassifyConstNumberExp(exp, kind, canonical, int_value, float_value)) {
            if (ConstNumberExpIsIntValue(kind, exp)) {
                return BoxNativeValue(FormatCInt64Literal(int_value), T_INT);
            }
            return BoxNativeValue(FormatCDoubleLiteral(ConstNumberExpToDouble(kind, int_value, float_value, exp)), T_FLOAT);
        }
    }

    // Derive result type from the operand type via GetType (respects local scope,
    // unlike the snapshot which can be stale for degraded variables).
    const auto rt = GetType(right);
    InferredType result_type;
    if (op_kind == UnOpKind::kMinus) {
        result_type = (rt == T_INT || rt == T_FLOAT) ? rt : T_DYNAMIC;
    } else if (op_kind == UnOpKind::kBitNot) {
        result_type = (rt == T_INT || rt == T_FLOAT) ? T_INT : T_DYNAMIC;
    } else {
        result_type = T_DYNAMIC;// kNumberSign / kNot handled by slow path
    }

    // Native fast path for unary minus and bitwise not when operand is numeric.
    if (auto native_str = CompileNativeUnop(right, op_kind, result_type); !native_str.empty()) {
        return native_str;
    }

    const auto right_str = CompileExp(right);

    const auto tmp = std::format("flua_op_{}", tmp_var_counter_++);
    func_temp_decls_ << "    " << "CVar " << tmp << ";\n";

    const auto r = std::format("({})", right_str);

    if (op_kind == UnOpKind::kNot) {
        Out() << GenTab() << tmp << " = (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = !FlIsTrue(" << r << ")};\n";
    } else if (op_kind == UnOpKind::kMinus) {
        const auto a = std::format("flua_inl_a_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << a << ";\n";
        Out() << GenTab() << a << " = " << r << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << a << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) (0ULL - (uint64_t) " << a << ".data_.i)};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    FlCheckNum(" << a << ", &fl_spec_hint);\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .flag_ = 0, .data_.f = -" << a << ".data_.f};\n";
        Out() << GenTab() << "}\n";
    } else if (op_kind == UnOpKind::kBitNot) {
        Out() << GenTab() << "{ int64_t __fl_ai = FlCheckInt(" << r << ", &fl_spec_hint);\n";
        Out() << GenTab() << "  " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) (~(uint64_t) __fl_ai)}; }\n";
    } else if (op_kind == UnOpKind::kNumberSign) {
        const auto a = std::format("flua_inl_a_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << a << ";\n";
        Out() << GenTab() << a << " = " << r << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << a << ".type_ == VAR_STRING), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) " << a << ".data_.s->size_};\n";
        Out() << GenTab() << "} else if (" << a << ".type_ == VAR_STRINGID) {\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (int64_t) ((VarString *) " << a << ".data_.i)->size_};\n";
        Out() << GenTab() << "} else if (" << a << ".type_ == VAR_TABLE) {\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = FlGetTableSeqLen(" << a << ".data_.t)};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    FlRaise(_S, \"attempt to get length of a non-string/table value\", &fl_spec_hint);\n";
        Out() << GenTab() << "    " << tmp << " = kNil;\n";
        Out() << GenTab() << "}\n";
    } else {
        ThrowError("unary operator not supported", op);
    }

    return tmp;
}

std::string CGen::CompileNativeArithBinop(const SyntaxTreeInterfacePtr &left, const SyntaxTreeInterfacePtr &right, BinOpKind op_kind, InferredType result_type) {
    static const std::unordered_set<BinOpKind> kNativeArithOps = {BinOpKind::kPlus, BinOpKind::kMinus,  BinOpKind::kStar, BinOpKind::kSlash, BinOpKind::kDoubleSlash, BinOpKind::kPow,
                                                                  BinOpKind::kMod,  BinOpKind::kBitAnd, BinOpKind::kXor,  BinOpKind::kBitOr, BinOpKind::kLeftShift,   BinOpKind::kRightShift};

    if (!kNativeArithOps.contains(op_kind)) {
        return "";
    }

    DEBUG_ASSERT(result_type == T_INT || result_type == T_FLOAT);

    CodegenSnapshot snap(*this);
    try {
        const auto native_expr = CompileRawNativeArithBinop(left, right, op_kind, result_type);
        if (native_expr.empty()) {
            return "";
        }
        const auto tmp = std::format("flua_op_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << tmp << ";\n";
        Out() << GenTab() << tmp << " = " << BoxNativeValue(native_expr, result_type) << ";\n";
        snap.Commit();
        return tmp;
    } catch (...) {
        return "";
    }
}

std::string CGen::CompileRawNativeArithBinop(const SyntaxTreeInterfacePtr &left, const SyntaxTreeInterfacePtr &right, BinOpKind op_kind, InferredType result_type) {
    const auto left_native = CompileNumericExp(left);
    const auto right_native = CompileNumericExp(right);

    const auto to_int_operand = [&](const SyntaxTreeInterfacePtr &operand_node, const std::string &native_operand) -> std::string {
        const auto operand_type = GetType(operand_node);
        if (operand_type == T_INT) {
            return std::format("(int64_t)({})", native_operand);
        }
        if (operand_type == T_FLOAT) {
            const auto itmp = std::format("flua_native_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << itmp << ";\n";
            Out() << GenTab() << std::format("{} = FlToIntChecked(({}), &fl_spec_hint);\n", itmp, native_operand);
            return itmp;
        }
        ThrowSpecMiss("bitwise operand is not numeric", operand_node);
        return {};
    };

    if (op_kind == BinOpKind::kPlus) {
        if (result_type == T_INT) {
            return std::format("(int64_t)((uint64_t)({}) + (uint64_t)({}))", left_native, right_native);
        }
        return std::format("(({}) + ({}))", left_native, right_native);
    }
    if (op_kind == BinOpKind::kMinus) {
        if (result_type == T_INT) {
            return std::format("(int64_t)((uint64_t)({}) - (uint64_t)({}))", left_native, right_native);
        }
        return std::format("(({}) - ({}))", left_native, right_native);
    }
    if (op_kind == BinOpKind::kStar) {
        if (result_type == T_INT) {
            return std::format("(int64_t)((uint64_t)({}) * (uint64_t)({}))", left_native, right_native);
        }
        return std::format("(({}) * ({}))", left_native, right_native);
    }
    if (op_kind == BinOpKind::kSlash) {
        return std::format("((double)({}) / (double)({}))", left_native, right_native);
    }
    if (op_kind == BinOpKind::kPow) {
        return std::format("pow((double)({}), (double)({}))", left_native, right_native);
    }
    if (op_kind == BinOpKind::kDoubleSlash) {
        if (result_type == T_INT) {
            const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << ntmp << ";\n";
            Out() << GenTab() << std::format("{} = FlFloorDivInt(({}), ({}), &fl_spec_hint);\n", ntmp, left_native, right_native);
            return ntmp;
        }
        return std::format("floor((double)({}) / (double)({}))", left_native, right_native);
    }
    if (op_kind == BinOpKind::kMod) {
        if (result_type == T_INT) {
            const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << ntmp << ";\n";
            Out() << GenTab() << std::format("{{ int64_t __fl_ma = ({}), __fl_mb = ({}); if (__builtin_expect(!!(__fl_mb == 0), 0)) {{ FlRaise(_S, \"modulo by zero\", &fl_spec_hint); {} = 0; }} else if (__builtin_expect(!!(__fl_ma == FL_INT64_MIN && __fl_mb == -1), 0)) {{ {} = 0; }} else {{ int64_t __fl_mr = __fl_ma % __fl_mb; if (__fl_mr != 0 && ((__fl_mr < 0) != (__fl_mb < 0))) __fl_mr += __fl_mb; {} = __fl_mr; }} }}\n", left_native, right_native, ntmp, ntmp, ntmp);
            return ntmp;
        }
        const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
        func_temp_decls_ << "    double " << ntmp << ";\n";
        Out() << GenTab() << std::format("{} = FlModFloat((double)({}), (double)({}));\n", ntmp, left_native, right_native);
        return ntmp;
    }
    if (op_kind == BinOpKind::kBitAnd || op_kind == BinOpKind::kBitOr || op_kind == BinOpKind::kXor || op_kind == BinOpKind::kLeftShift || op_kind == BinOpKind::kRightShift) {
        const auto left_int = to_int_operand(left, left_native);
        const auto right_int = to_int_operand(right, right_native);
        if (op_kind == BinOpKind::kBitAnd) {
            return std::format("(({}) & ({}))", left_int, right_int);
        }
        if (op_kind == BinOpKind::kBitOr) {
            return std::format("(({}) | ({}))", left_int, right_int);
        }
        if (op_kind == BinOpKind::kXor) {
            return std::format("(({}) ^ ({}))", left_int, right_int);
        }
        if (op_kind == BinOpKind::kLeftShift) {
            const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << ntmp << ";\n";
            Out() << GenTab() << std::format("{} = FlLShiftInt(({}), ({}));\n", ntmp, left_int, right_int);
            return ntmp;
        }
        if (op_kind == BinOpKind::kRightShift) {
            const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << ntmp << ";\n";
            Out() << GenTab() << std::format("{} = FlRShiftInt(({}), ({}));\n", ntmp, left_int, right_int);
            return ntmp;
        }
    }
    return "";
}

std::string CGen::CompileNativeCmpBinop(const SyntaxTreeInterfacePtr &left, const SyntaxTreeInterfacePtr &right, BinOpKind op_kind) {
    if (const auto cmp_it = kCmpOpMap.find(op_kind); cmp_it != kCmpOpMap.end()) {
        // Comparison requires numeric operands — consult the snapshot.
        const auto lt = GetType(left);
        if (lt == T_INT || lt == T_FLOAT) {
            const auto rt = GetType(right);
            if (rt == T_INT || rt == T_FLOAT) {
                CodegenSnapshot snap(*this);
                const auto left_native = TryCompileNativeExpr(left);
                if (!left_native.empty()) {
                    if (const auto right_native = TryCompileNativeExpr(right); !right_native.empty()) {
                        const auto native_bool = FormatNativeNumericComparison(left_native, right_native, lt, rt, op_kind);
                        const auto tmp = std::format("flua_op_{}", tmp_var_counter_++);
                        func_temp_decls_ << "    CVar " << tmp << ";\n";
                        Out() << GenTab() << std::format("{} = (CVar){{.type_ = VAR_BOOL, .flag_ = 0, .data_.b = ({})}};\n", tmp, native_bool);
                        snap.Commit();
                        return tmp;
                    }
                }
            }
        }
    }
    return "";
}

std::string CGen::CompileNativeUnop(const SyntaxTreeInterfacePtr &right, UnOpKind op_kind, InferredType result_type) {
    if (op_kind == UnOpKind::kMinus || op_kind == UnOpKind::kBitNot) {
        if (result_type == T_INT || result_type == T_FLOAT) {
            CodegenSnapshot snap(*this);
            try {
                const auto native_expr = CompileRawNativeUnop(right, op_kind, result_type);
                if (!native_expr.empty()) {
                    const auto tmp = std::format("flua_op_{}", tmp_var_counter_++);
                    func_temp_decls_ << "    CVar " << tmp << ";\n";
                    Out() << GenTab() << tmp << " = " << BoxNativeValue(native_expr, result_type) << ";\n";
                    snap.Commit();
                    return tmp;
                }
            } catch (...) {
                return "";
            }
        }
    }
    return "";
}

std::string CGen::CompileRawNativeUnop(const SyntaxTreeInterfacePtr &right, UnOpKind op_kind, InferredType result_type) {
    if (op_kind == UnOpKind::kMinus || op_kind == UnOpKind::kBitNot) {
        if (result_type == T_INT || result_type == T_FLOAT) {
            const auto native_operand = CompileNumericExp(right);
            if (op_kind == UnOpKind::kMinus) {
                if (result_type == T_INT) {
                    return std::format("(int64_t)(0ULL - (uint64_t)({}))", native_operand);
                }
                return std::format("(-({}))", native_operand);
            }
            if (op_kind == UnOpKind::kBitNot) {
                if (result_type == T_FLOAT) {
                    const auto itmp = std::format("flua_native_{}", tmp_var_counter_++);
                    func_temp_decls_ << "    int64_t " << itmp << ";\n";
                    Out() << GenTab() << std::format("{} = FlToIntChecked(({}), &fl_spec_hint);\n", itmp, native_operand);
                    return std::format("(~({}))", itmp);
                }
                return std::format("(~((int64_t)({})))", native_operand);
            }
        }
    }
    return "";
}

// CompileVar —— 变量引用的代码生成
// 生成策略（kSimple 变量）：
// 生成策略（kSimple 变量）：
//   优先级：原生局部变量/参数作用域（RuntimeTypeTracker / GetNativeVarType）
//           > 文件级数值常量（ir().global_const_vars）
//           > 普通 CVar 变量名
//   前两种情形均已知为原生类型（int64_t / double），需装箱为 CVar 字面量后返回，
//   以保证所有调用方获得统一 the CVar 接口；普通 CVar 变量则直接返回变量名。
// kSquare（table[key]）：生成 FlGetTable(table, key) 调用。
// kDot（table.key）：将 key 字符串化后同样生成 FlGetTable 调用。
std::string CGen::CompileVar(const SyntaxTreeInterfacePtr &v) {
    DEBUG_ASSERT(v->Type() == SyntaxTreeType::Var);
    auto v_ptr = std::dynamic_pointer_cast<SyntaxTreeVar>(v);

    DEBUG_ASSERT(v_ptr->GetVarKind() == VarKind::kSimple || v_ptr->GetVarKind() == VarKind::kSquare || v_ptr->GetVarKind() == VarKind::kDot);

    if (const auto var_kind = v_ptr->GetVarKind(); var_kind == VarKind::kSimple) {
        const auto &name = v_ptr->GetName();
        DEBUG_ASSERT(cur_section_ != Section::Globals);

        // 1. 被闭包捕获的局部变量 / 形参 / 嵌套 local function。
        if (const auto it = var_to_def_map_.find(v_ptr.get()); it != var_to_def_map_.end()) {
            VarDef *def = it->second;
            if (def->is_captured) {
                if (const auto box_ptr = CompileUpvaluePointer(def); box_ptr != "0") {
                    return std::format("FlLoadUpvalueBox({})", box_ptr);
                }
            }
        }

        // 2. 没有遮蔽它的局部值时，裸函数名引用文件级函数。
        //    形参、局部变量、嵌套 local function 即使与文件级函数同名，也走下面的局部变量。
        if (!BindsLocalValue(v_ptr.get()) && local_func_names_.contains(name)) {
            const auto &info = local_func_names_.at(name);
            const std::string &csym = info.c_symbol_name.empty() ? name : info.c_symbol_name;
            return std::format("FlMakeClosure0(_S, (void*){}, {}, {})", csym, info.params_count, info.is_vararg ? "true" : "false");
        }

        // 3. Regular native variable checking
        if (const auto native_type = GetNativeVarType(name, v_ptr.get()); native_type != T_DYNAMIC) {
            return BoxNativeValue(VarCIdent(v_ptr.get()), native_type);
        }
        // 文件级数值常量（static const int64_t / double）：装箱为 CVar 后返回。
        if (!BindsLocalValue(v_ptr.get()) && !(repeated_file_underscore_ && name == "_")) {
            if (const auto git = ir().global_const_vars.find(name); git != ir().global_const_vars.end()) {
                if (git->second == T_INT || git->second == T_FLOAT) {
                    return BoxNativeValue(FileCIdent(name), git->second);
                }
            }
        }
        // 拦截 _VERSION 全局常量（编译期替换为 "Fakelua x.y.z"）
        if (!BindsLocalValue(v_ptr.get()) && name == "_VERSION") {
            std::string ver = std::string("Fakelua ") + FAKELUA_VERSION_STRING;
            return std::format("(CVar){{.type_ = VAR_STRINGID, .data_.i = {}}}", StringId(ver));
        }

        // 未声明/未定义的简单变量：Lua 语义中未定义变量求值为 nil。
        // 若直接输出 raw name，当 name 恰好是 C 标准库符号（如 fmod、sin、cos、time 等）时，
        // C 编译器会把它解析为 C 函数指针，作为 CVar 传参时引发类型混淆甚至 crash；
        // 当 name 不是任何 C 符号时则会引起 C 语法/编译错误。
        if (!var_to_def_map_.contains(v_ptr.get()) && !ir().global_const_vars.contains(name) && !global_const_table_vars_.contains(FileCIdent(name)) && !global_const_table_vars_.contains(name)) {
            return (cur_section_ == Section::Globals) ? "(CVar){.type_ = VAR_NIL}" : "kNil";
        }

        return VarCIdent(v_ptr.get());
    } else if (var_kind == VarKind::kSquare) {
        DEBUG_ASSERT(cur_section_ != Section::Globals);
        const auto pe = v_ptr->GetPrefixexp();
        const auto exp = v_ptr->GetExp();
        auto pe_ret = CompilePrefixexp(pe);
        const auto spec_type = GetSpecTypeForVar(pe);

        if (const auto exp_node = std::dynamic_pointer_cast<SyntaxTreeExp>(exp)) {
            // Literal key fast path: classify and dispatch spec vs generic read.
            LiteralKeyInfo info;
            if (ClassifyLiteralKey(exp, info)) {
                if (TryMatchSpecKey(spec_type, info.repr, info.kind)) {
                    const auto c_name = GetSpecFieldCName(spec_type, info.repr, info.kind);
                    return std::format("((({} *)({}).data_.t->spec)->{})", spec_type, pe_ret, c_name);
                }
                switch (info.kind) {
                    case TableKeyKind::kString: {
                        const auto id = StringId(info.repr);
                        return std::format("FlGetTableStrId({}, {}, &fl_spec_hint)", pe_ret, id);
                    }
                    case TableKeyKind::kInt:
                        return std::format("FlGetTableInt({}, {}, &fl_spec_hint)", pe_ret, FormatCInt64Literal(info.int_value));
                    case TableKeyKind::kFloat:
                        return std::format("FlGetTable({}, (CVar){{.type_ = VAR_FLOAT, .data_.f = {}}}, &fl_spec_hint)", pe_ret, FormatCDoubleLiteral(info.float_value));
                    case TableKeyKind::kBool:
                        return std::format("FlGetTable({}, {}, &fl_spec_hint)", pe_ret, info.repr == "true" ? "kTrue" : "kFalse");
                }
            }
        }

        // Integer key fast path: use FlGetTableInt when key is known T_INT.
        if (const auto key_type = GetType(exp); key_type == T_INT) {
            if (const auto native_key = TryCompileNativeExpr(exp); !native_key.empty()) {
                return std::format("FlGetTableInt({}, {}, &fl_spec_hint)", pe_ret, native_key);
            }
        }
        auto exp_ret = CompileExp(exp);
        return std::format("FlGetTable({}, {}, &fl_spec_hint)", pe_ret, exp_ret);
    } else /*if (var_kind == VarKind::kDot)*/ {
        DEBUG_ASSERT(cur_section_ != Section::Globals);
        const auto pe = v_ptr->GetPrefixexp();
        const auto name = v_ptr->GetName();

        // 拦截 math 静态库常量访问 (math.pi / math.huge)
        if (pe && pe->Type() == SyntaxTreeType::PrefixExp) {
            if (const auto pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(pe); pe_ptr && pe_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
                const auto base_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_ptr->GetValue());
                if (base_var && base_var->GetVarKind() == VarKind::kSimple && !var_to_def_map_.contains(base_var.get())) {
                    // 拦截 math 静态库常量访问 (math.pi / math.huge / math.maxinteger / math.mininteger)
                    if (base_var->GetName() == "math") {
                        if (name == "pi") {
                            return "(CVar){.type_ = VAR_FLOAT, .data_.f = 3.14159265358979323846}";
                        }
                        if (name == "huge") {
                            return "(CVar){.type_ = VAR_FLOAT, .data_.f = (1.0 / 0.0)}";
                        }
                        if (name == "maxinteger") {
                            return "(CVar){.type_ = VAR_INT, .data_.i = 9223372036854775807LL}";
                        }
                        if (name == "mininteger") {
                            return "(CVar){.type_ = VAR_INT, .data_.i = (-9223372036854775807LL - 1LL)}";
                        }
                    }
                    // 拦截 string 静态库常量访问 (string.charpattern)
                    if (base_var->GetName() == "string") {
                        if (name == "charpattern") {
                            // Lua 5.4：[\0-\255]，匹配任意单字节（pattern 长度按字节算）。
                            static const std::string kCharPattern = [] {
                                std::string p = "[";
                                p.push_back('\0');
                                p.push_back('-');
                                p.push_back(static_cast<char>(0xFF));
                                p.push_back(']');
                                return p;
                            }();
                            return std::format("(CVar){{.type_ = VAR_STRINGID, .data_.i = {}}}", StringId(kCharPattern));
                        }
                    }
                    // 拦截 utf8 静态库常量访问 (utf8.charpattern)
                    if (base_var->GetName() == "utf8") {
                        if (name == "charpattern") {
                            // Lua 5.4 utf8.charpattern：由原始字节构成的 Lua 模式
                            // [\0-\x7F\xC2-\xF4][\x80-\xBF]*（不能是字面 \xHH，
                            // 那是 ECMAScript 写法，Lua 模式下无效）。
                            static const std::string kUtf8Pattern = [] {
                                std::string p = "[";
                                p.push_back('\0');
                                p.push_back('-');
                                p.push_back(static_cast<char>(0x7F));
                                p.push_back(static_cast<char>(0xC2));
                                p.push_back('-');
                                p.push_back(static_cast<char>(0xF4));
                                p.push_back(']');
                                p.push_back('[');
                                p.push_back(static_cast<char>(0x80));
                                p.push_back('-');
                                p.push_back(static_cast<char>(0xBF));
                                p.push_back(']');
                                p.push_back('*');
                                return p;
                            }();
                            return std::format("(CVar){{.type_ = VAR_STRINGID, .data_.i = {}}}", StringId(kUtf8Pattern));
                        }
                    }
                    // 拦截 io 标准流文件对象访问 (io.stdin / io.stdout / io.stderr)：
                    // Lua 5.4 中它们是文件对象而非函数，编译为对内部取值函数的 0 参调用。
                    if (base_var->GetName() == "io") {
                        if (name == "stdin" || name == "stdout" || name == "stderr") {
                            return std::format("FakeluaCallByName(_S, kFlJitType, \"io.__std_{}\", 0)", name);
                        }
                    }
                }
            }
        }

        auto pe_ret = CompilePrefixexp(pe);

        const auto spec_type = GetSpecTypeForVar(pe);
        if (!spec_type.empty() && IsSpecField(spec_type, name, TableKeyKind::kString)) {
            const auto c_name = GetSpecFieldCName(spec_type, name, TableKeyKind::kString);
            return std::format("((({} *)({}).data_.t->spec)->{})", spec_type, pe_ret, c_name);
        }

        // String constant key fast path: use FlGetTableStrId directly.
        const auto id = StringId(name);
        return std::format("FlGetTableStrId({}, {}, &fl_spec_hint)", pe_ret, id);
    }
}

// ===========================================================================
// 第四部分：类型推断与原生优化辅助
// ===========================================================================

// CompileNumericExp —— 将表达式编译为原生 C 数值字符串
// 与 CompileExp 的区别：
//   CompileExp 始终返回 CVar 类型的表达式（装箱值），
//   CompileNumericExp 返回 int64_t / double 的原生表达式，用于：
//     1. 特化函数体内的算术运算，消除 CVar 装拆箱开销；
//     2. 原生类型 for-loop 的边界/步长计算；
//     3. TryCompileNativeBoolExpr 生成原生 C 比较运算的操作数。
// 失败策略：若无法将表达式编译为原生数值（例如操作数为 T_DYNAMIC 的 CVar），
// 则直接抛出异常；调用方应通过 TryCompileNativeExpr 捕获并回退到 CompileExp。
std::string CGen::CompileNumericExp(const SyntaxTreeInterfacePtr &exp) {
    DEBUG_ASSERT(exp && exp->Type() == SyntaxTreeType::Exp);

    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);

    {
        TableKeyKind kind = TableKeyKind::kInt;
        std::string canonical;
        int64_t int_value = 0;
        double float_value = 0;
        if (ClassifyConstNumberExp(exp, kind, canonical, int_value, float_value)) {
            if (ConstNumberExpIsIntValue(kind, exp)) {
                return FormatCInt64Literal(int_value);
            }
            return FormatCDoubleLiteral(ConstNumberExpToDouble(kind, int_value, float_value, exp));
        }
    }

    if (const auto exp_kind = e->GetExpKind(); exp_kind == ExpKind::kNumber) {
        int64_t ival = 0;
        if (LookupNodeType(e.get()) == T_INT && TryParseLuaIntLiteral(e->ExpValue(), ival)) {
            return FormatCInt64Literal(ival);
        }
        if (LookupNodeType(e.get()) == T_FLOAT) {
            return FormatCDoubleLiteral(ToFloat(e->ExpValue()));
        }
        ThrowSpecMiss("number node is not inferred as numeric", exp);
    } else if (exp_kind == ExpKind::kPrefixExp) {
        const auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
        DEBUG_ASSERT(pe);
        if (pe->GetPrefixKind() == PrefixExpKind::kVar) {
            const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe->GetValue());
            if (!var || var->GetVarKind() != VarKind::kSimple) {
                ThrowSpecMiss("table access cannot be unboxed directly as numeric", exp);
            }
            const auto &vname = var->GetName();
            if (IsTypedNativeVar(vname, var.get())) {
                return VarCIdent(var.get());
            }
            // 文件级数值常量（static const int64_t / double）：直接用名称。
            if (!BindsLocalValue(var.get()) && !(repeated_file_underscore_ && vname == "_")) {
                if (const auto git = ir().global_const_vars.find(vname); git != ir().global_const_vars.end()) {
                    if (git->second == T_INT || git->second == T_FLOAT) {
                        return FileCIdent(vname);
                    }
                }
            }
            std::string cvar_expr = VarCIdent(var.get());
            if (const auto it = var_to_def_map_.find(var.get()); it != var_to_def_map_.end() && it->second->is_captured) {
                ThrowSpecMiss("captured variable cannot be unboxed directly as numeric", exp);
            }
            if (LookupNodeType(e.get()) == T_FLOAT) {
                return std::format("{}.data_.f", cvar_expr);
            }
            if (LookupNodeType(e.get()) == T_INT) {
                return std::format("{}.data_.i", cvar_expr);
            }
            ThrowSpecMiss("variable is not specialized as numeric", exp);
        }
        if (pe->GetPrefixKind() == PrefixExpKind::kExp) {
            return CompileNumericExp(pe->GetValue());
        }
        if (pe->GetPrefixKind() == PrefixExpKind::kFunctionCall) {
            const auto inferred = GetType(exp);
            if (inferred == T_DYNAMIC) {
                ThrowSpecMiss("function call cannot be specialized as numeric", exp);
            }
            if (const auto native_result = TryCompileNativeSpecCallExpr(pe->GetValue()); !native_result.empty()) {
                return native_result;
            }
            ThrowSpecMiss("function call cannot be specialized as numeric", exp);
        }
    } else if (exp_kind == ExpKind::kBinop) {
        const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(e->Op());
        DEBUG_ASSERT(op);
        const auto op_kind = op->GetOpKind();

        if (op_kind == BinOpKind::kAnd) {
            if (!IsNumericInferredType(GetType(e->Left())) || !IsNumericInferredType(GetType(e->Right()))) {
                ThrowSpecMiss("and operand is not numeric", exp);
            }
            CompileNumericExp(e->Left());
            return CompileNumericExp(e->Right());
        }
        if (op_kind == BinOpKind::kOr) {
            // Pattern match Lua ternary: (cond and val1) or val2
            if (e->Left()->Type() == SyntaxTreeType::Exp) {
                if (const auto left_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(e->Left()); left_exp && left_exp->GetExpKind() == ExpKind::kBinop) {
                    if (const auto left_op = std::dynamic_pointer_cast<SyntaxTreeBinop>(left_exp->Op()); left_op && left_op->GetOpKind() == BinOpKind::kAnd) {
                        const auto cond = left_exp->Left();
                        const auto val1 = left_exp->Right();
                        const auto val2 = e->Right();

                        const auto result_type = LookupNodeType(e.get());
                        if ((result_type != T_INT && result_type != T_FLOAT) || !IsNumericInferredType(GetType(val1)) || !IsNumericInferredType(GetType(val2))) {
                            ThrowSpecMiss("ternary branch is not numeric", exp);
                        }

                        const auto cond_bool = TryCompileNativeBoolExpr(cond);
                        const auto cond_str = !cond_bool.empty() ? std::format("({})", cond_bool) : std::format("FlIsTrue({})", CompileExp(cond));

                        const auto result_tmp = std::format("flua_ternary_{}", tmp_var_counter_++);
                        func_temp_decls_ << "    " << SpecReturnCTypeName(result_type) << " " << result_tmp << ";\n";
                        Out() << GenTab() << "if (" << cond_str << ") {\n";
                        cur_tab_++;
                        const auto val1_str = CompileNumericExp(val1);
                        Out() << GenTab() << result_tmp << " = " << val1_str << ";\n";
                        cur_tab_--;
                        Out() << GenTab() << "} else {\n";
                        cur_tab_++;
                        const auto val2_str = CompileNumericExp(val2);
                        Out() << GenTab() << result_tmp << " = " << val2_str << ";\n";
                        cur_tab_--;
                        Out() << GenTab() << "}\n";
                        return result_tmp;
                    }
                }
            }
            if (!IsNumericInferredType(GetType(e->Left())) || !IsNumericInferredType(GetType(e->Right()))) {
                ThrowSpecMiss("or operand is not numeric", exp);
            }
            return CompileNumericExp(e->Left());
        }

        const auto result_type = LookupNodeType(e.get());
        const auto res = CompileRawNativeArithBinop(e->Left(), e->Right(), op_kind, result_type);
        if (!res.empty()) {
            return res;
        }
        ThrowSpecMiss("operator is not supported in numeric specialization", exp);
    } else if (exp_kind == ExpKind::kUnop) {
        const auto op = std::dynamic_pointer_cast<SyntaxTreeUnop>(e->Op());
        DEBUG_ASSERT(op);
        const auto op_kind = op->GetOpKind();
        if (op_kind == UnOpKind::kNumberSign) {
            const auto operand_cvar = CompileExp(e->Right());
            const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << ntmp << ";\n";
            Out() << GenTab() << std::format("{} = FlLenInt(({}), &fl_spec_hint);\n", ntmp, operand_cvar);
            return ntmp;
        }
        const auto rt = GetType(e->Right());
        const auto res = CompileRawNativeUnop(e->Right(), op_kind, rt);
        if (!res.empty()) {
            return res;
        }
        if (op_kind == UnOpKind::kBitNot) {
            ThrowSpecMiss("bitwise operand is not numeric", e->Right());
        }
        ThrowSpecMiss("unary operator is not supported in numeric specialization", exp);
    }

    ThrowSpecMiss("unsupported numeric-specialized expression", exp);
}

// TryCompileNativeSpecCallExpr —— 将调用特化函数的结果编译为原生数值临时变量
// 用途：在 CompileNumericExp 遇到函数调用（kPrefixExp → kFunctionCall）时，
// 若被调函数有数学参数且该特化版本返回原生数值类型（T_INT/T_FLOAT），则：
//   1. 计算 bitmask（通过 TryInferMathCallSpec）；
//   2. 将每个数学参数实参编译为原生表达式；
//   3. 发出对应特化函数的直接调用（避免 CVar 装拆箱），
//      结果存入原生类型临时变量并返回其名称。
// 与 CompileFunctioncall 的区别：
//   - CompileFunctioncall 返回 CVar 类型的结果（已装箱）；
//   - TryCompileNativeSpecCallExpr 返回 int64_t/double 的原生结果，
//     可直接参与后续原生算术运算。
std::string CGen::TryCompileNativeSpecCallExpr(const SyntaxTreeInterfacePtr &functioncall_node) {
    const auto fc = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(functioncall_node);
    if (!fc) {
        return {};
    }
    const auto args_node = fc->Args();
    if (!args_node) {
        return {};
    }
    const auto args_ptr = std::dynamic_pointer_cast<SyntaxTreeArgs>(args_node);
    if (!args_ptr || args_ptr->GetArgsKind() != ArgsKind::kExpList) {
        return {};
    }
    // 同样只支持 callee(args)：方法调用/对调用结果再调用/成员调用的被调者不是简单变量名，
    // 必须提前返回，否则会在空指针上取名字（Release 下 DEBUG_ASSERT 被编译掉）。
    if (!fc->Name().empty()) {
        return {};
    }
    const auto callee_pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(fc->prefixexp());
    if (!callee_pe || callee_pe->GetPrefixKind() != PrefixExpKind::kVar) {
        return {};
    }
    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(callee_pe->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kSimple) {
        return {};
    }
    if (BindsLocalValue(callee_var.get())) {
        return {};
    }
    const auto &callee_name = callee_var->GetName();
    const auto fn_it = local_func_names_.find(callee_name);
    if (fn_it == local_func_names_.end() || fn_it->second.is_vararg) {
        return {};
    }
    if (!ir().math_param_positions.contains(callee_name)) {
        return {};
    }
    const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(args_ptr->Explist());
    DEBUG_ASSERT(explist_ptr);
    const auto &raw_args = explist_ptr->Exps();
    if (static_cast<int>(raw_args.size()) != fn_it->second.params_count) {
        return {};
    }
    if (!raw_args.empty()) {
        const bool last_is_func = ar().function_call_exps.contains(raw_args.back().get());
        const std::string last_callee = (last_is_func && ar().callee_names.contains(raw_args.back().get())) ? ar().callee_names.at(raw_args.back().get()) : "";
        const bool is_last_single_return = !last_callee.empty() && ar().function_max_returns.contains(last_callee) && ar().function_max_returns.at(last_callee) == 1;
        if ((last_is_func && !is_last_single_return) || IsVarargExp(raw_args.back())) {
            return {};
        }
    }

    int bitmask = 0;
    if (!TryInferMathCallBitmask(callee_name, raw_args, bitmask)) {
        return {};
    }
    const InferredType spec_ret = GetSpecReturnType(callee_name, bitmask);
    if (spec_ret != T_INT && spec_ret != T_FLOAT) {
        return {};
    }

    const auto &math_params = ir().math_param_positions.at(callee_name);
    const std::unordered_set<int> math_param_set(math_params.begin(), math_params.end());

    CodegenSnapshot snap(*this);
    const auto spec_name = SpecFuncName(LookupFuncCName(callee_name), math_params, bitmask);
    std::string call = spec_name + "(";
    for (int i = 0; i < static_cast<int>(raw_args.size()); ++i) {
        if (i > 0) {
            call += ", ";
        }
        if (math_param_set.contains(i)) {
            const auto native_expr = TryCompileNativeExpr(raw_args[static_cast<size_t>(i)]);
            if (native_expr.empty()) {
                return {};
            }
            call += native_expr;
        } else {
            call += CompileExp(raw_args[static_cast<size_t>(i)]);
        }
    }
    call += ")";

    const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
    func_temp_decls_ << "    " << SpecReturnCTypeName(spec_ret) << " " << ntmp << ";\n";
    Out() << GenTab() << ntmp << " = " << call << ";\n";
    snap.Commit();
    return ntmp;
}

// CompileFunctioncall —— 函数调用的代码生成
// 生成策略（按优先级）：
//   1. 特化直接调用（fast path）：
//      若被调函数是同文件的数学函数（math_param_positions_ 中存在），
//      且所有数学参数实参的类型均已知（TryInferMathCallBitmask 成功），
//      则尝试将数学参数编译为原生表达式（TryCompileNativeExpr），
//      并发出对应特化函数（SpecFuncName）的直接调用，避免走 CVar 入口分发器，
//      消除运行时类型检查和分发开销。若特化函数返回原生类型，则装箱后存入 CVar tmp。
//   2. 普通路径（slow path）：
//      将所有参数编译为 CVar，然后发出函数名(arg0, arg1, ...) 调用。
//      - 同文件的普通函数：直接调用（local_func_names_ 中存在）。
//      - 跨文件/内置函数：通过 FakeluaCallByName 动态分发（带字符串函数名）。
//      - 特殊内置宏（FAKELUA_SET_TABLE）：生成 FlSetTable 调用。
// 返回值：CVar 类型的临时变量名，供调用方（CompileExp/CompileNumericExp）使用。
std::string CGen::CompileFunctioncall(const SyntaxTreeInterfacePtr &functioncall) {
    DEBUG_ASSERT(cur_section_ != Section::Globals);

    DEBUG_ASSERT(functioncall->Type() == SyntaxTreeType::FunctionCall);
    const auto fc = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(functioncall);

    const auto args_node = fc->Args();
    DEBUG_ASSERT(args_node->Type() == SyntaxTreeType::Args);
    const auto args_ptr = std::dynamic_pointer_cast<SyntaxTreeArgs>(args_node);
    const auto args_kind = args_ptr->GetArgsKind();

    const auto pe_pre = fc->prefixexp();
    DEBUG_ASSERT(pe_pre->Type() == SyntaxTreeType::PrefixExp);
    const auto pe_pre_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(pe_pre);

    if (auto result = TryCompileBuiltinMathCall(fc, args_ptr, pe_pre_ptr); !result.empty()) {
        return result;
    }

    if (auto result = TryCompileBuiltinTableCall(fc, args_ptr, pe_pre_ptr); !result.empty()) {
        return result;
    }

    if (auto result = TryCompileBuiltinStringCall(fc, args_ptr, pe_pre_ptr); !result.empty()) {
        return result;
    }

    if (auto result = TryCompileBuiltinLogCall(fc, args_ptr, pe_pre_ptr); !result.empty()) {
        return result;
    }

    if (auto result = TryCompileBuiltinBasicCall(fc, args_ptr, pe_pre_ptr); !result.empty()) {
        return result;
    }

    if (auto result = TryCompileSpecDirectCall(fc, args_ptr, pe_pre_ptr); !result.empty()) {
        return result;
    }

    if (auto result = TryCompileSetTableCall(fc, args_ptr, pe_pre_ptr); !result.empty()) {
        return result;
    }

    std::vector<std::string> compiled_args;
    bool has_expansion = false;
    std::string expansion_tmp;
    int expansion_start_idx = 0;

    std::string func_name;
    const SyntaxTreeVar *var_ptr = nullptr;
    ResolveCalleeName(pe_pre_ptr, func_name, var_ptr);
    std::shared_ptr<SyntaxTreeVar> var;
    if (pe_pre_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
        var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
    }

    std::string method_obj_tmp;
    if (!fc->Name().empty()) {
        // Lua：先求 prefix（接收者），再求参数。obj():f(arg()) 必须先跑 obj()。
        std::string obj_expr = var ? CompileVar(var) : CompilePrefixexp(pe_pre_ptr);
        method_obj_tmp = std::format("flua_obj_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << method_obj_tmp << ";\n";
        Out() << GenTab() << method_obj_tmp << " = " << obj_expr << ";\n";
    }

    CompileCallArgs(args_ptr, args_kind, compiled_args, has_expansion, expansion_tmp, expansion_start_idx);

    if (!func_name.empty() && func_name == "FAKELUA_SET_TABLE") {
        if (compiled_args.size() != 3) {
            ThrowError("FAKELUA_SET_TABLE expects exactly 3 arguments", functioncall);
        }
        ThrowError("FAKELUA_SET_TABLE should have been handled by early fast path", functioncall);
        return "";
    }

    std::string call_expr;
    bool is_local_callee = BindsLocalValue(var_ptr);

    if (!is_local_callee && local_func_names_.contains(func_name)) {
        const auto &info = local_func_names_.at(func_name);
        if (!info.is_vararg && !has_expansion) {
            if (static_cast<int>(compiled_args.size()) != info.params_count) {
                ThrowError(std::format("wrong number of arguments to '{}': expected {}, got {}", func_name, info.params_count, compiled_args.size()), functioncall);
            }
        }
        if (!info.is_vararg && has_expansion) {
            int expanded_count = static_cast<int>(compiled_args.size()) + (info.params_count - expansion_start_idx);
            if (expanded_count != info.params_count) {
                ThrowError(std::format("wrong number of arguments to '{}': expected {}, got {}", func_name, info.params_count, expanded_count), functioncall);
            }
        }
    }

    if (local_func_names_.contains(func_name) && !is_local_callee) {
        call_expr = BuildLocalFunctionCall(func_name, compiled_args, has_expansion, expansion_tmp, expansion_start_idx);
    } else if (!fc->Name().empty()) {
        call_expr = BuildMethodCall(fc, pe_pre_ptr, method_obj_tmp, compiled_args, has_expansion, expansion_tmp);
    } else {
        call_expr = BuildDynamicCall(func_name, pe_pre, pe_pre_ptr, var, compiled_args, has_expansion, expansion_tmp, is_local_callee);
    }
    const auto tmp = std::format("flua_call_{}", tmp_var_counter_++);
    func_temp_decls_ << "    " << "CVar " << tmp << ";\n";
    Out() << GenTab() << tmp << " = " << call_expr << ";\n";
    if (cur_stmt_node_ != nullptr) {
        EmitLuaLine(cur_stmt_node_);
    }

    return tmp;
}

std::string CGen::TryCompileBuiltinMathCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr,
                                            const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr) {
    if (pe_pre_ptr->GetPrefixKind() != PrefixExpKind::kVar || args_ptr->GetArgsKind() != ArgsKind::kExpList) {
        return {};
    }
    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kDot) {
        return {};
    }
    const auto prefix_pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(callee_var->GetPrefixexp());
    if (!prefix_pe || prefix_pe->GetPrefixKind() != PrefixExpKind::kVar) {
        return {};
    }
    const auto prefix_var = std::dynamic_pointer_cast<SyntaxTreeVar>(prefix_pe->GetValue());
    if (!prefix_var || prefix_var->GetVarKind() != VarKind::kSimple || prefix_var->GetName() != "math") {
        return {};
    }

    const std::string method_name = callee_var->GetName();
    const auto explist_arg = args_ptr->Explist();
    const auto explist_arg_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist_arg);
    const auto &raw_args = explist_arg_ptr->Exps();

    static const std::unordered_set<std::string> math_builtins = {"abs",   "floor", "ceil", "max",   "min",  "sqrt", "sin",  "cos",  "tan",  "pow",  "deg",  "rad",   "random", "randomseed", "modf",
                                                                  "frexp", "exp",   "log",  "log10", "asin", "acos", "atan", "sinh", "cosh", "tanh", "fmod", "ldexp", "type",   "tointeger",  "ult"};

    if (!math_builtins.contains(method_name)) {
        return {};
    }
    if (var_to_def_map_.contains(prefix_var.get())) {
        return {};
    }
    if (!raw_args.empty() && (IsFunctionCallExp(raw_args.back()) || IsVarargExp(raw_args.back()))) {
        return {};
    }

    const auto tmp = std::format("flua_call_{}", tmp_var_counter_++);
    func_temp_decls_ << "    CVar " << tmp << ";\n";

    // 单参数数学函数的内联发射：参数为 INT/FLOAT 时直接调用原生 C 函数，其余类型
    // （数字字符串需转换、bool/table 需报错）回退到注册的 math.* native 实现，
    // 以保证内联路径与 native 路径语义完全一致。
    const auto EmitGuardedUnary = [&](const char *c_func, const std::string &lua_name) {
        const std::string arg = CompileExp(raw_args[0]);
        // 先绑定到临时变量：CompileExp 可能返回复合字面量 (CVar){.type_ = ..., .data_.i = ...}，
        // 其中的逗号会被预处理器当成 LIKELY 的参数分隔符（大括号不构成嵌套）。顺带避免重复求值。
        const auto arg_tmp = std::format("flua_marg_{}", tmp_var_counter_++);
        const auto val_tmp = std::format("flua_val_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        func_temp_decls_ << "    double " << val_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT || " << arg_tmp << ".type_ == VAR_FLOAT), 1)) {\n";
        Out() << GenTab() << "    " << val_tmp << " = (" << arg_tmp << ".type_ == VAR_INT ? (double)" << arg_tmp << ".data_.i : " << arg_tmp << ".data_.f);\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .data_.f = " << c_func << "(" << val_tmp << ")};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math." << lua_name << "\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
    };

    // 多参数变体不做内联，直接转发给 native 实现（调用频度低，且可变参语义更复杂）。
    const auto EmitNativeCall = [&](const std::string &lua_name) {
        std::vector<std::string> compiled;
        compiled.reserve(raw_args.size());
        for (const auto &raw_arg: raw_args) {
            compiled.push_back(CompileExp(raw_arg));
        }
        Out() << GenTab() << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math." << lua_name << "\", " << compiled.size();
        for (const auto &c: compiled) {
            Out() << ", " << c;
        }
        Out() << ");\n";
    };
    const auto MaterializeArg = [&](const SyntaxTreeInterfacePtr &raw_arg) {
        const std::string expr = CompileExp(raw_arg);
        const auto arg_tmp = std::format("flua_math_arg_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << expr << ";\n";
        return arg_tmp;
    };

    if (method_name == "abs" && raw_args.size() == 1) {
        std::string arg = MaterializeArg(raw_args[0]);
        // Lua 5.4：负数用无符号减法回绕，math.abs(mininteger) 仍是 integer.
        Out() << GenTab() << "if (" << arg << ".type_ == VAR_INT) { ";
        Out() << "int64_t __fl_abs = " << arg << ".data_.i; if (__fl_abs < 0) __fl_abs = (int64_t)(0ull - (uint64_t)__fl_abs); ";
        Out() << tmp << " = (CVar){.type_ = VAR_INT, .data_.i = __fl_abs}; } ";
        Out() << "else if (" << arg << ".type_ == VAR_FLOAT) { " << tmp << " = (CVar){.type_ = VAR_FLOAT, .data_.f = fabs(" << arg << ".data_.f)}; } ";
        Out() << "else { " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.abs\", 1, " << arg << "); }\n";
        return tmp;
    }
    if (method_name == "floor" && raw_args.size() == 1) {
        std::string arg = MaterializeArg(raw_args[0]);
        // 数值走共享的 FlMathFloor（pushnumint 规则）；数字串等其它类型回退 native
        Out() << GenTab() << tmp << " = ((" << arg << ".type_ == VAR_INT || " << arg << ".type_ == VAR_FLOAT) ? FlMathFloor(" << arg
              << ") : FakeluaCallByName(_S, kFlJitType, \"math.floor\", 1, " << arg << "));\n";
        return tmp;
    }
    if (method_name == "ceil" && raw_args.size() == 1) {
        std::string arg = MaterializeArg(raw_args[0]);
        Out() << GenTab() << tmp << " = ((" << arg << ".type_ == VAR_INT || " << arg << ".type_ == VAR_FLOAT) ? FlMathCeil(" << arg << ") : FakeluaCallByName(_S, kFlJitType, \"math.ceil\", 1, "
              << arg << "));\n";
        return tmp;
    }
    if (method_name == "max" && raw_args.size() == 2) {
        std::string arg1 = MaterializeArg(raw_args[0]);
        std::string arg2 = MaterializeArg(raw_args[1]);
        const auto cond_tmp = std::format("flua_cmp_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << cond_tmp << ";\n";
        Out() << GenTab() << cond_tmp << " = FlOpGe((" << arg1 << "), (" << arg2 << "), &fl_spec_hint);\n";
        Out() << GenTab() << tmp << " = (" << cond_tmp << ".data_.b ? (" << arg1 << ") : (" << arg2 << "));\n";
        return tmp;
    }
    if (method_name == "min" && raw_args.size() == 2) {
        std::string arg1 = MaterializeArg(raw_args[0]);
        std::string arg2 = MaterializeArg(raw_args[1]);
        const auto cond_tmp = std::format("flua_cmp_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << cond_tmp << ";\n";
        Out() << GenTab() << cond_tmp << " = FlOpLe((" << arg1 << "), (" << arg2 << "), &fl_spec_hint);\n";
        Out() << GenTab() << tmp << " = (" << cond_tmp << ".data_.b ? (" << arg1 << ") : (" << arg2 << "));\n";
        return tmp;
    }
    if (method_name == "sqrt" && raw_args.size() == 1) {
        EmitGuardedUnary("sqrt", method_name);
        return tmp;
    }
    if (method_name == "sin" && raw_args.size() == 1) {
        EmitGuardedUnary("sin", method_name);
        return tmp;
    }
    if (method_name == "cos" && raw_args.size() == 1) {
        EmitGuardedUnary("cos", method_name);
        return tmp;
    }
    if (method_name == "tan" && raw_args.size() == 1) {
        EmitGuardedUnary("tan", method_name);
        return tmp;
    }
    if (method_name == "pow" && raw_args.size() >= 2) {
        std::string arg1 = CompileExp(raw_args[0]);
        std::string arg2 = CompileExp(raw_args[1]);
        const auto a1_tmp = std::format("flua_pow_a_{}", tmp_var_counter_++);
        const auto a2_tmp = std::format("flua_pow_b_{}", tmp_var_counter_++);
        const auto val1_tmp = std::format("flua_val_{}", tmp_var_counter_++);
        const auto val2_tmp = std::format("flua_val_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << a1_tmp << ";\n";
        func_temp_decls_ << "    CVar " << a2_tmp << ";\n";
        func_temp_decls_ << "    double " << val1_tmp << ";\n";
        func_temp_decls_ << "    double " << val2_tmp << ";\n";
        Out() << GenTab() << a1_tmp << " = " << arg1 << ";\n";
        Out() << GenTab() << a2_tmp << " = " << arg2 << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!((" << a1_tmp << ".type_ == VAR_INT || " << a1_tmp << ".type_ == VAR_FLOAT) && " << "(" << a2_tmp << ".type_ == VAR_INT || " << a2_tmp
              << ".type_ == VAR_FLOAT)), 1)) {\n";
        Out() << GenTab() << "    " << val1_tmp << " = (" << a1_tmp << ".type_ == VAR_INT ? (double)" << a1_tmp << ".data_.i : " << a1_tmp << ".data_.f);\n";
        Out() << GenTab() << "    " << val2_tmp << " = (" << a2_tmp << ".type_ == VAR_INT ? (double)" << a2_tmp << ".data_.i : " << a2_tmp << ".data_.f);\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .data_.f = pow(" << val1_tmp << ", " << val2_tmp << ")};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.pow\", 2, " << a1_tmp << ", " << a2_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "asin" && raw_args.size() == 1) {
        EmitGuardedUnary("asin", method_name);
        return tmp;
    }
    if (method_name == "acos" && raw_args.size() == 1) {
        EmitGuardedUnary("acos", method_name);
        return tmp;
    }
    if (method_name == "atan" && !raw_args.empty()) {
        if (raw_args.size() == 1) {
            EmitGuardedUnary("atan", method_name);
        } else {
            EmitNativeCall(method_name);
        }
        return tmp;
    }
    if (method_name == "exp" && raw_args.size() == 1) {
        EmitGuardedUnary("exp", method_name);
        return tmp;
    }
    if (method_name == "log" && !raw_args.empty()) {
        if (raw_args.size() == 1) {
            EmitGuardedUnary("log", method_name);
        } else {
            EmitNativeCall(method_name);
        }
        return tmp;
    }
    if (method_name == "log10" && raw_args.size() == 1) {
        EmitGuardedUnary("log10", method_name);
        return tmp;
    }
    if (method_name == "sinh" && raw_args.size() == 1) {
        EmitGuardedUnary("sinh", method_name);
        return tmp;
    }
    if (method_name == "cosh" && raw_args.size() == 1) {
        EmitGuardedUnary("cosh", method_name);
        return tmp;
    }
    if (method_name == "tanh" && raw_args.size() == 1) {
        EmitGuardedUnary("tanh", method_name);
        return tmp;
    }
    if (method_name == "fmod" && raw_args.size() >= 2) {
        std::string arg1 = CompileExp(raw_args[0]);
        std::string arg2 = CompileExp(raw_args[1]);
        const auto a1_tmp = std::format("flua_fmod_a_{}", tmp_var_counter_++);
        const auto a2_tmp = std::format("flua_fmod_b_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << a1_tmp << ";\n";
        func_temp_decls_ << "    CVar " << a2_tmp << ";\n";
        Out() << GenTab() << a1_tmp << " = " << arg1 << ";\n";
        Out() << GenTab() << a2_tmp << " = " << arg2 << ";\n";
        // 整数对/含浮点的区分与除零报错全部在 FlMathFmod 内，与 native 同一实现
        Out() << GenTab() << "if (__builtin_expect(!!((" << a1_tmp << ".type_ == VAR_INT || " << a1_tmp << ".type_ == VAR_FLOAT) && "
              << "(" << a2_tmp << ".type_ == VAR_INT || " << a2_tmp << ".type_ == VAR_FLOAT)), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = FlMathFmod(" << a1_tmp << ", " << a2_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.fmod\", 2, " << a1_tmp << ", " << a2_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "ldexp" && raw_args.size() >= 2) {
        std::string arg1 = CompileExp(raw_args[0]);
        std::string arg2 = CompileExp(raw_args[1]);
        const auto a1_tmp = std::format("flua_ld_a_{}", tmp_var_counter_++);
        const auto a2_tmp = std::format("flua_ld_e_{}", tmp_var_counter_++);
        const auto val1_tmp = std::format("flua_val_{}", tmp_var_counter_++);
        const auto exp_tmp = std::format("flua_exp_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << a1_tmp << ";\n";
        func_temp_decls_ << "    CVar " << a2_tmp << ";\n";
        func_temp_decls_ << "    double " << val1_tmp << ";\n";
        func_temp_decls_ << "    int64_t " << exp_tmp << ";\n";
        Out() << GenTab() << a1_tmp << " = " << arg1 << ";\n";
        Out() << GenTab() << a2_tmp << " = " << arg2 << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!((" << a1_tmp << ".type_ == VAR_INT || " << a1_tmp << ".type_ == VAR_FLOAT) && " << "(" << a2_tmp << ".type_ == VAR_INT || " << a2_tmp
              << ".type_ == VAR_FLOAT)), 1)) {\n";
        Out() << GenTab() << "    " << val1_tmp << " = (" << a1_tmp << ".type_ == VAR_INT ? (double)" << a1_tmp << ".data_.i : " << a1_tmp << ".data_.f);\n";
        Out() << GenTab() << "    if (" << a2_tmp << ".type_ == VAR_INT) { " << exp_tmp << " = " << a2_tmp << ".data_.i; } ";
        Out() << "else { " << exp_tmp << " = FlToIntChecked(" << a2_tmp << ".data_.f, &fl_spec_hint); }\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .data_.f = FlMathLdexp(" << val1_tmp << ", " << exp_tmp << ")};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.ldexp\", 2, " << a1_tmp << ", " << a2_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "type" && raw_args.size() == 1) {
        // INT/FLOAT 快路径；其余（含数字字符串）与 Lua 一致返回 nil。
        std::string arg = MaterializeArg(raw_args[0]);
        Out() << GenTab() << "if (" << arg << ".type_ == VAR_INT) { " << tmp << " = (CVar){.type_ = VAR_STRINGID, .data_.i = " << StringId("integer") << "}; } ";
        Out() << "else if (" << arg << ".type_ == VAR_FLOAT) { " << tmp << " = (CVar){.type_ = VAR_STRINGID, .data_.i = " << StringId("float") << "}; } ";
        Out() << "else { " << tmp << " = kNil; }\n";
        return tmp;
    }
    if (method_name == "tointeger" && raw_args.size() == 1) {
        // INT/FLOAT 快路径；字符串转换与 bool/table 报错走 native，保持与标准库一致。
        std::string arg = MaterializeArg(raw_args[0]);
        const auto iv_tmp = std::format("flua_toi_{}", tmp_var_counter_++);
        func_temp_decls_ << "    int64_t " << iv_tmp << ";\n";
        Out() << GenTab() << "if (" << arg << ".type_ == VAR_INT) { " << tmp << " = " << arg << "; } ";
        Out() << "else if (" << arg << ".type_ == VAR_FLOAT && FlDoubleFitsInt64(" << arg << ".data_.f, &" << iv_tmp << ")) { ";
        Out() << tmp << " = (CVar){.type_ = VAR_INT, .data_.i = " << iv_tmp << "}; } ";
        Out() << "else { " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.tointeger\", 1, " << arg << "); }\n";
        return tmp;
    }
    if (method_name == "ult" && raw_args.size() >= 2) {
        std::string arg1 = CompileExp(raw_args[0]);
        std::string arg2 = CompileExp(raw_args[1]);
        const auto a_tmp = std::format("flua_ult_a_{}", tmp_var_counter_++);
        const auto b_tmp = std::format("flua_ult_b_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << a_tmp << ";\n";
        func_temp_decls_ << "    CVar " << b_tmp << ";\n";
        Out() << GenTab() << a_tmp << " = " << arg1 << ";\n";
        Out() << GenTab() << b_tmp << " = " << arg2 << ";\n";
        // 未检查类型时 .data_.i 会读到 float/string 的 union 位型。非 INT 走 native CheckIntegerArg。
        Out() << GenTab() << "if (__builtin_expect(!!(" << a_tmp << ".type_ == VAR_INT && " << b_tmp << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_BOOL, .data_.b = ((uint64_t)" << a_tmp << ".data_.i < (uint64_t)" << b_tmp << ".data_.i)};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.ult\", 2, " << a_tmp << ", " << b_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "deg" && raw_args.size() == 1) {
        std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_deg_{}", tmp_var_counter_++);
        const auto val_tmp = std::format("flua_val_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        func_temp_decls_ << "    double " << val_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT || " << arg_tmp << ".type_ == VAR_FLOAT), 1)) {\n";
        Out() << GenTab() << "    " << val_tmp << " = (" << arg_tmp << ".type_ == VAR_INT ? (double)" << arg_tmp << ".data_.i : " << arg_tmp << ".data_.f);\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .data_.f = " << val_tmp << " * (180.0 / 3.14159265358979323846)};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.deg\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "rad" && raw_args.size() == 1) {
        std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_rad_{}", tmp_var_counter_++);
        const auto val_tmp = std::format("flua_val_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        func_temp_decls_ << "    double " << val_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT || " << arg_tmp << ".type_ == VAR_FLOAT), 1)) {\n";
        Out() << GenTab() << "    " << val_tmp << " = (" << arg_tmp << ".type_ == VAR_INT ? (double)" << arg_tmp << ".data_.i : " << arg_tmp << ".data_.f);\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_FLOAT, .data_.f = " << val_tmp << " * (3.14159265358979323846 / 180.0)};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.rad\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "random") {
        if (raw_args.empty()) {
            Out() << GenTab() << tmp << " = (CVar){.type_ = VAR_FLOAT, .data_.f = (double)rand() / ((double)FL_RAND_MAX + 1.0)};\n";
        } else if (raw_args.size() == 1) {
            std::string arg = CompileExp(raw_args[0]);
            const auto a_tmp = std::format("flua_rnd_a_{}", tmp_var_counter_++);
            const auto val_tmp = std::format("flua_val_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << a_tmp << ";\n";
            func_temp_decls_ << "    int64_t " << val_tmp << ";\n";
            Out() << GenTab() << a_tmp << " = " << arg << ";\n";
            Out() << GenTab() << "if (" << a_tmp << ".type_ == VAR_INT || " << a_tmp << ".type_ == VAR_FLOAT) {\n";
            Out() << GenTab() << "if (" << a_tmp << ".type_ == VAR_INT) { " << val_tmp << " = " << a_tmp << ".data_.i; } ";
            Out() << "else if (" << a_tmp << ".type_ == VAR_FLOAT) { " << val_tmp << " = FlToIntChecked(" << a_tmp << ".data_.f, &fl_spec_hint); } ";
            Out() << "\n";
            // 与 Lua 5.4 对齐：
            //   random(0)  -> 全范围随机整数（拼 4 个 rand 填满 64 位，跨平台一致）
            //   random(<0) -> 抛异常 "interval is empty"
            //   random(>=1)-> [1, n]
            const auto rv_tmp = std::format("flua_rv_{}", tmp_var_counter_++);
            func_temp_decls_ << "    uint64_t " << rv_tmp << ";\n";
            Out() << GenTab() << "if (" << val_tmp << " == 0) { ";
            Out() << rv_tmp << " = (uint64_t)FlRandomInt64(); ";
            Out() << tmp << " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)" << rv_tmp << "}; }\n";
            Out() << GenTab() << "else if (" << val_tmp << " < 0) { ";
            Out() << "FlRaise(_S, \"bad argument #1 to 'math.random' (interval is empty)\", &fl_spec_hint); }\n";
            Out() << GenTab() << "else { " << tmp << " = (CVar){.type_ = VAR_INT, .data_.i = 1 + (rand() % " << val_tmp << ")}; }\n";
            Out() << GenTab() << "} else { " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.random\", 1, " << a_tmp << "); }\n";
        } else {
            std::string arg1 = CompileExp(raw_args[0]);
            std::string arg2 = CompileExp(raw_args[1]);
            const auto a1_tmp = std::format("flua_rnd_a_{}", tmp_var_counter_++);
            const auto a2_tmp = std::format("flua_rnd_b_{}", tmp_var_counter_++);
            const auto val1_tmp = std::format("flua_val_{}", tmp_var_counter_++);
            const auto val2_tmp = std::format("flua_val_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << a1_tmp << ";\n";
            func_temp_decls_ << "    CVar " << a2_tmp << ";\n";
            func_temp_decls_ << "    int64_t " << val1_tmp << ";\n";
            func_temp_decls_ << "    int64_t " << val2_tmp << ";\n";
            Out() << GenTab() << a1_tmp << " = " << arg1 << ";\n";
            Out() << GenTab() << a2_tmp << " = " << arg2 << ";\n";
            Out() << GenTab() << "if ((" << a1_tmp << ".type_ == VAR_INT || " << a1_tmp << ".type_ == VAR_FLOAT) && (" << a2_tmp << ".type_ == VAR_INT || " << a2_tmp << ".type_ == VAR_FLOAT)) {\n";
            Out() << GenTab() << "if (" << a1_tmp << ".type_ == VAR_INT) { " << val1_tmp << " = " << a1_tmp << ".data_.i; } ";
            Out() << "else if (" << a1_tmp << ".type_ == VAR_FLOAT) { " << val1_tmp << " = FlToIntChecked(" << a1_tmp << ".data_.f, &fl_spec_hint); } ";
            Out() << GenTab() << "if (" << a2_tmp << ".type_ == VAR_INT) { " << val2_tmp << " = " << a2_tmp << ".data_.i; } ";
            Out() << "else if (" << a2_tmp << ".type_ == VAR_FLOAT) { " << val2_tmp << " = FlToIntChecked(" << a2_tmp << ".data_.f, &fl_spec_hint); } ";
            Out() << "\n";
            // 与 Lua 5.4 对齐：
            //   l > u -> 抛异常 "interval is empty"
            //   l == u -> 返回 l
            //   l < u -> 无符号求 range 避免溢出，用 64 位随机数取模
            const auto range_tmp = std::format("flua_range_{}", tmp_var_counter_++);
            const auto rv_tmp = std::format("flua_rv_{}", tmp_var_counter_++);
            func_temp_decls_ << "    uint64_t " << range_tmp << ";\n";
            func_temp_decls_ << "    uint64_t " << rv_tmp << ";\n";
            Out() << GenTab() << "if (" << val1_tmp << " > " << val2_tmp << ") { ";
            Out() << "FlRaise(_S, \"bad argument #1 to 'math.random' (interval is empty)\", &fl_spec_hint); }\n";
            Out() << GenTab() << "else if (" << val1_tmp << " == " << val2_tmp << ") { ";
            Out() << tmp << " = (CVar){.type_ = VAR_INT, .data_.i = " << val1_tmp << "}; }\n";
            Out() << GenTab() << "else { ";
            Out() << range_tmp << " = (uint64_t)" << val2_tmp << " - (uint64_t)" << val1_tmp << " + 1; ";
            Out() << "if (" << range_tmp << " == 0) { " << tmp << " = (CVar){.type_ = VAR_INT, .data_.i = FlRandomInt64()}; } ";
            Out() << "else { " << rv_tmp << " = ((uint64_t)rand() << 32) | (uint64_t)rand(); ";
            Out() << tmp << " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)((uint64_t)" << val1_tmp << " + (" << rv_tmp << " % " << range_tmp << "))}; } }\n";
            Out() << GenTab() << "} else { " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.random\", 2, " << a1_tmp << ", " << a2_tmp << "); }\n";
        }
        return tmp;
    }
    if (method_name == "randomseed") {
        if (raw_args.empty()) {
            Out() << GenTab() << "srand((unsigned int)time(0));\n";
            Out() << GenTab() << tmp << " = kNil;\n";
        } else {
            std::string arg = CompileExp(raw_args[0]);
            const auto arg_tmp = std::format("flua_rseed_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
            Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
            // 只内联 INT。Float 的 NaN/Inf/2^63 强转 unsigned 是 UB，交给 native。
            Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT), 1)) {\n";
            Out() << GenTab() << "    srand((unsigned int)" << arg_tmp << ".data_.i);\n";
            Out() << GenTab() << "    " << tmp << " = kNil;\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.randomseed\", 1, " << arg_tmp << ");\n";
            Out() << GenTab() << "}\n";
        }
        return tmp;
    }
    if (method_name == "modf" && raw_args.size() == 1) {
        std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_modf_a_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT || " << arg_tmp << ".type_ == VAR_FLOAT), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = FlMathModf(" << arg_tmp << ");\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.modf\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "frexp" && raw_args.size() == 1) {
        std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_frexp_a_{}", tmp_var_counter_++);
        const auto exp_tmp = std::format("flua_exp_{}", tmp_var_counter_++);
        const auto frac_tmp = std::format("flua_frac_{}", tmp_var_counter_++);
        const auto val_tmp = std::format("flua_val_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        func_temp_decls_ << "    int " << exp_tmp << " = 0;\n";
        func_temp_decls_ << "    double " << frac_tmp << ";\n";
        func_temp_decls_ << "    double " << val_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT || " << arg_tmp << ".type_ == VAR_FLOAT), 1)) {\n";
        Out() << GenTab() << "    " << val_tmp << " = (" << arg_tmp << ".type_ == VAR_INT ? (double)" << arg_tmp << ".data_.i : " << arg_tmp << ".data_.f);\n";
        Out() << GenTab() << "    " << frac_tmp << " = frexp(" << val_tmp << ", &" << exp_tmp << ");\n";
        Out() << GenTab() << "    " << tmp << " = FlAllocMulti(_S, 2);\n";
        Out() << GenTab() << "    " << tmp << ".data_.m->vars[0] = (CVar){.type_ = VAR_FLOAT, .data_.f = " << frac_tmp << "};\n";
        Out() << GenTab() << "    " << tmp << ".data_.m->vars[1] = (CVar){.type_ = VAR_INT, .data_.i = " << exp_tmp << "};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"math.frexp\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    return {};
}

std::string CGen::TryCompileBuiltinTableCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr,
                                             const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr) {
    if (pe_pre_ptr->GetPrefixKind() != PrefixExpKind::kVar || args_ptr->GetArgsKind() != ArgsKind::kExpList) {
        return {};
    }

    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kDot) {
        return {};
    }

    const auto base_pe = callee_var->GetPrefixexp();
    if (!base_pe || base_pe->Type() != SyntaxTreeType::PrefixExp) {
        return {};
    }
    const auto base_pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(base_pe);
    if (!base_pe_ptr || base_pe_ptr->GetPrefixKind() != PrefixExpKind::kVar || !base_pe_ptr->GetValue()) {
        return {};
    }
    const auto base_var = std::dynamic_pointer_cast<SyntaxTreeVar>(base_pe_ptr->GetValue());
    if (!base_var || base_var->GetVarKind() != VarKind::kSimple || base_var->GetName() != "table") {
        return {};
    }

    const bool is_base_local = var_to_def_map_.contains(base_var.get());
    if (is_base_local) {
        return {};
    }

    const std::string method_name = callee_var->GetName();
    const auto explist_arg = args_ptr->Explist();
    const auto explist_arg_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist_arg);
    const auto &raw_args = explist_arg_ptr->Exps();

    static const std::unordered_set<std::string> table_builtins = {"insert", "remove", "create", "move", "unpack"};
    if (!table_builtins.contains(method_name)) {
        return {};
    }
    if (!raw_args.empty() && (IsFunctionCallExp(raw_args.back()) || IsVarargExp(raw_args.back()))) {
        return {};
    }

    const auto tmp = std::format("flua_call_{}", tmp_var_counter_++);
    func_temp_decls_ << "    CVar " << tmp << ";\n";

    if (method_name == "move" && (raw_args.size() == 4 || raw_args.size() == 5)) {
        std::string src_arg = CompileExp(raw_args[0]);
        std::string f_arg = CompileExp(raw_args[1]);
        std::string e_arg = CompileExp(raw_args[2]);
        std::string t_arg = CompileExp(raw_args[3]);
        const bool has_dst = raw_args.size() == 5;
        std::string dst_arg = has_dst ? CompileExp(raw_args[4]) : src_arg;
        const auto src_tmp = std::format("flua_mv_s_{}", tmp_var_counter_++);
        const auto dst_tmp = std::format("flua_mv_d_{}", tmp_var_counter_++);
        const auto f_c = std::format("flua_mv_fc_{}", tmp_var_counter_++);
        const auto e_c = std::format("flua_mv_ec_{}", tmp_var_counter_++);
        const auto t_c = std::format("flua_mv_tc_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << src_tmp << ";\n";
        func_temp_decls_ << "    CVar " << dst_tmp << ";\n";
        func_temp_decls_ << "    CVar " << f_c << ";\n";
        func_temp_decls_ << "    CVar " << e_c << ";\n";
        func_temp_decls_ << "    CVar " << t_c << ";\n";
        Out() << GenTab() << src_tmp << " = " << src_arg << ";\n";
        Out() << GenTab() << f_c << " = " << f_arg << ";\n";
        Out() << GenTab() << e_c << " = " << e_arg << ";\n";
        Out() << GenTab() << t_c << " = " << t_arg << ";\n";
        Out() << GenTab() << dst_tmp << " = " << (has_dst ? dst_arg : src_tmp) << ";\n";
        // 仅当 f/e/t 均为 INT 且 src/dst 为合法 table（或 dst 为 nil）时走 FlTableMove 内联快路径；
        // 其余（如 2.0 精确浮点下标、数字字符串、非法类型报错等）回退到 native 统一处理。
        Out() << GenTab() << "if (__builtin_expect(!!(" << src_tmp << ".type_ == VAR_TABLE && (" << dst_tmp << ".type_ == VAR_TABLE || " << dst_tmp << ".type_ == VAR_NIL) && " << f_c << ".type_ == VAR_INT && "
              << e_c << ".type_ == VAR_INT && " << t_c << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = FlTableMove(" << src_tmp << ", " << f_c << ".data_.i, " << e_c << ".data_.i, " << t_c << ".data_.i, " << dst_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "} else {\n";
        if (has_dst) {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.move\", 5, " << src_tmp << ", " << f_c << ", " << e_c << ", " << t_c << ", " << dst_tmp << ");\n";
        } else {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.move\", 4, " << src_tmp << ", " << f_c << ", " << e_c << ", " << t_c << ");\n";
        }
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if (method_name == "create" && !raw_args.empty()) {
        std::string seq_arg = CompileExp(raw_args[0]);
        const bool has_val = raw_args.size() >= 2;
        std::string val_arg = has_val ? CompileExp(raw_args[1]) : "kNil";
        const auto seq_tmp = std::format("flua_crt_n_{}", tmp_var_counter_++);
        const auto val_tmp = std::format("flua_crt_v_{}", tmp_var_counter_++);
        const auto count_tmp = std::format("flua_crt_c_{}", tmp_var_counter_++);
        const auto idx_tmp = std::format("flua_crt_i_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << seq_tmp << ";\n";
        func_temp_decls_ << "    CVar " << val_tmp << ";\n";
        func_temp_decls_ << "    int64_t " << count_tmp << ";\n";
        func_temp_decls_ << "    int64_t " << idx_tmp << ";\n";
        Out() << GenTab() << seq_tmp << " = " << seq_arg << ";\n";
        Out() << GenTab() << val_tmp << " = " << val_arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << seq_tmp << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << count_tmp << " = " << seq_tmp << ".data_.i;\n";
        Out() << GenTab() << "    " << tmp << " = FlNewTable();\n";
        Out() << GenTab() << "    if (" << val_tmp << ".type_ != VAR_NIL) {\n";
        Out() << GenTab() << "        if ((uint64_t)" << count_tmp << " > 10000000ULL) { FlRaise(_S, \"table.create: too many items\", &fl_spec_hint); }\n";
        Out() << GenTab() << "        for (" << idx_tmp << " = 1; " << idx_tmp << " <= " << count_tmp << "; " << idx_tmp << "++) {\n";
        Out() << GenTab() << "            FlSetTableInt(" << tmp << ", " << idx_tmp << ", " << val_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "        }\n";
        Out() << GenTab() << "    }\n";
        Out() << GenTab() << "} else {\n";
        if (has_val) {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.create\", 2, " << seq_tmp << ", " << val_tmp << ");\n";
        } else {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.create\", 1, " << seq_tmp << ");\n";
        }
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if (method_name == "insert" && !raw_args.empty()) {
        if (raw_args.size() == 2) {
            std::string tbl_arg = CompileExp(raw_args[0]);
            std::string val_arg = CompileExp(raw_args[1]);
            const auto len_tmp = std::format("flua_tbl_len_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << len_tmp << ";\n";
            Out() << GenTab() << len_tmp << " = FlLenInt(" << tbl_arg << ", &fl_spec_hint);\n";
            Out() << GenTab() << "FlSetTableInt(" << tbl_arg << ", " << len_tmp << " + 1, " << val_arg << ", &fl_spec_hint);\n";
            Out() << GenTab() << tmp << " = kNil;\n";
            return tmp;
        } else if (raw_args.size() > 3) {
            // 热路径只有 2 参和 3 参。多出来的参数在编译期直接报错，不展开多返回值，也不进原生调用。
            Out() << GenTab() << "FlRaise(_S, \"wrong number of arguments to 'insert'\", &fl_spec_hint);\n";
            Out() << GenTab() << tmp << " = kNil;\n";
            return tmp;
        } else if (raw_args.size() == 3) {
            std::string tbl_arg = CompileExp(raw_args[0]);
            std::string pos_arg = CompileExp(raw_args[1]);
            std::string val_arg = CompileExp(raw_args[2]);
            const auto tbl_tmp = std::format("flua_ins_t_{}", tmp_var_counter_++);
            const auto pos_c = std::format("flua_ins_pc_{}", tmp_var_counter_++);
            const auto val_tmp = std::format("flua_ins_v_{}", tmp_var_counter_++);
            const auto len_tmp = std::format("flua_tbl_len_{}", tmp_var_counter_++);
            const auto pos_tmp = std::format("flua_tbl_pos_{}", tmp_var_counter_++);
            const auto idx_tmp = std::format("flua_tbl_idx_{}", tmp_var_counter_++);
            const auto item_tmp = std::format("flua_tbl_item_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << tbl_tmp << ";\n";
            func_temp_decls_ << "    CVar " << pos_c << ";\n";
            func_temp_decls_ << "    CVar " << val_tmp << ";\n";
            func_temp_decls_ << "    int64_t " << len_tmp << ";\n";
            func_temp_decls_ << "    int64_t " << pos_tmp << ";\n";
            func_temp_decls_ << "    int64_t " << idx_tmp << ";\n";
            func_temp_decls_ << "    CVar " << item_tmp << ";\n";
            Out() << GenTab() << tbl_tmp << " = " << tbl_arg << ";\n";
            Out() << GenTab() << pos_c << " = " << pos_arg << ";\n";
            Out() << GenTab() << val_tmp << " = " << val_arg << ";\n";
            // 2.0 不是 INT：以前默认 pos=1，会插错位置。
            // pos 必须在 [1, len+1]：越界必须按 Lua 5.4 报错（不得静默、不得挖洞）；
            // mininteger 若走进 for (idx >= pos; idx--) 会在 idx 下溢后死循环。
            Out() << GenTab() << "if (__builtin_expect(!!(" << pos_c << ".type_ == VAR_INT), 1)) {\n";
            Out() << GenTab() << "    " << len_tmp << " = FlLenInt(" << tbl_tmp << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    " << pos_tmp << " = " << pos_c << ".data_.i;\n";
            Out() << GenTab() << "    if (" << pos_tmp << " >= 1 && " << pos_tmp << " <= " << len_tmp << " + 1) {\n";
            Out() << GenTab() << "        for (" << idx_tmp << " = " << len_tmp << "; " << idx_tmp << " >= " << pos_tmp << "; " << idx_tmp << "--) {\n";
            Out() << GenTab() << "            " << item_tmp << " = FlGetTableInt(" << tbl_tmp << ", " << idx_tmp << ", &fl_spec_hint);\n";
            Out() << GenTab() << "            FlSetTableInt(" << tbl_tmp << ", " << idx_tmp << " + 1, " << item_tmp << ", &fl_spec_hint);\n";
            Out() << GenTab() << "        }\n";
            Out() << GenTab() << "        FlSetTableInt(" << tbl_tmp << ", " << pos_tmp << ", " << val_tmp << ", &fl_spec_hint);\n";
            Out() << GenTab() << "    } else {\n";
            Out() << GenTab() << "        FlRaise(_S, \"bad argument #2 to 'insert' (position out of bounds)\", &fl_spec_hint);\n";
            Out() << GenTab() << "    }\n";
            Out() << GenTab() << "    " << tmp << " = kNil;\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.insert\", 3, " << tbl_tmp << ", " << pos_c << ", " << val_tmp << ");\n";
            Out() << GenTab() << "}\n";
            return tmp;
        }
    }
    if (method_name == "remove" && !raw_args.empty()) {
        std::string tbl_arg = CompileExp(raw_args[0]);
        const bool has_pos = raw_args.size() >= 2;
        std::string pos_arg = has_pos ? CompileExp(raw_args[1]) : "kNil";
        const auto tbl_tmp = std::format("flua_rm_t_{}", tmp_var_counter_++);
        const auto pos_c = std::format("flua_rm_pc_{}", tmp_var_counter_++);
        const auto len_tmp = std::format("flua_tbl_len_{}", tmp_var_counter_++);
        const auto pos_tmp = std::format("flua_tbl_pos_{}", tmp_var_counter_++);
        const auto idx_tmp = std::format("flua_tbl_idx_{}", tmp_var_counter_++);
        const auto item_tmp = std::format("flua_tbl_item_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << tbl_tmp << ";\n";
        func_temp_decls_ << "    CVar " << pos_c << ";\n";
        func_temp_decls_ << "    int64_t " << len_tmp << ";\n";
        func_temp_decls_ << "    int64_t " << pos_tmp << ";\n";
        func_temp_decls_ << "    int64_t " << idx_tmp << ";\n";
        func_temp_decls_ << "    CVar " << item_tmp << ";\n";
        Out() << GenTab() << tbl_tmp << " = " << tbl_arg << ";\n";
        Out() << GenTab() << pos_c << " = " << pos_arg << ";\n";
        // 省略 pos 或显式 INT 走内联；2.0 以前会当成 #t，删错元素。
        Out() << GenTab() << "if (__builtin_expect(!!(" << pos_c << ".type_ == VAR_NIL || " << pos_c << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << len_tmp << " = FlLenInt(" << tbl_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "    FlCheckConstTable(" << tbl_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "    " << pos_tmp << " = (" << pos_c << ".type_ == VAR_INT) ? " << pos_c << ".data_.i : " << len_tmp << ";\n";
        // Lua：省略/nil 位置（即 #t，含空表）不做边界校验；只有显式 INT 才校验 [1, len+1]
        Out() << GenTab() << "    if (" << pos_c << ".type_ == VAR_INT && (" << pos_tmp << " < 1 || " << pos_tmp << " > " << len_tmp << " + 1)) {\n";
        Out() << GenTab() << "        FlRaise(_S, \"bad argument #2 to 'remove' (position out of bounds)\", &fl_spec_hint);\n";
        Out() << GenTab() << "    }\n";
        Out() << GenTab() << "    if (" << pos_tmp << " >= 1 && " << pos_tmp << " <= " << len_tmp << ") {\n";
        Out() << GenTab() << "        " << tmp << " = FlGetTableInt(" << tbl_tmp << ", " << pos_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "        for (" << idx_tmp << " = " << pos_tmp << "; " << idx_tmp << " < " << len_tmp << "; " << idx_tmp << "++) {\n";
        Out() << GenTab() << "            " << item_tmp << " = FlGetTableInt(" << tbl_tmp << ", " << idx_tmp << " + 1, &fl_spec_hint);\n";
        Out() << GenTab() << "            FlSetTableInt(" << tbl_tmp << ", " << idx_tmp << ", " << item_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "        }\n";
        Out() << GenTab() << "        FlSetTableInt(" << tbl_tmp << ", " << len_tmp << ", kNil, &fl_spec_hint);\n";
        Out() << GenTab() << "    } else {\n";
        Out() << GenTab() << "        " << tmp << " = kNil;\n";
        Out() << GenTab() << "    }\n";
        Out() << GenTab() << "} else {\n";
        if (has_pos) {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.remove\", 2, " << tbl_tmp << ", " << pos_c << ");\n";
        } else {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.remove\", 1, " << tbl_tmp << ");\n";
        }
        Out() << GenTab() << "}\n";
        return tmp;
    }
    if (method_name == "unpack" && !raw_args.empty() && raw_args.size() <= 3) {
        std::string tbl_arg = CompileExp(raw_args[0]);
        const bool has_i = raw_args.size() >= 2;
        const bool has_j = raw_args.size() >= 3;
        std::string i_arg = has_i ? CompileExp(raw_args[1]) : "kNil";
        std::string j_arg = has_j ? CompileExp(raw_args[2]) : "kNil";

        const auto tbl_tmp = std::format("flua_unp_t_{}", tmp_var_counter_++);
        const auto i_c = std::format("flua_unp_ic_{}", tmp_var_counter_++);
        const auto j_c = std::format("flua_unp_jc_{}", tmp_var_counter_++);
        const auto start_tmp = std::format("flua_unp_s_{}", tmp_var_counter_++);
        const auto end_tmp = std::format("flua_unp_e_{}", tmp_var_counter_++);

        func_temp_decls_ << "    CVar " << tbl_tmp << ";\n";
        func_temp_decls_ << "    CVar " << i_c << ";\n";
        func_temp_decls_ << "    CVar " << j_c << ";\n";
        func_temp_decls_ << "    int64_t " << start_tmp << ";\n";
        func_temp_decls_ << "    int64_t " << end_tmp << ";\n";

        Out() << GenTab() << tbl_tmp << " = " << tbl_arg << ";\n";
        Out() << GenTab() << i_c << " = " << i_arg << ";\n";
        Out() << GenTab() << j_c << " = " << j_arg << ";\n";
        // tbl 为 TABLE 且 i/j 缺省或 INT 时走 FlTableUnpack 内联快路径；其余走 native。
        Out() << GenTab() << "if (__builtin_expect(!!(" << tbl_tmp << ".type_ == VAR_TABLE && (" << i_c << ".type_ == VAR_NIL || " << i_c << ".type_ == VAR_INT) && (" << j_c << ".type_ == VAR_NIL || " << j_c
              << ".type_ == VAR_INT)), 1)) {\n";
        Out() << GenTab() << "    " << start_tmp << " = (" << i_c << ".type_ == VAR_INT) ? " << i_c << ".data_.i : 1;\n";
        Out() << GenTab() << "    if (" << j_c << ".type_ == VAR_INT) { " << end_tmp << " = " << j_c << ".data_.i; } else { " << end_tmp << " = FlLenInt(" << tbl_tmp << ", &fl_spec_hint); }\n";
        Out() << GenTab() << "    " << tmp << " = FlTableUnpack(" << tbl_tmp << ", " << start_tmp << ", " << end_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "} else {\n";
        if (has_j) {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.unpack\", 3, " << tbl_tmp << ", " << i_c << ", " << j_c << ");\n";
        } else if (has_i) {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.unpack\", 2, " << tbl_tmp << ", " << i_c << ");\n";
        } else {
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"table.unpack\", 1, " << tbl_tmp << ");\n";
        }
        Out() << GenTab() << "}\n";
        return tmp;
    }

    return {};
}

// 尝试直接调用优化：若被调函数是含有数学参数的本地函数，
// 且所有数学参数的实参类型均已知，则直接发出特化调用。
std::string CGen::TryCompileSpecDirectCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr) {
    if (pe_pre_ptr->GetPrefixKind() == PrefixExpKind::kVar && args_ptr->GetArgsKind() == ArgsKind::kExpList) {
        if (const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue()); callee_var && callee_var->GetVarKind() == VarKind::kSimple) {
            const auto &callee_name = callee_var->GetName();
            // 形参、局部变量、嵌套 local function 不能按文件级函数名做特化直调。
            if (BindsLocalValue(callee_var.get())) {
                return "";
            }
            // 特化直调按原函数的精确形参个数发射 C 调用。若实参个数与形参不一致，
            // 回退普通直接调用路径，由 CompileFunctioncall 给出明确的编译期
            // wrong number of arguments 报错，避免向底层 C 编译器发射参数不符的调用。
            const auto fn_it = local_func_names_.find(callee_name);
            if (fn_it == local_func_names_.end() || fn_it->second.is_vararg) {
                return "";
            }
            if (const auto math_it = ir().math_param_positions.find(callee_name); math_it != ir().math_param_positions.end()) {
                const auto &math_params = math_it->second;
                const auto explist_arg = args_ptr->Explist();
                DEBUG_ASSERT(explist_arg->Type() == SyntaxTreeType::ExpList);
                const auto explist_arg_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist_arg);
                const auto &raw_args = explist_arg_ptr->Exps();
                if (static_cast<int>(raw_args.size()) != fn_it->second.params_count) {
                    return "";
                }
                if (!raw_args.empty()) {
                    const bool last_is_func = ar().function_call_exps.contains(raw_args.back().get());
                    const std::string last_callee = (last_is_func && ar().callee_names.contains(raw_args.back().get())) ? ar().callee_names.at(raw_args.back().get()) : "";
                    const bool is_last_single_return = !last_callee.empty() && ar().function_max_returns.contains(last_callee) && ar().function_max_returns.at(last_callee) == 1;
                    if ((last_is_func && !is_last_single_return) || IsVarargExp(raw_args.back())) {
                        return "";
                    }
                }

                if (int bitmask = 0; TryInferMathCallBitmask(callee_name, raw_args, bitmask)) {
                    const std::unordered_set<int> math_param_set(math_params.begin(), math_params.end());
                    CodegenSnapshot snap(*this);
                    const auto spec_name = SpecFuncName(LookupFuncCName(callee_name), math_params, bitmask);
                    std::string call = spec_name + "(";
                    for (int i = 0; i < static_cast<int>(raw_args.size()); ++i) {
                        if (i > 0) {
                            call += ", ";
                        }
                        if (math_param_set.contains(i)) {
                            const auto native_expr = TryCompileNativeExpr(raw_args[static_cast<size_t>(i)]);
                            if (native_expr.empty()) {
                                return "";
                            }
                            call += native_expr;
                        } else {
                            call += CompileExp(raw_args[static_cast<size_t>(i)]);
                        }
                    }
                    call += ")";
                    const auto tmp = std::format("flua_call_{}", tmp_var_counter_++);
                    func_temp_decls_ << "    CVar " << tmp << ";\n";
                    if (const auto spec_ret = GetSpecReturnType(callee_name, bitmask); spec_ret == T_INT || spec_ret == T_FLOAT) {
                        const auto ntmp = std::format("flua_native_{}", tmp_var_counter_++);
                        func_temp_decls_ << "    " << SpecReturnCTypeName(spec_ret) << " " << ntmp << ";\n";
                        Out() << GenTab() << ntmp << " = " << call << ";\n";
                        Out() << GenTab() << tmp << " = " << BoxNativeValue(ntmp, spec_ret) << ";\n";
                    } else {
                        Out() << GenTab() << tmp << " = " << call << ";\n";
                    }
                    if (cur_stmt_node_ != nullptr) {
                        EmitLuaLine(cur_stmt_node_);
                    }
                    snap.Commit();
                    return tmp;
                }
            }
        }
    }
    return "";
}

std::string CGen::TryCompileBuiltinStringCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr,
                                              const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr) {
    if (pe_pre_ptr->GetPrefixKind() != PrefixExpKind::kVar || args_ptr->GetArgsKind() != ArgsKind::kExpList) {
        return {};
    }

    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kDot) {
        return {};
    }

    const auto base_pe = callee_var->GetPrefixexp();
    if (!base_pe || base_pe->Type() != SyntaxTreeType::PrefixExp) {
        return {};
    }
    const auto base_pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(base_pe);
    if (!base_pe_ptr || base_pe_ptr->GetPrefixKind() != PrefixExpKind::kVar || !base_pe_ptr->GetValue()) {
        return {};
    }
    const auto base_var = std::dynamic_pointer_cast<SyntaxTreeVar>(base_pe_ptr->GetValue());
    if (!base_var || base_var->GetVarKind() != VarKind::kSimple || base_var->GetName() != "string") {
        return {};
    }
    // 局部遮蔽的 string 表不内联
    if (var_to_def_map_.contains(base_var.get())) {
        return {};
    }

    const std::string method_name = callee_var->GetName();
    if (!StringLibraryMethods().contains(method_name)) {
        return {};
    }

    const auto explist_arg = args_ptr->Explist();
    const auto explist_arg_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist_arg);
    const auto &raw_args = explist_arg_ptr->Exps();
    if (!raw_args.empty() && (IsFunctionCallExp(raw_args.back()) || IsVarargExp(raw_args.back()))) {
        return {};
    }

    // 避免未命中分支在 func_temp_decls_ 留下悬空声明
    if (method_name != "char" && method_name != "lower" && method_name != "upper" && method_name != "byte" && method_name != "format" && method_name != "len" && method_name != "rep" &&
        method_name != "reverse" && method_name != "find") {
        return {};
    }

    const auto tmp = std::format("flua_call_{}", tmp_var_counter_++);
    func_temp_decls_ << "    CVar " << tmp << ";\n";

    if (method_name == "char" && raw_args.size() == 1) {
        const std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_schar_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = FlStringChar1(" << arg_tmp << ".data_.i, &fl_spec_hint);\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.char\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if ((method_name == "lower" || method_name == "upper") && raw_args.size() == 1) {
        const std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_scase_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        const char *fl = (method_name == "lower") ? "FlStringLower" : "FlStringUpper";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_STRING || " << arg_tmp << ".type_ == VAR_STRINGID), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = " << fl << "(" << arg_tmp << ");\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string." << method_name << "\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if (method_name == "byte" && (raw_args.size() == 1 || raw_args.size() == 2)) {
        const std::string s_arg = CompileExp(raw_args[0]);
        const auto s_tmp = std::format("flua_sbyte_s_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << s_tmp << ";\n";
        Out() << GenTab() << s_tmp << " = " << s_arg << ";\n";
        if (raw_args.size() == 1) {
            Out() << GenTab() << "if (__builtin_expect(!!(" << s_tmp << ".type_ == VAR_STRING || " << s_tmp << ".type_ == VAR_STRINGID), 1)) {\n";
            Out() << GenTab() << "    " << tmp << " = FlStringByte1(" << s_tmp << ", 1);\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.byte\", 1, " << s_tmp << ");\n";
            Out() << GenTab() << "}\n";
        } else {
            const std::string i_arg = CompileExp(raw_args[1]);
            const auto i_tmp = std::format("flua_sbyte_i_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << i_tmp << ";\n";
            Out() << GenTab() << i_tmp << " = " << i_arg << ";\n";
            Out() << GenTab() << "if (__builtin_expect(!!((" << s_tmp << ".type_ == VAR_STRING || " << s_tmp << ".type_ == VAR_STRINGID) && " << i_tmp << ".type_ == VAR_INT), 1)) {\n";
            Out() << GenTab() << "    " << tmp << " = FlStringByte1(" << s_tmp << ", " << i_tmp << ".data_.i);\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.byte\", 2, " << s_tmp << ", " << i_tmp << ");\n";
            Out() << GenTab() << "}\n";
        }
        return tmp;
    }

    if (method_name == "format" && raw_args.size() == 2) {
        // 常量 "%d" + 数值参数 → FlFormatInt
        if (const auto fmt_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(raw_args[0]); fmt_exp && fmt_exp->GetExpKind() == ExpKind::kString && fmt_exp->ExpValue() == "%d") {
            const std::string arg = CompileExp(raw_args[1]);
            const auto arg_tmp = std::format("flua_sfmt_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
            Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
            Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_INT), 1)) {\n";
            Out() << GenTab() << "    " << tmp << " = FlFormatInt(" << arg_tmp << ".data_.i);\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.format\", 2, " << "(CVar){.type_ = VAR_STRINGID, .data_.i = " << StringId("%d") << "}, "
                  << arg_tmp << ");\n";
            Out() << GenTab() << "}\n";
            return tmp;
        }
    }

    if (method_name == "len" && raw_args.size() == 1) {
        // 只对字符串内联：string.len(t) 对表必须报错，语义与 #t 不同
        const std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_slen_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_STRING), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = (" << arg_tmp << ".data_.s)->size_};\n";
        Out() << GenTab() << "} else if (" << arg_tmp << ".type_ == VAR_STRINGID) {\n";
        Out() << GenTab() << "    " << tmp << " = (CVar){.type_ = VAR_INT, .flag_ = 0, .data_.i = ((VarString *)" << arg_tmp << ".data_.i)->size_};\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.len\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if (method_name == "rep" && raw_args.size() == 2) {
        // string.rep(s, n)：最常见形式（无分隔符）
        const std::string s_arg = CompileExp(raw_args[0]);
        const std::string n_arg = CompileExp(raw_args[1]);
        const auto s_tmp = std::format("flua_srep_s_{}", tmp_var_counter_++);
        const auto n_tmp = std::format("flua_srep_n_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << s_tmp << ";\n";
        func_temp_decls_ << "    CVar " << n_tmp << ";\n";
        Out() << GenTab() << s_tmp << " = " << s_arg << ";\n";
        Out() << GenTab() << n_tmp << " = " << n_arg << ";\n";
        // 只在 count 已是 INT 时内联。Float（含 2^63 / NaN）不可 (int64_t) 强转，交给 native CheckIntegerArg。
        Out() << GenTab() << "if (__builtin_expect(!!((" << s_tmp << ".type_ == VAR_STRING || " << s_tmp << ".type_ == VAR_STRINGID) && " << n_tmp << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = FlStringRep(" << s_tmp << ", " << n_tmp << ".data_.i);\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.rep\", 2, " << s_tmp << ", " << n_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if (method_name == "reverse" && raw_args.size() == 1) {
        const std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_srev_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_STRING || " << arg_tmp << ".type_ == VAR_STRINGID), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = FlStringReverse(" << arg_tmp << ");\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.reverse\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if (method_name == "find" && raw_args.size() == 4) {
        // string.find(s, pattern, init, plain)：仅当 plain=true 且 init=1 时内联为纯文本搜索
        const auto init_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(raw_args[2]);
        const auto plain_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(raw_args[3]);
        const bool init_is_one = init_exp && init_exp->GetExpKind() == ExpKind::kNumber && init_exp->ExpValue() == "1";
        const bool plain_is_true = plain_exp && plain_exp->GetExpKind() == ExpKind::kTrue;
        if (init_is_one && plain_is_true) {
            const std::string s_arg = CompileExp(raw_args[0]);
            const std::string pat_arg = CompileExp(raw_args[1]);
            const auto s_tmp = std::format("flua_sfinds_{}", tmp_var_counter_++);
            const auto p_tmp = std::format("flua_sfindp_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << s_tmp << ";\n";
            func_temp_decls_ << "    CVar " << p_tmp << ";\n";
            Out() << GenTab() << s_tmp << " = " << s_arg << ";\n";
            Out() << GenTab() << p_tmp << " = " << pat_arg << ";\n";
            const auto pat_len_tmp = std::format("flua_findpl_{}", tmp_var_counter_++);
            func_temp_decls_ << "    int64_t " << pat_len_tmp << ";\n";
            Out() << GenTab() << "if (__builtin_expect(!!((" << s_tmp << ".type_ == VAR_STRING || " << s_tmp << ".type_ == VAR_STRINGID) && (" << p_tmp << ".type_ == VAR_STRING || " << p_tmp
                  << ".type_ == VAR_STRINGID)), 1)) {\n";
            // FlStringFindPlain 返回单个 CVar：VAR_INT(pos) 或 VAR_NIL。需要构造 multi-value (start, end)。
            Out() << GenTab() << "    " << tmp << " = FlStringFindPlain(" << s_tmp << ", " << p_tmp << ");\n";
            Out() << GenTab() << "    if (" << tmp << ".type_ != VAR_NIL) {\n";
            Out() << GenTab() << "        VarString *__vs = (" << p_tmp << ".type_ == VAR_STRING) ? " << p_tmp << ".data_.s : (VarString *)" << p_tmp << ".data_.i;\n";
            Out() << GenTab() << "        " << pat_len_tmp << " = __vs->size_;\n";
            Out() << GenTab() << "        int64_t end = " << tmp << ".data_.i + " << pat_len_tmp << " - 1;\n";
            Out() << GenTab() << "        CVar multi = FlAllocMulti(_S, 2);\n";
            Out() << GenTab() << "        FlSetMultiCVarElement(multi, 0, " << tmp << ");\n";
            Out() << GenTab() << "        FlSetMultiCVarElement(multi, 1, (CVar){.type_ = VAR_INT, .data_.i = end});\n";
            Out() << GenTab() << "        " << tmp << " = multi;\n";
            Out() << GenTab() << "    }\n";
            Out() << GenTab() << "} else {\n";
            Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"string.find\", 4, " << s_tmp << ", " << p_tmp
                  << ", (CVar){.type_ = VAR_INT, .data_.i = 1}, (CVar){.type_ = VAR_BOOL, .data_.b = true});\n";
            Out() << GenTab() << "}\n";
            return tmp;
        }
    }

    // 其余（sub/dump/多参 format/非标准 find 等）仍走慢路径
    return {};
}

// log.xxx(msg, ...) —— 直接生成 C 宏调用，避免不必要的参数求值
// 生成: FlLogDebug(msg, file, line, func)
// 宏内部先检查级别，只有启用时才调用 C++ 函数
// 这样 log.debug(expensive_func()) 在级别禁用时完全不会执行 expensive_func()
std::string CGen::TryCompileBuiltinLogCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr) {
    if (pe_pre_ptr->GetPrefixKind() != PrefixExpKind::kVar || args_ptr->GetArgsKind() != ArgsKind::kExpList) {
        return {};
    }
    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kDot) {
        return {};
    }
    // log.xxx 的形式：base 是 log（kSimple），field 是 trace/debug/info/warn/error/critical
    const auto prefix_pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(callee_var->GetPrefixexp());
    if (!prefix_pe || prefix_pe->GetPrefixKind() != PrefixExpKind::kVar) {
        return {};
    }
    const auto prefix_var = std::dynamic_pointer_cast<SyntaxTreeVar>(prefix_pe->GetValue());
    if (!prefix_var || prefix_var->GetVarKind() != VarKind::kSimple || prefix_var->GetName() != "log") {
        return {};
    }
    // 局部同名变量遮蔽时不内联
    if (var_to_def_map_.contains(prefix_var.get())) {
        return {};
    }

    const std::string method_name = callee_var->GetName();
    int level;
    if (method_name == "trace") {
        level = 0;
    } else if (method_name == "debug") {
        level = 1;
    } else if (method_name == "info") {
        level = 2;
    } else if (method_name == "warn") {
        level = 3;
    } else if (method_name == "error") {
        level = 4;
    } else if (method_name == "critical") {
        level = 5;
    } else {
        return {};
    }

    const auto explist_arg = args_ptr->Explist();
    const auto explist_arg_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist_arg);
    const auto &raw_args = explist_arg_ptr->Exps();

    if (raw_args.empty()) {
        ThrowError(std::format("log.{} requires at least 1 argument", method_name), fc);
        return {};
    }

    // 获取当前源文件位置信息
    int line_number = fc->Loc().begin.line;
    std::string func_name = (cur_func_info_ && !cur_func_info_->name.empty()) ? cur_func_info_->name : "global";

    // 编译第一个参数为 CVar（消息）
    std::string msg_cvar = CompileExp(raw_args[0]);

    // 生成宏调用：FlLogDebug(msg, file, line, fname)
    // 宏内部先检查级别，只有启用时才调用 C++ 函数
    // 这样 log.debug(expensive_func()) 在级别禁用时完全不会执行 expensive_func()
    const char *log_macro;
    switch (level) {
        case 0:
            log_macro = "FlLogTrace";
            break;
        case 1:
            log_macro = "FlLogDebug";
            break;
        case 2:
            log_macro = "FlLogInfo";
            break;
        case 3:
            log_macro = "FlLogWarn";
            break;
        case 4:
            log_macro = "FlLogError";
            break;
        case 5:
            log_macro = "FlLogCritical";
            break;
        default:
            log_macro = "FlLogDebug";
            break;
    }

    // 使用临时变量避免 TCC 预处理器把 CVar 初始化中的逗号当成参数分隔符
    const auto msg_tmp = std::format("flua_log_msg_{}", tmp_var_counter_++);
    const auto ret_tmp = std::format("flua_log_{}", tmp_var_counter_++);
    func_temp_decls_ << "    CVar " << msg_tmp << ";\n";
    func_temp_decls_ << "    CVar " << ret_tmp << ";\n";
    Out() << GenTab() << msg_tmp << " = " << msg_cvar << ";\n";
    Out() << GenTab() << log_macro << "(" << msg_tmp << ", fl_lua_file, " << line_number << ", \"" << func_name << "\", &fl_spec_hint);\n";
    Out() << GenTab() << ret_tmp << ".type_ = VAR_NIL;\n";
    return ret_tmp;
}

std::string CGen::TryCompileBuiltinBasicCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr,
                                             const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr) {
    if (pe_pre_ptr->GetPrefixKind() != PrefixExpKind::kVar || args_ptr->GetArgsKind() != ArgsKind::kExpList) {
        return {};
    }
    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kSimple) {
        return {};
    }
    // 局部同名变量遮蔽时不内联
    if (var_to_def_map_.contains(callee_var.get())) {
        return {};
    }

    const std::string &name = callee_var->GetName();
    const auto explist_arg = args_ptr->Explist();
    const auto explist_arg_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist_arg);
    const auto &raw_args = explist_arg_ptr->Exps();

    const auto tmp = std::format("flua_call_{}", tmp_var_counter_++);

    // 仅当第二个实参就是字面 `...`（IsVarargExp）时内联 select(i, ...) / select("#", ...)：
    // 只有空 `...` 才在 C 变参槽中编码为 VAR_NIL；显式的 select("#", nil) 则是 1 个实参，必须走 native。
    if (name == "select" && raw_args.size() == 2 && IsVarargExp(raw_args[1])) {
        func_temp_decls_ << "    CVar " << tmp << ";\n";
        if (const auto idx_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(raw_args[0]); idx_exp && idx_exp->GetExpKind() == ExpKind::kString && idx_exp->ExpValue() == "#") {
            const std::string vararg = CompileExp(raw_args[1], /*preserve_multi=*/true);
            Out() << GenTab() << tmp << " = FlSelectHash(" << vararg << ");\n";
            return tmp;
        }
        const std::string idx_c = CompileExp(raw_args[0]);
        const std::string vararg = CompileExp(raw_args[1], /*preserve_multi=*/true);
        const auto idx_tmp = std::format("flua_sel_i_{}", tmp_var_counter_++);
        const auto va_tmp = std::format("flua_sel_v_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << idx_tmp << ";\n";
        func_temp_decls_ << "    CVar " << va_tmp << ";\n";
        Out() << GenTab() << idx_tmp << " = " << idx_c << ";\n";
        Out() << GenTab() << va_tmp << " = " << vararg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << idx_tmp << ".type_ == VAR_INT), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = FlSelectIndex(" << idx_tmp << ".data_.i, " << va_tmp << ", &fl_spec_hint);\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"select\", 2, " << idx_tmp << ", " << va_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    if (!raw_args.empty() && (IsFunctionCallExp(raw_args.back()) || IsVarargExp(raw_args.back()))) {
        return {};
    }

    if (name == "tonumber" && raw_args.size() == 1) {
        func_temp_decls_ << "    CVar " << tmp << ";\n";
        const std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_tonum_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << tmp << " = FlTonumber(" << arg_tmp << ");\n";
        return tmp;
    }

    if (name == "tostring" && raw_args.size() == 1) {
        if (GetType(raw_args[0]) == T_INT) {
            if (const auto native_arg = TryCompileNativeExpr(raw_args[0]); !native_arg.empty()) {
                func_temp_decls_ << "    CVar " << tmp << ";\n";
                Out() << GenTab() << tmp << " = FlFormatInt(" << native_arg << ");\n";
                return tmp;
            }
        }
        func_temp_decls_ << "    CVar " << tmp << ";\n";
        const std::string arg = CompileExp(raw_args[0]);
        const auto arg_tmp = std::format("flua_tostr_{}", tmp_var_counter_++);
        func_temp_decls_ << "    CVar " << arg_tmp << ";\n";
        Out() << GenTab() << arg_tmp << " = " << arg << ";\n";
        Out() << GenTab() << "if (__builtin_expect(!!(" << arg_tmp << ".type_ == VAR_STRING || " << arg_tmp << ".type_ == VAR_STRINGID), 1)) {\n";
        Out() << GenTab() << "    " << tmp << " = " << arg_tmp << ";\n";
        Out() << GenTab() << "} else if (" << arg_tmp << ".type_ == VAR_INT) {\n";
        Out() << GenTab() << "    " << tmp << " = FlFormatInt(" << arg_tmp << ".data_.i);\n";
        Out() << GenTab() << "} else {\n";
        Out() << GenTab() << "    " << tmp << " = FakeluaCallByName(_S, kFlJitType, \"tostring\", 1, " << arg_tmp << ");\n";
        Out() << GenTab() << "}\n";
        return tmp;
    }

    return {};
}

// FAKELUA_SET_TABLE fast path: detect early before compiling all args to CVar,
// so we can use FlSetTableInt/FlSetTableStrId when the key type is known.
std::string CGen::TryCompileSetTableCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr) {
    if (pe_pre_ptr->GetPrefixKind() == PrefixExpKind::kVar && args_ptr->GetArgsKind() == ArgsKind::kExpList) {
        if (const auto early_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
            early_var && early_var->GetVarKind() == VarKind::kSimple && early_var->GetName() == "FAKELUA_SET_TABLE") {
            const auto explist_node = args_ptr->Explist();
            DEBUG_ASSERT(explist_node->Type() == SyntaxTreeType::ExpList);
            const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist_node);
            const auto &raw_args = explist_ptr->Exps();
            if (raw_args.size() != 3) {
                ThrowError("FAKELUA_SET_TABLE expects exactly 3 arguments", fc);
            }
            const auto tmp = std::format("flua_call_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << tmp << ";\n";

            // Lua 求值顺序：先求表接收者 raw_args[0]，再求键 raw_args[1]，最后求值 raw_args[2]。
            const auto tbl_str = CompileExp(raw_args[0]);

            // table 特化快速路径：通过 spec 指针直接设置成员
            LiteralKeyInfo info;
            if (ClassifyLiteralKey(raw_args[1], info)) {
                const auto spec_type = GetSpecTypeForVar(raw_args[0]);
                bool is_spec = TryMatchSpecKey(spec_type, info.repr, info.kind);
                std::string c_field_name;
                int index = -1;
                if (is_spec) {
                    c_field_name = GetSpecFieldCName(spec_type, info.repr, info.kind);
                    index = GetSpecFieldIndex(spec_type, info.repr, info.kind);
                }
                const auto int_key_c = (info.kind == TableKeyKind::kInt) ? FormatCInt64Literal(info.int_value) : "";
                const auto float_key_c = (info.kind == TableKeyKind::kFloat) ? FormatCDoubleLiteral(info.float_value) : "";
                if (is_spec) {
                    const auto val_str = CompileExp(raw_args[2]);
                    const auto tmp_val = std::format("flua_spec_val_{}", tmp_var_counter_++);
                    func_temp_decls_ << "    CVar " << tmp_val << ";\n";
                    Out() << GenTab() << tmp_val << " = " << val_str << ";\n";
                    Out() << GenTab() << std::format("{{ CVar __flsv = ({4}); FlCheckConstTable(({1}), &fl_spec_hint); ((({0} *)({1}).data_.t->spec)->{2}) = __flsv; ({1}).data_.t->spec_vals[({3})] = __flsv; }}\n", spec_type, tbl_str, c_field_name, index, tmp_val);
                    switch (info.kind) {
                        case TableKeyKind::kString: {
                            const auto id = StringId(info.repr);
                            Out() << GenTab() << std::format("{}.data_.t->spec_keys[{}] = (CVar){{.type_ = VAR_STRINGID, .data_.i = {}}};\n", tbl_str, index, id);
                            break;
                        }
                        case TableKeyKind::kInt:
                            Out() << GenTab() << std::format("{}.data_.t->spec_keys[{}] = (CVar){{.type_ = VAR_INT, .data_.i = {}}};\n", tbl_str, index, int_key_c);
                            break;
                        case TableKeyKind::kFloat:
                            Out() << GenTab() << std::format("{}.data_.t->spec_keys[{}] = (CVar){{.type_ = VAR_FLOAT, .data_.f = {}}};\n", tbl_str, index, float_key_c);
                            break;
                        case TableKeyKind::kBool:
                            Out() << GenTab() << std::format("{}.data_.t->spec_keys[{}] = {};\n", tbl_str, index, info.repr == "true" ? "kTrue" : "kFalse");
                            break;
                    }
                } else {
                    switch (info.kind) {
                        case TableKeyKind::kString: {
                            const auto val_str = CompileExp(raw_args[2]);
                            const auto id = StringId(info.repr);
                            Out() << GenTab() << std::format("FlSetTableStrId({}, {}, {}, &fl_spec_hint);\n", tbl_str, id, val_str);
                            break;
                        }
                        case TableKeyKind::kInt: {
                            if (const auto val_type = GetType(raw_args[2]); val_type == T_INT) {
                                if (const auto native_val = TryCompileNativeExpr(raw_args[2]); !native_val.empty()) {
                                    Out() << GenTab() << std::format("FlSetTableInt_Int({}, {}, {}, &fl_spec_hint);\n", tbl_str, int_key_c, native_val);
                                    break;
                                }
                            } else if (val_type == T_FLOAT) {
                                if (const auto native_val = TryCompileNativeExpr(raw_args[2]); !native_val.empty()) {
                                    Out() << GenTab() << std::format("FlSetTableInt_Float({}, {}, {}, &fl_spec_hint);\n", tbl_str, int_key_c, native_val);
                                    break;
                                }
                            }
                            if (const auto val_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(raw_args[2])) {
                                if (val_exp->GetExpKind() == ExpKind::kTrue) {
                                    Out() << GenTab() << std::format("FlSetTableInt_Bool({}, {}, true, &fl_spec_hint);\n", tbl_str, int_key_c);
                                    break;
                                }
                                if (val_exp->GetExpKind() == ExpKind::kFalse) {
                                    Out() << GenTab() << std::format("FlSetTableInt_Bool({}, {}, false, &fl_spec_hint);\n", tbl_str, int_key_c);
                                    break;
                                }
                            }
                            const auto val_str = CompileExp(raw_args[2]);
                            Out() << GenTab() << std::format("FlSetTableInt({}, {}, {}, &fl_spec_hint);\n", tbl_str, int_key_c, val_str);
                            break;
                        }
                        case TableKeyKind::kFloat: {
                            const auto val_str = CompileExp(raw_args[2]);
                            Out() << GenTab() << std::format("FlSetTable({}, (CVar){{.type_ = VAR_FLOAT, .data_.f = {}}}, {}, &fl_spec_hint);\n", tbl_str, float_key_c, val_str);
                            break;
                        }
                        case TableKeyKind::kBool: {
                            const auto val_str = CompileExp(raw_args[2]);
                            Out() << GenTab() << std::format("FlSetTable({}, (CVar){{.type_ = VAR_BOOL, .data_.b = {}}}, {}, &fl_spec_hint);\n", tbl_str, info.repr == "true" ? "true" : "false", val_str);
                            break;
                        }
                    }
                }
                Out() << GenTab() << std::format("{} = kNil;\n", tmp);
                return tmp;
            }
            // Check if key is a known integer type → use FlSetTableInt.
            if (const auto key_type = GetType(raw_args[1]); key_type == T_INT) {
                if (const auto native_key = TryCompileNativeExpr(raw_args[1]); !native_key.empty()) {
                    if (const auto val_type = GetType(raw_args[2]); val_type == T_INT) {
                        if (const auto native_val = TryCompileNativeExpr(raw_args[2]); !native_val.empty()) {
                            Out() << GenTab() << std::format("FlSetTableInt_Int({}, {}, {}, &fl_spec_hint);\n", tbl_str, native_key, native_val);
                            Out() << GenTab() << std::format("{} = kNil;\n", tmp);
                            return tmp;
                        }
                    } else if (val_type == T_FLOAT) {
                        if (const auto native_val = TryCompileNativeExpr(raw_args[2]); !native_val.empty()) {
                            Out() << GenTab() << std::format("FlSetTableInt_Float({}, {}, {}, &fl_spec_hint);\n", tbl_str, native_key, native_val);
                            Out() << GenTab() << std::format("{} = kNil;\n", tmp);
                            return tmp;
                        }
                    }
                    if (const auto val_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(raw_args[2])) {
                        if (val_exp->GetExpKind() == ExpKind::kTrue) {
                            Out() << GenTab() << std::format("FlSetTableInt_Bool({}, {}, true, &fl_spec_hint);\n", tbl_str, native_key);
                            Out() << GenTab() << std::format("{} = kNil;\n", tmp);
                            return tmp;
                        }
                        if (val_exp->GetExpKind() == ExpKind::kFalse) {
                            Out() << GenTab() << std::format("FlSetTableInt_Bool({}, {}, false, &fl_spec_hint);\n", tbl_str, native_key);
                            Out() << GenTab() << std::format("{} = kNil;\n", tmp);
                            return tmp;
                        }
                    }
                    const auto val_str = CompileExp(raw_args[2]);
                    Out() << GenTab() << std::format("FlSetTableInt({}, {}, {}, &fl_spec_hint);\n", tbl_str, native_key, val_str);
                    Out() << GenTab() << std::format("{} = kNil;\n", tmp);
                    return tmp;
                }
            }
            // Fallback: compile remaining args as CVar and use generic FlSetTable.
            const auto key_str = CompileExp(raw_args[1]);
            const auto val_str = CompileExp(raw_args[2]);
            Out() << GenTab() << std::format("FlSetTable({}, {}, {}, &fl_spec_hint);\n", tbl_str, key_str, val_str);
            Out() << GenTab() << std::format("{} = kNil;\n", tmp);
            return tmp;
        }
    }
    return "";
}

// 普通路径：将所有参数编译为 CVar。
void CGen::CompileCallArgs(const std::shared_ptr<SyntaxTreeArgs> &args_ptr, ArgsKind args_kind, std::vector<std::string> &compiled_args, bool &has_expansion, std::string &expansion_tmp,
                           int &expansion_start_idx) {
    if (args_kind == ArgsKind::kExpList) {
        const auto explist = args_ptr->Explist();
        DEBUG_ASSERT(explist->Type() == SyntaxTreeType::ExpList);
        const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist);
        const auto &raw_args = explist_ptr->Exps();

        bool last_is_func = !raw_args.empty() && ar().function_call_exps.contains(raw_args.back().get());
        bool last_is_vararg = !raw_args.empty() && IsVarargExp(raw_args.back());
        std::string last_callee = last_is_func ? ar().callee_names.at(raw_args.back().get()) : "";
        bool is_last_single_return_local = !last_callee.empty() && ar().function_max_returns.contains(last_callee) && ar().function_max_returns.at(last_callee) == 1;

        if ((last_is_func && !is_last_single_return_local) || last_is_vararg) {
            has_expansion = true;
            // Compile prior arguments first
            for (size_t i = 0; i < raw_args.size() - 1; ++i) {
                compiled_args.push_back(CompileExp(raw_args[i]));
            }
            // Compile the last function call/vararg into a temporary variable.
            // 注意：必须先求值 CompileExp（它会把慢路径语句宏/if-else 直接写入输出流），
            // 再输出赋值语句，否则「左值前缀」与「结果表达式」会被中途发出的语句撕开，
            // 生成 x = do{...}while(0); 这类非法 C（见 FAKELUA_JIT_BUG_REPORT 缺陷 2）。
            expansion_tmp = std::format("flua_call_res_{}", tmp_var_counter_++);
            func_temp_decls_ << "    CVar " << expansion_tmp << ";\n";
            const std::string last_expansion_arg = CompileExp(raw_args.back(), true);
            Out() << GenTab() << expansion_tmp << " = " << last_expansion_arg << ";\n";
            expansion_start_idx = raw_args.size() - 1;
        } else {
            for (const auto &exp: raw_args) {
                compiled_args.push_back(CompileExp(exp));
            }
        }
    } else if (args_kind == ArgsKind::kTableConstructor) {
        compiled_args.push_back(CompileTableconstructor(args_ptr->Tableconstructor()));
    } else if (args_kind == ArgsKind::kString) {
        compiled_args.push_back(CompileExp(args_ptr->String()));
    }
}

void CGen::ResolveCalleeName(const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr, std::string &func_name, const SyntaxTreeVar *&var_ptr) {
    if (pe_pre_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
        auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
        if (var && var->GetVarKind() == VarKind::kSimple) {
            func_name = var->GetName();
            var_ptr = var.get();
        } else if (var && var->GetVarKind() == VarKind::kDot) {
            const auto base_pe = var->GetPrefixexp();
            if (base_pe && base_pe->Type() == SyntaxTreeType::PrefixExp) {
                const auto base_pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(base_pe);
                if (base_pe_ptr && base_pe_ptr->GetPrefixKind() == PrefixExpKind::kVar && base_pe_ptr->GetValue()) {
                    const auto base_var = std::dynamic_pointer_cast<SyntaxTreeVar>(base_pe_ptr->GetValue());
                    if (base_var && base_var->GetVarKind() == VarKind::kSimple) {
                        bool is_base_local = var_to_def_map_.find(base_var.get()) != var_to_def_map_.end();
                        if (!is_base_local) {
                            func_name = base_var->GetName() + "." + var->GetName();
                        }
                    }
                }
            }
        }
    }
}

std::string CGen::BuildLocalFunctionCall(const std::string &func_name, const std::vector<std::string> &compiled_args, bool has_expansion, const std::string &expansion_tmp, int expansion_start_idx) {
    auto args = compiled_args;
    const auto &info = local_func_names_.at(func_name);
    if (info.is_vararg) {
        int N = info.params_count;
        int fixed_param_count = N - 1;
        if (has_expansion) {
            if (expansion_start_idx < fixed_param_count) {
                for (int i = expansion_start_idx; i < fixed_param_count; ++i) {
                    args.push_back(std::format("FlUnboxMulti({}, {})", expansion_tmp, i - expansion_start_idx));
                }
                std::string slice_expr = std::format("FlSliceMulti(_S, {}, {})", expansion_tmp, fixed_param_count - expansion_start_idx);
                args.push_back(slice_expr);
            } else if (expansion_start_idx == fixed_param_count) {
                args.push_back(expansion_tmp);
            } else {// expansion_start_idx > fixed_param_count
                std::vector<std::string> prefix_args;
                for (int i = fixed_param_count; i < expansion_start_idx; ++i) {
                    prefix_args.push_back(args[i]);
                }
                args.resize(fixed_param_count);
                std::string prefix_arr_name = std::format("flua_vararg_prefix_{}", tmp_var_counter_++);
                func_temp_decls_ << "    CVar " << prefix_arr_name << "[" << prefix_args.size() << "];\n";
                for (size_t i = 0; i < prefix_args.size(); ++i) {
                    Out() << GenTab() << prefix_arr_name << "[" << i << "] = " << prefix_args[i] << ";\n";
                }
                std::string combine_expr = std::format("FlCombineMulti(_S, {}, {}, {})", prefix_args.size(), prefix_arr_name, expansion_tmp);
                args.push_back(combine_expr);
            }
        } else {
            int num_varargs = static_cast<int>(args.size()) > fixed_param_count ? static_cast<int>(args.size()) - fixed_param_count : 0;
            if (num_varargs == 0) {
                while (static_cast<int>(args.size()) < fixed_param_count) {
                    args.push_back("kNil");
                }
                args.push_back("kNil");
            } else {
                std::string pack = std::format("FlMakeMultiFromArray(_S, {0}, (const CVar[{0}]){{", num_varargs);
                for (int i = fixed_param_count; i < static_cast<int>(args.size()); ++i) {
                    if (i > fixed_param_count) pack += ", ";
                    pack += args[i];
                }
                pack += "})";
                args.resize(fixed_param_count);
                args.push_back(pack);
            }
        }
    } else {
        const int expected_params = info.params_count;
        if (has_expansion) {
            for (int i = expansion_start_idx; i < expected_params; ++i) {
                args.push_back(std::format("FlUnboxMulti({}, {})", expansion_tmp, i - expansion_start_idx));
            }
        }
    }
    std::string call_expr = (info.c_symbol_name.empty() ? func_name : info.c_symbol_name) + "(0";
    for (size_t i = 0; i < args.size(); ++i) {
        call_expr += ", " + args[i];
    }
    call_expr += ")";
    return call_expr;
}

std::string CGen::BuildMethodCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr, const std::string &obj_tmp,
                                  const std::vector<std::string> &compiled_args, bool has_expansion, const std::string &expansion_tmp) {
    auto args = compiled_args;
    if (has_expansion) {
        args.push_back(expansion_tmp);
    }
    const std::string &method_name = fc->Name();

    // 构造参数列表（对象本身作为第一个参数）
    std::vector<std::string> final_args;
    final_args.push_back(obj_tmp);
    for (const auto &arg: args) {
        final_args.push_back(arg);
    }

    std::string callee_expr;
    const auto spec_type = GetSpecTypeForVar(pe_pre_ptr);
    if (!spec_type.empty() && IsSpecField(spec_type, method_name, TableKeyKind::kString)) {
        const auto c_name = GetSpecFieldCName(spec_type, method_name, TableKeyKind::kString);
        callee_expr = std::format("((({} *)({}).data_.t->spec)->{})", spec_type, obj_tmp, c_name);
    } else if (auto forwarded = CGen::TryBuildLibraryMethodCall(method_name, final_args); !forwarded.empty()) {
        // string 库方法（match/find/gsub/gmatch 等）：直接调用 string.<method>，
        // 避免 FlGetTableStrId 对非表值（如 string）触发 "attempt to index a non-table value"。
        return forwarded;
    } else {
        const auto id = StringId(method_name);
        callee_expr = std::format("FlGetTableStrId({}, {}, &fl_spec_hint)", obj_tmp, id);
    }

    std::string callee_tmp = std::format("flua_method_{}", tmp_var_counter_++);
    func_temp_decls_ << "    CVar " << callee_tmp << ";\n";
    Out() << GenTab() << callee_tmp << " = " << callee_expr << ";\n";

    std::string call_expr;
    if (final_args.size() <= 3) {
        call_expr = std::format("FlCallClosure{}(_S, {}", final_args.size(), callee_tmp);
        for (const auto &arg: final_args) {
            call_expr += ", " + arg;
        }
        call_expr += ", &fl_spec_hint)";
    } else {
        call_expr = std::format("FlCallClosureArr(_S, {0}, {1}, (const CVar[{1}]){{", callee_tmp, final_args.size());
        for (size_t i = 0; i < final_args.size(); ++i) {
            if (i > 0) call_expr += ", ";
            call_expr += final_args[i];
        }
        call_expr += "}, &fl_spec_hint)";
    }
    return call_expr;
}

std::string CGen::BuildDynamicCall(const std::string &func_name, SyntaxTreeInterfacePtr pe_pre, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr, const std::shared_ptr<SyntaxTreeVar> &var,
                                   const std::vector<std::string> &compiled_args, bool has_expansion, const std::string &expansion_tmp, bool is_local_callee) {
    auto args = compiled_args;
    if (has_expansion) {
        args.push_back(expansion_tmp);
    }
    std::string call_expr;
    if (!func_name.empty() && !is_local_callee) {
        if (args.size() <= 12) {
            const auto cc_name = std::format("flua_cc_{}", tmp_var_counter_++);
            func_temp_decls_ << "    static FlCallCache " << cc_name << " = {0, 0, 0, 0, 0};\n";
            call_expr = std::format("FlCallNamed{}(_S, \"{}\", &{}", args.size(), EscapeCStringLiteral(func_name), cc_name);
            for (const auto &arg: args) {
                call_expr += ", " + arg;
            }
            call_expr += ")";
        } else {
            call_expr = std::format("FakeluaCallByName(_S, kFlJitType, \"{}\", {}", EscapeCStringLiteral(func_name), args.size());
            for (const auto &arg: args) {
                call_expr += ", " + arg;
            }
            call_expr += ")";
        }
    } else {
        std::string callee_expr;
        if (var) {
            callee_expr = CompileVar(var);
        } else {
            callee_expr = CompilePrefixexp(pe_pre);
        }
        if (args.size() <= 3) {
            call_expr = std::format("FlCallClosure{}(_S, {}", args.size(), callee_expr);
            for (const auto &arg: args) {
                call_expr += ", " + arg;
            }
            call_expr += ", &fl_spec_hint)";
        } else {
            call_expr = std::format("FlCallClosureArr(_S, {0}, {1}, (const CVar[{1}]){{", callee_expr, args.size());
            for (size_t i = 0; i < args.size(); ++i) {
                if (i > 0) call_expr += ", ";
                call_expr += args[i];
            }
            call_expr += "}, &fl_spec_hint)";
        }
    }
    return call_expr;
}

void CGen::ResolveScopes(const SyntaxTreeInterfacePtr &node, std::vector<Scope> &scopes, std::vector<FuncInfo *> &func_stack, FuncInfo *cur_func) {
    if (!node) return;

    auto EnterScope = [&]() {
        Scope s;
        s.func = cur_func;
        scopes.push_back(s);
    };
    auto ExitScope = [&]() { scopes.pop_back(); };
    auto DefineVar = [&](const std::string &name, const SyntaxTreeInterface *def_node) {
        auto def = std::make_unique<VarDef>();
        def->name = name;
        def->def_node = def_node;
        def->defining_func = cur_func;
        def->is_captured = false;
        if (cur_func != nullptr) {
            def->c_ident = AllocFuncVarCIdent(cur_func, name);
        }
        VarDef *ptr = def.get();
        scopes.back().vars[name] = ptr;
        all_defs_.push_back(std::move(def));
        stmt_var_to_def_[{def_node, name}] = ptr;
        stmt_defs_[def_node].push_back(ptr);
    };

    switch (node->Type()) {
        case SyntaxTreeType::Block: {
            EnterScope();
            const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(node);
            for (const auto &stmt: block->Stmts()) {
                ResolveScopes(stmt, scopes, func_stack, cur_func);
            }
            ExitScope();
            break;
        }
        case SyntaxTreeType::LocalVar: {
            const auto lv = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(node);
            ResolveScopes(lv->Explist(), scopes, func_stack, cur_func);
            if (const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(lv->Namelist())) {
                for (const auto &name: nl->Names()) {
                    DefineVar(name, lv.get());
                }
            }
            break;
        }
        case SyntaxTreeType::ForLoop: {
            const auto fl = std::dynamic_pointer_cast<SyntaxTreeForLoop>(node);
            ResolveScopes(fl->ExpBegin(), scopes, func_stack, cur_func);
            ResolveScopes(fl->ExpEnd(), scopes, func_stack, cur_func);
            ResolveScopes(fl->ExpStep(), scopes, func_stack, cur_func);
            EnterScope();
            DefineVar(fl->Name(), fl.get());
            ResolveScopes(fl->Block(), scopes, func_stack, cur_func);
            ExitScope();
            break;
        }
        case SyntaxTreeType::ForIn: {
            const auto fi = std::dynamic_pointer_cast<SyntaxTreeForIn>(node);
            ResolveScopes(fi->Explist(), scopes, func_stack, cur_func);
            EnterScope();
            if (const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(fi->Namelist())) {
                for (const auto &name: nl->Names()) {
                    DefineVar(name, fi.get());
                }
            }
            ResolveScopes(fi->Block(), scopes, func_stack, cur_func);
            ExitScope();
            break;
        }
        case SyntaxTreeType::Function:
        case SyntaxTreeType::LocalFunction:
        case SyntaxTreeType::FunctionDef: {
            auto new_func = std::make_unique<FuncInfo>();
            new_func->node = node.get();
            new_func->parent = cur_func;

            std::string orig_name = "";
            if (node->Type() == SyntaxTreeType::Function) {
                orig_name = CompileFuncName(std::dynamic_pointer_cast<SyntaxTreeFunction>(node)->Funcname());
            } else if (node->Type() == SyntaxTreeType::LocalFunction) {
                orig_name = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(node)->Name();
            } else {
                orig_name = std::format("__fakelua_lambda_{}", all_funcs_.size());
            }
            new_func->name = orig_name;

            if (cur_func != nullptr) {
                new_func->unique_c_name = std::format("__fl_func_{}", all_funcs_.size());
            } else {
                new_func->unique_c_name = SanitizeCIdent(orig_name);
            }

            SyntaxTreeInterfacePtr funcbody;
            if (node->Type() == SyntaxTreeType::Function) {
                funcbody = std::dynamic_pointer_cast<SyntaxTreeFunction>(node)->Funcbody();
            } else if (node->Type() == SyntaxTreeType::LocalFunction) {
                funcbody = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(node)->Funcbody();
            } else {
                funcbody = std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(node)->Funcbody();
            }
            new_func->funcbody = funcbody;
            if (funcbody) {
                const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(funcbody);
                if (const auto parlist = std::dynamic_pointer_cast<SyntaxTreeParlist>(fb->Parlist())) {
                    if (const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(parlist->Namelist())) {
                        new_func->params = namelist->Names();
                    }
                    new_func->is_vararg = !new_func->params.empty() && (new_func->params.back().rfind("__fakelua_vararg_", 0) == 0);
                }
            }

            FuncInfo *pf = new_func.get();
            func_map_[node.get()] = pf;
            all_funcs_.push_back(std::move(new_func));

            if (node->Type() == SyntaxTreeType::LocalFunction) {
                DefineVar(orig_name, node.get());
            }

            func_stack.push_back(pf);
            EnterScope();
            if (funcbody) {
                const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(funcbody);
                if (const auto parlist = std::dynamic_pointer_cast<SyntaxTreeParlist>(fb->Parlist())) {
                    if (const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(parlist->Namelist())) {
                        for (const auto &pname: namelist->Names()) {
                            auto def = std::make_unique<VarDef>();
                            def->name = pname;
                            def->def_node = parlist.get();
                            def->defining_func = pf;
                            def->c_ident = AllocFuncVarCIdent(pf, pname);
                            VarDef *ptr = def.get();
                            all_defs_.push_back(std::move(def));
                            scopes.back().vars[pname] = ptr;
                            stmt_var_to_def_[{parlist.get(), pname}] = ptr;
                            stmt_defs_[parlist.get()].push_back(ptr);
                        }
                    }
                }
                ResolveScopes(fb->Block(), scopes, func_stack, pf);
            }
            ExitScope();
            func_stack.pop_back();
            break;
        }
        case SyntaxTreeType::Var: {
            const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(node);
            if (var->GetVarKind() == VarKind::kSimple) {
                const std::string &name = var->GetName();
                VarDef *found_def = nullptr;
                for (int i = static_cast<int>(scopes.size()) - 1; i >= 0; --i) {
                    if (const auto it = scopes[i].vars.find(name); it != scopes[i].vars.end()) {
                        found_def = it->second;
                        break;
                    }
                }
                if (found_def) {
                    var_to_def_map_[var.get()] = found_def;
                    FuncInfo *f_def = found_def->defining_func;
                    if (f_def != nullptr && f_def != cur_func) {
                        found_def->is_captured = true;
                        FuncInfo *p = cur_func;
                        while (p && p != f_def) {
                            if (p->captured_set.insert(found_def).second) {
                                p->captured_vars.push_back(found_def);
                            }
                            p = p->parent;
                        }
                    }
                }
            }
            ResolveScopes(var->GetPrefixexp(), scopes, func_stack, cur_func);
            ResolveScopes(var->GetExp(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::Return: {
            ResolveScopes(std::dynamic_pointer_cast<SyntaxTreeReturn>(node)->Explist(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::VarList: {
            const auto vl = std::dynamic_pointer_cast<SyntaxTreeVarlist>(node);
            for (const auto &v: vl->Vars()) {
                ResolveScopes(v, scopes, func_stack, cur_func);
            }
            break;
        }
        case SyntaxTreeType::ExpList: {
            const auto el = std::dynamic_pointer_cast<SyntaxTreeExplist>(node);
            for (const auto &exp: el->Exps()) {
                ResolveScopes(exp, scopes, func_stack, cur_func);
            }
            break;
        }
        case SyntaxTreeType::Assign: {
            const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(node);
            ResolveScopes(assign->Varlist(), scopes, func_stack, cur_func);
            ResolveScopes(assign->Explist(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::FunctionCall: {
            const auto fc = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(node);
            ResolveScopes(fc->prefixexp(), scopes, func_stack, cur_func);
            ResolveScopes(fc->Args(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::Args: {
            const auto args = std::dynamic_pointer_cast<SyntaxTreeArgs>(node);
            ResolveScopes(args->Explist(), scopes, func_stack, cur_func);
            ResolveScopes(args->Tableconstructor(), scopes, func_stack, cur_func);
            ResolveScopes(args->String(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::TableConstructor: {
            ResolveScopes(std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(node)->Fieldlist(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::FieldList: {
            const auto fl = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(node);
            for (const auto &field: fl->Fields()) {
                ResolveScopes(field, scopes, func_stack, cur_func);
            }
            break;
        }
        case SyntaxTreeType::Field: {
            const auto field = std::dynamic_pointer_cast<SyntaxTreeField>(node);
            ResolveScopes(field->Key(), scopes, func_stack, cur_func);
            ResolveScopes(field->Value(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::While: {
            const auto while_node = std::dynamic_pointer_cast<SyntaxTreeWhile>(node);
            ResolveScopes(while_node->Exp(), scopes, func_stack, cur_func);
            ResolveScopes(while_node->Block(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::Repeat: {
            // Lua：until 条件可见 repeat 块内声明的 local。不能走 Block 的
            // Enter/Exit，否则 until 里的名字会掉出作用域。
            const auto rep = std::dynamic_pointer_cast<SyntaxTreeRepeat>(node);
            EnterScope();
            if (rep->Block() && rep->Block()->Type() == SyntaxTreeType::Block) {
                const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(rep->Block());
                for (const auto &stmt: block->Stmts()) {
                    ResolveScopes(stmt, scopes, func_stack, cur_func);
                }
            } else {
                ResolveScopes(rep->Block(), scopes, func_stack, cur_func);
            }
            ResolveScopes(rep->Exp(), scopes, func_stack, cur_func);
            ExitScope();
            break;
        }
        case SyntaxTreeType::If: {
            const auto if_node = std::dynamic_pointer_cast<SyntaxTreeIf>(node);
            ResolveScopes(if_node->Exp(), scopes, func_stack, cur_func);
            ResolveScopes(if_node->Block(), scopes, func_stack, cur_func);
            ResolveScopes(if_node->ElseIfs(), scopes, func_stack, cur_func);
            ResolveScopes(if_node->ElseBlock(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::ElseIfList: {
            const auto eil = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(node);
            for (size_t i = 0; i < eil->ElseifSize(); ++i) {
                ResolveScopes(eil->ElseifExp(i), scopes, func_stack, cur_func);
                ResolveScopes(eil->ElseifBlock(i), scopes, func_stack, cur_func);
            }
            break;
        }
        case SyntaxTreeType::Exp: {
            const auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
            ResolveScopes(exp->Left(), scopes, func_stack, cur_func);
            ResolveScopes(exp->Right(), scopes, func_stack, cur_func);
            break;
        }
        case SyntaxTreeType::PrefixExp: {
            ResolveScopes(std::dynamic_pointer_cast<SyntaxTreePrefixexp>(node)->GetValue(), scopes, func_stack, cur_func);
            break;
        }
        default:
            break;
    }
}

std::string CGen::CompileUpvaluePointer(VarDef *def) {
    if (def->defining_func == cur_func_info_) {
        return "__box_" + (def->c_ident.empty() ? CIdent(def->name) : def->c_ident);
    } else {
        if (cur_func_info_) {
            const auto vit = std::ranges::find(cur_func_info_->captured_vars, def);
            if (vit != cur_func_info_->captured_vars.end()) {
                int idx = static_cast<int>(vit - cur_func_info_->captured_vars.begin());
                return std::format("_CL->upvalues[{}]", idx);
            }
        }
    }
    return "0";
}

bool CGen::BindsLocalValue(const SyntaxTreeVar *var) const {
    if (!var) {
        return false;
    }
    const auto it = var_to_def_map_.find(var);
    if (it == var_to_def_map_.end()) {
        return false;
    }
    const VarDef *def = it->second;
    // 文件级 local function 登记在 chunk 作用域，但对应的 CVar 只在 init 里。
    // 其它函数引用它时必须走文件级符号，不能当成局部变量名。
    return !(def->defining_func == nullptr && def->def_node && def->def_node->Type() == SyntaxTreeType::LocalFunction);
}

bool CGen::IsCapturedInStmt(const SyntaxTreeInterface *stmt_ptr, const std::string &name) const {
    if (const auto it = stmt_var_to_def_.find({stmt_ptr, name}); it != stmt_var_to_def_.end()) {
        return it->second->is_captured;
    }
    return false;
}

bool CGen::IsSlotCapturedInStmt(const SyntaxTreeInterface *stmt_ptr, size_t slot, const std::string &name) const {
    if (stmt_ptr != nullptr) {
        if (const auto it = stmt_defs_.find(stmt_ptr); it != stmt_defs_.end() && slot < it->second.size()) {
            return it->second[slot]->is_captured;
        }
    }
    return IsCapturedInStmt(stmt_ptr, name);
}

void CGen::EmitCapturedBoxDecl(const std::string &c_ident, const std::string &init_expr) {
    Out() << GenTab() << "CVar *__box_" << c_ident << " = FlAllocUpvalueBox(_S, FlInConstInit());\n";
    if (!init_expr.empty()) {
        Out() << GenTab() << "FlStoreUpvalueBox(_S, __box_" << c_ident << ", " << init_expr << ");\n";
    }
}

void CGen::CompileStmtLocalFunction(const SyntaxTreeInterfacePtr &stmt) {
    DEBUG_ASSERT(stmt->Type() == SyntaxTreeType::LocalFunction);
    const auto lf = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(stmt);
    const auto &name = lf->Name();

    FuncInfo *func = func_map_[lf.get()];

    std::string closure_expr;
    if (func->captured_vars.empty()) {
        closure_expr = std::format("FlMakeClosure0(_S, (void*){}, {}, {})", func->unique_c_name, func->params.size(), func->is_vararg ? "true" : "false");
    } else if (func->captured_vars.size() == 1) {
        closure_expr =
                std::format("FlMakeClosure1(_S, (void*){}, {}, {}, {})", func->unique_c_name, func->params.size(), func->is_vararg ? "true" : "false", CompileUpvaluePointer(func->captured_vars[0]));
    } else {
        closure_expr = std::format("FlMakeClosureFromArray(_S, (void*){}, {}, {}, {}, ", func->unique_c_name, func->captured_vars.size(), func->params.size(), func->is_vararg ? "true" : "false");
        if (func->captured_vars.empty()) {
            closure_expr += "(CVar **)0)";
        } else {
            closure_expr += "(CVar *[" + std::to_string(func->captured_vars.size()) + "]){";
            for (size_t i = 0; i < func->captured_vars.size(); ++i) {
                if (i > 0) closure_expr += ", ";
                closure_expr += CompileUpvaluePointer(func->captured_vars[i]);
            }
            closure_expr += "})";
        }
    }

    const auto lfcname = DefSlotCIdent(lf.get(), 0, name);
    if (IsSlotCapturedInStmt(lf.get(), 0, name)) {
        EmitCapturedBoxDecl(lfcname, closure_expr);
    } else {
        Out() << GenTab() << "CVar " << lfcname << " = " << closure_expr << ";\n";
    }
}


}// namespace fakelua
