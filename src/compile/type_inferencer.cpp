#include "compile/type_inferencer.h"

#include <algorithm>
#include <fstream>
#include <ranges>

#include "compile/syntax_tree.h"
#include "fakelua.h"
#include "state/state.h"
#include "util/common.h"
#include "util/file_util.h"

namespace fakelua {

namespace {

// Spec structs are emitted as C (`CVar <key>;`). Lua keys like "stdin" collide
// with stdio macros on Windows (`#define stdin (__acrt_iob_func(0))`), which
// makes TCC report "identifier expected". Prefix like _int_/_float_/_bool_.
std::string SpecStringFieldCName(const std::string &key) {
    std::string out = "_s_";
    out.reserve(key.size() + 4);
    for (unsigned char ch: key) {
        if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('_');
        }
    }
    if (out.size() == 3) {
        out += 'x';
    }
    return out;
}

// 预处理生成的文件级初始化函数。它的函数体里对 local x = func() 降级出来的
// 绑定做一次赋值，不能当成用户再赋值。
bool IsFakeluaInitFunction(const std::shared_ptr<SyntaxTreeFunction> &func) {
    if (!func) {
        return false;
    }
    const auto fn = std::dynamic_pointer_cast<SyntaxTreeFuncname>(func->Funcname());
    if (!fn) {
        return false;
    }
    const auto fnl = std::dynamic_pointer_cast<SyntaxTreeFuncnamelist>(fn->FuncNameList());
    if (!fnl) {
        return false;
    }
    const auto &names = fnl->Funcnames();
    return names.size() == 1 && names[0] == kInitFunctionName;
}

void UniquifySpecFieldCNames(std::vector<TableFieldInfo> &fields) {
    std::unordered_set<std::string> used;
    for (auto &f: fields) {
        std::string base = f.c_field_name.empty() ? "_f" : f.c_field_name;
        std::string cand = base;
        int n = 0;
        while (!used.insert(cand).second) {
            cand = base + "_" + std::to_string(++n);
        }
        f.c_field_name = cand;
    }
}

// 函数字面量表达式（local fn = function() ... end 的 initializer）。
bool IsFunctionDefExp(const SyntaxTreeInterfacePtr &exp) {
    if (!exp || exp->Type() != SyntaxTreeType::Exp) {
        return false;
    }
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    return e && e->GetExpKind() == ExpKind::kFunctionDef;
}

}// namespace

TypeInferencer::TypeInferencer(State *s) : s_(s) {
}

void TypeInferencer::DumpASTWithTypes(const SyntaxTreeInterfacePtr &node, const EvalTypeSnapshot &snapshot, int tab, std::ostream &os) const {
    if (!node) {
        return;
    }

    for (int i = 0; i < tab; ++i) {
        os << "  ";
    }

    std::string type_str = "T_UNKNOWN";
    if (auto it = snapshot.find(node.get()); it != snapshot.end()) {
        type_str = InferredTypeToString(it->second);
    }

    std::string node_name = SyntaxTreeTypeToString(node->Type());
    std::string extra_info = "";

    if (node->Type() == SyntaxTreeType::Exp) {
        if (auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node); exp->GetExpKind() == ExpKind::kNumber) {
            extra_info = std::format(" (number: {})", exp->ExpValue());
        } else if (exp->GetExpKind() == ExpKind::kString) {
            extra_info = std::format(" (string: \"{}\")", exp->ExpValue());
        }
    } else if (node->Type() == SyntaxTreeType::Var) {
        if (auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(node); var->GetVarKind() == VarKind::kSimple) {
            extra_info = std::format(" (var: {})", var->GetName());
        }
    } else if (node->Type() == SyntaxTreeType::Label) {
        auto label = std::dynamic_pointer_cast<SyntaxTreeLabel>(node);
        extra_info = std::format(" (label: {})", label->GetName());
    }

    os << std::format("{}{} <{}>\n", node_name, extra_info, type_str);

    switch (node->Type()) {
        case SyntaxTreeType::Empty:
        case SyntaxTreeType::Label:
        case SyntaxTreeType::Break:
        case SyntaxTreeType::Continue:
        case SyntaxTreeType::Goto:
        case SyntaxTreeType::Binop:
        case SyntaxTreeType::Unop:
        case SyntaxTreeType::FuncNameList:
        case SyntaxTreeType::NameList:
            break;
        case SyntaxTreeType::Block: {
            auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(node);
            for (auto &stmt: block->Stmts()) {
                DumpASTWithTypes(stmt, snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::Return: {
            auto ret = std::dynamic_pointer_cast<SyntaxTreeReturn>(node);
            DumpASTWithTypes(ret->Explist(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::Assign: {
            auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(node);
            DumpASTWithTypes(assign->Varlist(), snapshot, tab + 1, os);
            DumpASTWithTypes(assign->Explist(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::VarList: {
            auto varlist = std::dynamic_pointer_cast<SyntaxTreeVarlist>(node);
            for (auto &var: varlist->Vars()) {
                DumpASTWithTypes(var, snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::ExpList: {
            auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(node);
            for (auto &exp: explist->Exps()) {
                DumpASTWithTypes(exp, snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::Var: {
            if (auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(node); var->GetVarKind() == VarKind::kSquare) {
                DumpASTWithTypes(var->GetPrefixexp(), snapshot, tab + 1, os);
                DumpASTWithTypes(var->GetExp(), snapshot, tab + 1, os);
            } else if (var->GetVarKind() == VarKind::kDot) {
                DumpASTWithTypes(var->GetPrefixexp(), snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::FunctionCall: {
            auto functioncall = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(node);
            DumpASTWithTypes(functioncall->prefixexp(), snapshot, tab + 1, os);
            DumpASTWithTypes(functioncall->Args(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::TableConstructor: {
            auto tableconstructor = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(node);
            DumpASTWithTypes(tableconstructor->Fieldlist(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::FieldList: {
            auto fieldlist = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(node);
            for (auto &field: fieldlist->Fields()) {
                DumpASTWithTypes(field, snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::Field: {
            auto field = std::dynamic_pointer_cast<SyntaxTreeField>(node);
            DumpASTWithTypes(field->Key(), snapshot, tab + 1, os);
            DumpASTWithTypes(field->Value(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::While: {
            auto while_node = std::dynamic_pointer_cast<SyntaxTreeWhile>(node);
            DumpASTWithTypes(while_node->Exp(), snapshot, tab + 1, os);
            DumpASTWithTypes(while_node->Block(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::Repeat: {
            auto rep = std::dynamic_pointer_cast<SyntaxTreeRepeat>(node);
            DumpASTWithTypes(rep->Block(), snapshot, tab + 1, os);
            DumpASTWithTypes(rep->Exp(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::If: {
            auto if_node = std::dynamic_pointer_cast<SyntaxTreeIf>(node);
            DumpASTWithTypes(if_node->Exp(), snapshot, tab + 1, os);
            DumpASTWithTypes(if_node->Block(), snapshot, tab + 1, os);
            DumpASTWithTypes(if_node->ElseIfs(), snapshot, tab + 1, os);
            DumpASTWithTypes(if_node->ElseBlock(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::ElseIfList: {
            auto elseifs = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(node);
            for (size_t i = 0; i < elseifs->ElseifSize(); ++i) {
                DumpASTWithTypes(elseifs->ElseifExp(i), snapshot, tab + 1, os);
                DumpASTWithTypes(elseifs->ElseifBlock(i), snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::ForLoop: {
            auto for_loop = std::dynamic_pointer_cast<SyntaxTreeForLoop>(node);
            DumpASTWithTypes(for_loop->ExpBegin(), snapshot, tab + 1, os);
            DumpASTWithTypes(for_loop->ExpEnd(), snapshot, tab + 1, os);
            DumpASTWithTypes(for_loop->ExpStep(), snapshot, tab + 1, os);
            DumpASTWithTypes(for_loop->Block(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::ForIn: {
            auto for_in = std::dynamic_pointer_cast<SyntaxTreeForIn>(node);
            DumpASTWithTypes(for_in->Namelist(), snapshot, tab + 1, os);
            DumpASTWithTypes(for_in->Explist(), snapshot, tab + 1, os);
            DumpASTWithTypes(for_in->Block(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::Function: {
            auto func_node = std::dynamic_pointer_cast<SyntaxTreeFunction>(node);
            DumpASTWithTypes(func_node->Funcname(), snapshot, tab + 1, os);
            DumpASTWithTypes(func_node->Funcbody(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::FuncName: {
            auto funcname = std::dynamic_pointer_cast<SyntaxTreeFuncname>(node);
            DumpASTWithTypes(funcname->FuncNameList(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::FuncBody: {
            auto funcbody = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(node);
            DumpASTWithTypes(funcbody->Parlist(), snapshot, tab + 1, os);
            DumpASTWithTypes(funcbody->Block(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::ParList: {
            auto parlist = std::dynamic_pointer_cast<SyntaxTreeParlist>(node);
            DumpASTWithTypes(parlist->Namelist(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::LocalFunction: {
            auto local_function = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(node);
            DumpASTWithTypes(local_function->Funcbody(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::FunctionDef: {
            auto func_def = std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(node);
            DumpASTWithTypes(func_def->Funcbody(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::LocalVar: {
            auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(node);
            DumpASTWithTypes(local_var->Namelist(), snapshot, tab + 1, os);
            DumpASTWithTypes(local_var->Explist(), snapshot, tab + 1, os);
            break;
        }
        case SyntaxTreeType::Exp: {
            if (auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node); exp->GetExpKind() == ExpKind::kBinop) {
                DumpASTWithTypes(exp->Left(), snapshot, tab + 1, os);
                DumpASTWithTypes(exp->Op(), snapshot, tab + 1, os);
                DumpASTWithTypes(exp->Right(), snapshot, tab + 1, os);
            } else if (exp->GetExpKind() == ExpKind::kUnop) {
                DumpASTWithTypes(exp->Op(), snapshot, tab + 1, os);
                DumpASTWithTypes(exp->Right(), snapshot, tab + 1, os);
            } else if (exp->GetExpKind() == ExpKind::kPrefixExp) {
                DumpASTWithTypes(exp->Right(), snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::Args: {
            if (auto args = std::dynamic_pointer_cast<SyntaxTreeArgs>(node); args->GetArgsKind() == ArgsKind::kExpList) {
                DumpASTWithTypes(args->Explist(), snapshot, tab + 1, os);
            } else if (args->GetArgsKind() == ArgsKind::kTableConstructor) {
                DumpASTWithTypes(args->Tableconstructor(), snapshot, tab + 1, os);
            }
            break;
        }
        case SyntaxTreeType::PrefixExp: {
            auto prefixexp = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(node);
            DumpASTWithTypes(prefixexp->GetValue(), snapshot, tab + 1, os);
            break;
        }
        default:
            ThrowFakeluaException(std::format("DumpASTWithTypes: unexpected SyntaxTreeType: {}", SyntaxTreeTypeToString(node->Type())));
    }
}

void TypeInferencer::DumpTypesToTmpFile(const ParseResult &pr, const InferResult &ir) const {
    const auto dumpfile = GenerateTmpFilename("fakelua_infer_", ".txt");
    if (std::ofstream ofs(dumpfile); ofs.is_open()) {
        ofs << "=== Main Evaluation Types ===\n";
        DumpASTWithTypes(pr.chunk, ir.main_eval_types, 0, ofs);

        if (!ir.specialization_snapshots.empty()) {
            ofs << "\n=== Specialization Snapshots ===\n";
            for (const auto &[func_name, snapshots]: ir.specialization_snapshots) {
                ofs << std::format("Function: {}\n", func_name);
                for (size_t bitmask = 0; bitmask < snapshots.size(); ++bitmask) {
                    ofs << std::format("  Spec bitmask: {}\n", bitmask);
                    DumpASTWithTypes(pr.chunk, snapshots[bitmask], 2, ofs);
                }
            }
        }
        ofs.close();
        LOG_DEBUG(s_, "engine", "Type inference results dumped to {}", dumpfile);
    } else {
        LOG_ERROR(s_, "engine", "Failed to open output file: {}", dumpfile);
    }
}

// ===========================================================================
// 第一部分：TypeEnvironment 实现
// ===========================================================================

TypeInferencer::TypeEnvironment::TypeEnvironment() {
    EnterScope();
}

void TypeInferencer::TypeEnvironment::EnterScope() {
    scopes_.emplace_back();
}

void TypeInferencer::TypeEnvironment::ExitScope() {
    if (scopes_.size() > 1) {
        scopes_.pop_back();
    }
}

void TypeInferencer::TypeEnvironment::Define(const std::string &name, const InferredType type, SyntaxTreeInterface *init_node, const SyntaxTreeInterface *decl_node, const size_t decl_slot,
                                              const bool is_param) {
    scopes_.back()[name] = EnvEntry{type, init_node, decl_node, decl_slot, is_param};
}

InferredType TypeInferencer::TypeEnvironment::Update(const std::string &name, const InferredType type, EvalTypeSnapshot &current_map, const bool skip_post_processing, DeclOverrideMap *decl_overrides,
                                                     bool *any_widened, const bool loop_carried) {
    for (auto &scope: std::views::reverse(scopes_)) {
        if (const auto found = scope.find(name); found != scope.end()) {
            const InferredType old_type = found->second.type;
            const InferredType merged = MergeType(old_type, type);
            found->second.type = merged;

            // 声明的 C 类型跟最终存储对齐（直线上 a = "hello" 也要把 a 收成 CVar）。
            // 不动点重跑只服务循环回边：直线上更早的表达式保持当时的类型。
            if (merged != old_type) {
                if (!skip_post_processing && found->second.init_node != nullptr) {
                    current_map[found->second.init_node] = merged;
                }
                if (loop_carried && decl_overrides != nullptr && found->second.decl_node != nullptr) {
                    const DeclOverrideKey key{found->second.decl_node, name, found->second.decl_slot};
                    const auto it = decl_overrides->find(key);
                    const InferredType prev_ov = (it != decl_overrides->end()) ? it->second : old_type;
                    const InferredType next_ov = MergeType(prev_ov, merged);
                    if (it == decl_overrides->end() || it->second != next_ov) {
                        (*decl_overrides)[key] = next_ov;
                        if (any_widened != nullptr) {
                            *any_widened = true;
                        }
                    }
                }
            }
            return merged;
        }
    }
    return T_DYNAMIC;
}

bool TypeInferencer::TypeEnvironment::Has(const std::string &name) const {
    for (const auto &scope: std::views::reverse(scopes_)) {
        if (scope.contains(name)) {
            return true;
        }
    }
    return false;
}

bool TypeInferencer::TypeEnvironment::IsParamBinding(const std::string &name) const {
    for (const auto &scope: std::views::reverse(scopes_)) {
        if (const auto found = scope.find(name); found != scope.end()) {
            return found->second.is_param;
        }
    }
    return false;
}

InferredType TypeInferencer::TypeEnvironment::Lookup(const std::string &name) const {
    for (const auto &scope: std::views::reverse(scopes_)) {
        if (const auto found = scope.find(name); found != scope.end()) {
            return found->second.type;
        }
    }
    return T_DYNAMIC;
}

const SyntaxTreeInterface *TypeInferencer::TypeEnvironment::LookupInitNode(const std::string &name) const {
    for (const auto &scope: std::views::reverse(scopes_)) {
        if (const auto found = scope.find(name); found != scope.end()) {
            return found->second.init_node;
        }
    }
    return nullptr;
}

InferredType TypeInferencer::TypeEnvironment::MergeType(const InferredType old_type, const InferredType new_type) {
    DEBUG_ASSERT(old_type != T_UNKNOWN);
    DEBUG_ASSERT(new_type != T_UNKNOWN);
    if (old_type == T_DYNAMIC || new_type == T_DYNAMIC) {
        return T_DYNAMIC;
    }
    if (old_type == new_type) {
        return old_type;
    }
    if ((old_type == T_INT && new_type == T_FLOAT) || (old_type == T_FLOAT && new_type == T_INT)) {
        return T_FLOAT;
    }
    return T_DYNAMIC;
}

// ===========================================================================
// 第二部分：核心 AST 类型推断引擎
// ===========================================================================

InferResult TypeInferencer::InferTypes(const ParseResult &pr, const AnalysisResult &ar, const CompileConfig &cfg) {
    LOG_DEBUG(s_, "engine", "InferTypes: start for {}", pr.file_name);
    ar_ = &ar;
    file_name_ = pr.file_name;
    file_level_types_.clear();
    file_level_init_exps_.clear();
    file_level_func_names_.clear();
    file_level_func_init_exps_.clear();
    InferResult ir;
    EvalTypeSnapshot current_map;
    TypeEnvironment env;
    TraversalContext tctx{current_map, env, nullptr, ir.var_define_nodes, ir.shadowed_decls};

    LOG_DEBUG(s_, "engine", "InferTypes: step 1 - InferNode");
    InferNode(pr.chunk, tctx);
    // 将当前推断结果复制为全局主快照，供 CGen 在非特化路径下查询节点类型。
    ir.main_eval_types = current_map;
    LOG_DEBUG(s_, "engine", "InferTypes: InferNode complete, {} types inferred", current_map.size());

    LOG_DEBUG(s_, "engine", "InferTypes: step 2 - CollectGlobalConstVars");
    CollectGlobalConstVars(pr, current_map, ir);

    // 在正常推断之后，通过三个阶段发现数学参数并生成特化信息：
    // IdentifyMathParams：多轮迭代识别数学参数
    LOG_DEBUG(s_, "engine", "InferTypes: step 3 - IdentifyMathParams");
    const auto math_func_info = IdentifyMathParams(pr, ir, ar);
    if (!math_func_info.empty()) {
        LOG_DEBUG(s_, "engine", "InferTypes: found {} math-param functions", math_func_info.size());
        // GenerateInitialSnapshots：生成各特化版本的初始类型快照
        GenerateInitialSnapshots(ir, math_func_info);
        // InferSpecializationReturnTypes：不动点迭代精化返回类型
        const auto func_ret_cache = BuildFunctionReturnCache(math_func_info);
        InferSpecializationReturnTypes(ir, math_func_info, func_ret_cache);
    }

    if (cfg.debug_mode && s_ && s_->GetLogLevel() <= LogLevel::Debug) {
        DumpTypesToTmpFile(pr, ir);
    }

    // 分析 table 形状，填充 table_spec_infos（流不敏感字段并集 + optional 标记）
    LOG_DEBUG(s_, "engine", "InferTypes: step 4 - AnalyzeTableShapes");
    AnalyzeTableShapes(pr.chunk, ir);

    // 预计算 per-spec-type 字段布局元数据（按 spec 类型名去重）。
    // CGen 据此发射 typedef / getter / setter 以及字段名/C 字段名/索引/类型查询，
    // 不再自行计算字段布局。
    LOG_DEBUG(s_, "engine", "InferTypes: step 5 - ComputeSpecTypeMetadata");
    ComputeSpecTypeMetadata(ir);

    // 预计算数学参数特化上下文（per func+bitmask）：snapshot 指针 + param_types + param_names。
    // CGen::CompileFuncBody 据此初始化发射上下文，不再自行做 MathParamKindOf 推导、snapshot 选择
    // 或 param_types / param_names 初始填充。
    LOG_DEBUG(s_, "engine", "InferTypes: step 6 - ComputeSpecFuncContext");
    ComputeSpecFuncContext(ir, math_func_info);

    // 流敏感前向分析：为每处 Var 字段引用节点标注「该程序点上该变量的 spec 类型名」。
    // CGen 在 CompileVar（kSquare/kDot）里通过 var_spec_annotations[node] 读取，
    // 不再自行维护 table_spec_types_ / global_table_spec_types_ 等流敏感状态。
    LOG_DEBUG(s_, "engine", "InferTypes: step 7 - ComputeVarSpecAnnotations");
    ComputeVarSpecAnnotations(pr, ir);

    LOG_DEBUG(s_, "engine", "InferTypes: complete for {}", pr.file_name);
    ar_ = nullptr;
    return ir;
}

InferredType TypeInferencer::InferNode(const SyntaxTreeInterfacePtr &node, TraversalContext &tctx) {
    if (!node) {
        return T_UNKNOWN;
    }

    auto &current_map = tctx.current_map;

    switch (node->Type()) {
        case SyntaxTreeType::Block: {
            const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(node);
            // 独立的 do...end 块必须引入自己的作用域，使内部的
            // 局部声明不会污染（或覆盖）外围作用域。
            InferBlock(block, true, tctx);
            return RecordType(current_map, block.get(), T_UNKNOWN);
        }
        case SyntaxTreeType::LocalVar: {
            return InferLocalVar(std::dynamic_pointer_cast<SyntaxTreeLocalVar>(node), tctx);
        }
        case SyntaxTreeType::Assign: {
            return InferAssign(std::dynamic_pointer_cast<SyntaxTreeAssign>(node), tctx);
        }
        case SyntaxTreeType::ForLoop: {
            return InferForLoop(std::dynamic_pointer_cast<SyntaxTreeForLoop>(node), tctx);
        }
        case SyntaxTreeType::Function: {
            const auto func = std::dynamic_pointer_cast<SyntaxTreeFunction>(node);
            // 文件级单名 function 声明（function f() end）：f 是「名字即函数」绑定。
            // function a.b() end 这类多段名是字段赋值，不是对 a 的绑定，不登记。
            if (!tctx.IsTrialInference() && tctx.env.IsAtFileScope()) {
                if (const auto fn = std::dynamic_pointer_cast<SyntaxTreeFuncname>(func->Funcname())) {
                    if (const auto fnl = std::dynamic_pointer_cast<SyntaxTreeFuncnamelist>(fn->FuncNameList()); fnl && fnl->Funcnames().size() == 1) {
                        file_level_func_names_.insert(fnl->Funcnames()[0]);
                    }
                }
            }
            const bool prev_init = in_init_function_;
            if (IsFakeluaInitFunction(func)) {
                in_init_function_ = true;
            }
            InferNode(func->Funcbody(), tctx);
            in_init_function_ = prev_init;
            return RecordType(current_map, node.get(), T_UNKNOWN);
        }
        case SyntaxTreeType::LocalFunction: {
            const auto func = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(node);
            // 文件级 local function 同样是函数绑定；env 里没有它的定义，
            // InferAssign 侧配合 env.Has 排除函数内同名遮蔽。
            if (!tctx.IsTrialInference() && tctx.env.IsAtFileScope()) {
                file_level_func_names_.insert(func->Name());
            }
            InferNode(func->Funcbody(), tctx);
            return RecordType(current_map, node.get(), T_UNKNOWN);
        }
        case SyntaxTreeType::FunctionDef: {
            const auto func = std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(node);
            InferNode(func->Funcbody(), tctx);
            return RecordType(current_map, node.get(), T_DYNAMIC);
        }
        case SyntaxTreeType::FuncBody: {
            const auto funcbody = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(node);
            const auto block_ptr = std::dynamic_pointer_cast<SyntaxTreeBlock>(funcbody->Block());
            DeclOverrideMap local_overrides;
            EvalTypeSnapshot func_map;
            for (int round = 0; round < kMaxSpecIterations; ++round) {
                func_map.clear();
                tctx.env.EnterScope();
                if (const auto parlist = std::dynamic_pointer_cast<SyntaxTreeParlist>(funcbody->Parlist())) {
                    if (const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(parlist->Namelist())) {
                        const auto &pnames = namelist->Names();
                        for (size_t pi = 0; pi < pnames.size(); ++pi) {
                            tctx.env.Define(pnames[pi], T_DYNAMIC, nullptr, parlist.get(), pi, true);
                        }
                    }
                }
                TraversalContext body_tctx{func_map, tctx.env, tctx.ctx, tctx.var_define_nodes, tctx.shadowed_decls, std::move(local_overrides), false};
                InferBlock(block_ptr, false, body_tctx);
                local_overrides = std::move(body_tctx.decl_type_overrides);
                tctx.env.ExitScope();
                if (!body_tctx.any_decl_widened) {
                    break;
                }
            }
            for (const auto &[k, v]: func_map) {
                current_map[k] = v;
            }
            return RecordType(current_map, node.get(), T_UNKNOWN);
        }
        case SyntaxTreeType::Return: {
            const auto ret = std::dynamic_pointer_cast<SyntaxTreeReturn>(node);
            InferNode(ret->Explist(), tctx);
            return RecordType(current_map, node.get(), T_UNKNOWN);
        }
        case SyntaxTreeType::ExpList: {
            const auto exp_list = std::dynamic_pointer_cast<SyntaxTreeExplist>(node);
            InferredType last = T_UNKNOWN;
            for (const auto &exp: exp_list->Exps()) {
                last = InferNode(exp, tctx);
            }
            return RecordType(current_map, node.get(), last);
        }
        case SyntaxTreeType::Exp: {
            const auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
            return InferExp(exp, tctx);
        }
        case SyntaxTreeType::PrefixExp: {
            const auto prefix_exp = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(node);
            return InferPrefixExp(prefix_exp, tctx);
        }
        case SyntaxTreeType::Var: {
            const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(node);
            return InferVar(var, tctx);
        }
        case SyntaxTreeType::FunctionCall: {
            const auto functioncall = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(node);
            InferNode(functioncall->prefixexp(), tctx);
            InferNode(functioncall->Args(), tctx);
            // 当正在运行携带被调函数返回类型提示的试推断时，尝试解析该函数调用的实际返回类型。
            // 主推断遍（ctx 为 null）保持原有的 T_DYNAMIC 行为。
            const auto ret_type = ResolveCallReturnType(functioncall, tctx);
            return RecordType(current_map, node.get(), ret_type);
        }
        case SyntaxTreeType::TableConstructor: {
            const auto tableconstructor = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(node);
            InferNode(tableconstructor->Fieldlist(), tctx);
            return RecordType(current_map, node.get(), T_DYNAMIC);
        }
        case SyntaxTreeType::Args: {
            const auto args = std::dynamic_pointer_cast<SyntaxTreeArgs>(node);
            InferNode(args->Explist(), tctx);
            InferNode(args->Tableconstructor(), tctx);
            InferNode(args->String(), tctx);
            return RecordType(current_map, node.get(), T_DYNAMIC);
        }
        case SyntaxTreeType::FieldList: {
            const auto fieldlist = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(node);
            for (const auto &field: fieldlist->Fields()) {
                InferNode(field, tctx);
            }
            return RecordType(current_map, node.get(), T_DYNAMIC);
        }
        case SyntaxTreeType::Field: {
            const auto field = std::dynamic_pointer_cast<SyntaxTreeField>(node);
            InferNode(field->Key(), tctx);
            InferNode(field->Value(), tctx);
            return RecordType(current_map, node.get(), T_DYNAMIC);
        }
        case SyntaxTreeType::If: {
            return InferIf(std::dynamic_pointer_cast<SyntaxTreeIf>(node), tctx);
        }
        case SyntaxTreeType::While: {
            return InferWhile(std::dynamic_pointer_cast<SyntaxTreeWhile>(node), tctx);
        }
        case SyntaxTreeType::Repeat: {
            return InferRepeat(std::dynamic_pointer_cast<SyntaxTreeRepeat>(node), tctx);
        }
        case SyntaxTreeType::ForIn: {
            return InferForIn(std::dynamic_pointer_cast<SyntaxTreeForIn>(node), tctx);
        }
        case SyntaxTreeType::Empty:
        case SyntaxTreeType::Label:
        case SyntaxTreeType::Break:
        case SyntaxTreeType::Continue:
        case SyntaxTreeType::Goto:
        case SyntaxTreeType::NameList: {
            // 这些节点是语句或辅助结构，没有表达式类型
            return RecordType(current_map, node.get(), T_UNKNOWN);
        }
        default:
            ThrowFakeluaException(std::format("InferNode: unexpected SyntaxTreeType: {}", SyntaxTreeTypeToString(node->Type())));
    }
}

TypeInferencer::LocalVarUnpack TypeInferencer::UnpackLocalVar(const SyntaxTreeInterfacePtr &local_var_node) {
    const auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(local_var_node);
    const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(local_var->Namelist());
    std::vector<SyntaxTreeInterfacePtr> exps;
    if (const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(local_var->Explist())) {
        exps = explist->Exps();
    }
    DEBUG_ASSERT(namelist);
    return {namelist->Names(), std::move(exps)};
}

InferredType TypeInferencer::InferLocalVar(const std::shared_ptr<SyntaxTreeLocalVar> &local_var, TraversalContext &tctx) {
    const auto [names, exps] = UnpackLocalVar(local_var);

    auto &current_map = tctx.current_map;
    for (size_t i = 0; i < names.size(); ++i) {
        // 在新定义变量前，如果环境里已能查到同名变量，说明发生了遮蔽（Shadowing）
        if (tctx.env.Has(names[i])) {
            tctx.shadowed_decls.insert({local_var.get(), names[i]});
        }
        InferredType type = T_DYNAMIC;
        if (i < exps.size()) {
            type = InferNode(exps[i], tctx);
        }
        if (ar_ && ar_->captured_decl_vars.contains({local_var.get(), names[i]})) {
            type = T_DYNAMIC;
        }
        if (const auto ov_it = tctx.decl_type_overrides.find({local_var.get(), names[i], i}); ov_it != tctx.decl_type_overrides.end()) {
            type = TypeEnvironment::MergeType(type, ov_it->second);
        }
        SyntaxTreeInterface *init_node = (i < exps.size()) ? exps[i].get() : nullptr;
        tctx.env.Define(names[i], type, init_node, local_var.get(), i, false);
        // 文件顶层局部变量（非试推断且作用域深度 <= 2）：
        // 数值类型记入 file_level_types_，供 RunTrialInference 重置 env 后重注入。
        // 绑定语义等同 C++ const：字面量与复杂初值（预处理降为 nil，真值在
        // __fakelua_init）均登记到 file_level_init_exps_，用户函数整槽再赋编译期拒绝。
        // 函数字面量初始化走 file_level_func_init_exps_（报「function」而非「constant」）。
        if (!tctx.IsTrialInference() && tctx.env.IsAtFileScope()) {
            if (IsNumericInferredType(type)) {
                file_level_types_[names[i]] = type;
            }
            if (i < exps.size() && IsFunctionDefExp(exps[i])) {
                file_level_func_init_exps_.insert(init_node);
            } else if (init_node) {
                file_level_init_exps_.insert(init_node);
            }
        }
    }

    // Infer types of extra expressions (when exps.size() > names.size())
    // In Lua, all expressions are evaluated even if their results are not assigned.
    for (size_t i = names.size(); i < exps.size(); ++i) {
        InferNode(exps[i], tctx);
    }

    return RecordType(current_map, local_var.get(), T_UNKNOWN);
}

InferredType TypeInferencer::InferAssign(const std::shared_ptr<SyntaxTreeAssign> &assign, TraversalContext &tctx) {
    const auto varlist = std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist());
    const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(assign->Explist());
    DEBUG_ASSERT(varlist && explist && !varlist->Vars().empty() && !explist->Exps().empty());

    DEBUG_ASSERT(varlist->Vars().size() == 1 && explist->Exps().size() == 1);// 预处理阶段已将多赋值拆分成单赋值

    const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(varlist->Vars()[0]);
    DEBUG_ASSERT(var && var->GetVarKind() == VarKind::kSimple);

    auto &current_map = tctx.current_map;
    const std::string name = var->GetName();
    InferredType current = T_DYNAMIC;

    const InferredType rhs_type = InferNode(explist->Exps()[0], tctx);

    if (ar_ && ar_->captured_var_nodes.contains(var.get())) {
        current = tctx.env.Update(name, T_DYNAMIC, current_map, tctx.SkipPostProcessing(), &tctx.decl_type_overrides, &tctx.any_decl_widened, tctx.loop_depth > 0);
    } else {
        current = tctx.env.Update(name, rhs_type, current_map, tctx.SkipPostProcessing(), &tctx.decl_type_overrides, &tctx.any_decl_widened, tctx.loop_depth > 0);
    }

    if (const auto *init = tctx.env.LookupInitNode(name)) {
        tctx.var_define_nodes[var.get()] = init;
        // 文件级 local 绑定 ≡ C++ const（字面量或复杂初值均然）。用户函数整槽再赋报错。
        // __fakelua_init 除外：复杂初值预处理成 nil 后只在那里写一次，是初始化不是再赋值。
        // 字段赋值 x.a=1 已预处理为 FAKELUA_SET_TABLE，不会进入本路径。
        if (!in_init_function_ && file_level_init_exps_.contains(init)) {
            ThrowFakeluaException(std::format("cannot reassign file-level constant '{}' at {}", name, SyntaxTreeLocationStr(file_name_, assign)));
        }
        // 函数字面量初始化的文件级 local：名字绑定到函数（读取处直接构造闭包），
        // 没有可写槽位。再赋值在 CGen 生成对右值赋值的非法 C，在解释器里被静默忽略。
        if (!in_init_function_ && file_level_func_init_exps_.contains(init)) {
            ThrowFakeluaException(std::format("cannot reassign file-level function '{}' at {}", name, SyntaxTreeLocationStr(file_name_, assign)));
        }
    }

    // 文件级 local function / 单名 function 声明：同上按函数绑定拒绝再赋值。
    // 这两类声明没有进 env，用 env.Has 排除函数内同名局部变量/形参的合法赋值。
    if (!in_init_function_ && !tctx.env.Has(name) && file_level_func_names_.contains(name)) {
        ThrowFakeluaException(std::format("cannot reassign file-level function '{}' at {}", name, SyntaxTreeLocationStr(file_name_, assign)));
    }

    current_map[var.get()] = current;
    return RecordType(current_map, assign.get(), current);
}

InferredType TypeInferencer::InferForLoop(const std::shared_ptr<SyntaxTreeForLoop> &for_loop, TraversalContext &tctx) {
    const InferredType begin_type = InferNode(for_loop->ExpBegin(), tctx);
    const InferredType end_type = InferNode(for_loop->ExpEnd(), tctx);
    const InferredType step_type = InferNode(for_loop->ExpStep(), tctx);

    // 根据循环边界的推断类型，分类确定循环变量类型：
    //   T_INT      — Lua 整数 for：init 与 step 为整数（limit 可以是 float）
    //   T_FLOAT    — 所有边界均为数值但非整数 for
    //   T_DYNAMIC  — 存在非数值边界
    const bool begin_valid = for_loop->ExpBegin() != nullptr;
    const bool end_valid = for_loop->ExpEnd() != nullptr;
    const bool step_numeric = !for_loop->ExpStep() || step_type == T_INT || step_type == T_FLOAT;
    const bool all_numeric_boundaries = begin_valid && end_valid && (begin_type == T_INT || begin_type == T_FLOAT) && (end_type == T_INT || end_type == T_FLOAT) && step_numeric;
    // Lua 5.4：init 与 step 都是整数时走整数 for（limit 可以是 float）。
    const bool lua_int_loop = begin_valid && begin_type == T_INT && (!for_loop->ExpStep() || step_type == T_INT) && (end_type == T_INT || end_type == T_FLOAT);
    const bool is_captured_loop = ar_ && ar_->captured_decl_vars.contains({for_loop.get(), for_loop->Name()});
    InferredType loop_var_type = is_captured_loop ? T_DYNAMIC : (lua_int_loop ? T_INT : (all_numeric_boundaries ? T_FLOAT : T_DYNAMIC));
    if (const auto ov_it = tctx.decl_type_overrides.find({for_loop.get(), for_loop->Name(), 0}); ov_it != tctx.decl_type_overrides.end()) {
        loop_var_type = TypeEnvironment::MergeType(loop_var_type, ov_it->second);
    }

    auto &current_map = tctx.current_map;
    tctx.env.EnterScope();
    tctx.env.Define(for_loop->Name(), loop_var_type, for_loop.get(), for_loop.get(), 0, false);
    ++tctx.loop_depth;
    InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(for_loop->Block()), false, tctx);
    --tctx.loop_depth;
    // 循环体内可能对循环变量重新赋值（例如 `a = "test"`），导致其类型
    // 从初始的 T_INT/T_FLOAT 拓宽为 T_DYNAMIC。此处重新查询循环变量的
    // 最终类型，以便 CGen 决定生成原生整型/浮点快路径还是 CVar 动态路径。
    const InferredType final_loop_var_type = is_captured_loop ? T_DYNAMIC : tctx.env.Lookup(for_loop->Name());
    tctx.env.ExitScope();

    return RecordType(current_map, for_loop.get(), final_loop_var_type);
}

InferredType TypeInferencer::InferForIn(const std::shared_ptr<SyntaxTreeForIn> &for_in, TraversalContext &tctx) {
    InferNode(for_in->Explist(), tctx);
    const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(for_in->Namelist());
    DEBUG_ASSERT(namelist);
    // For-in 循环变量是循环体作用域内的局部变量，必须先注入作用域。
    // 否则循环体中的赋值会错误地更新外层同名变量，导致类型污染。
    tctx.env.EnterScope();
    for (const auto &name: namelist->Names()) {
        tctx.env.Define(name, T_DYNAMIC);
    }
    ++tctx.loop_depth;
    InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(for_in->Block()), false, tctx);
    --tctx.loop_depth;
    tctx.env.ExitScope();
    return RecordType(tctx.current_map, for_in.get(), T_UNKNOWN);
}

InferredType TypeInferencer::InferWhile(const std::shared_ptr<SyntaxTreeWhile> &while_stmt, TraversalContext &tctx) {
    InferNode(while_stmt->Exp(), tctx);
    ++tctx.loop_depth;
    InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(while_stmt->Block()), true, tctx);
    --tctx.loop_depth;
    return RecordType(tctx.current_map, while_stmt.get(), T_UNKNOWN);
}

InferredType TypeInferencer::InferRepeat(const std::shared_ptr<SyntaxTreeRepeat> &repeat_stmt, TraversalContext &tctx) {
    // Lua 语义：until 条件可以访问 repeat 块内声明 of local 变量。
    // 因此必须在 until 条件推断完成之后再退出作用域，而不能在块结束时立即退出。
    tctx.env.EnterScope();
    ++tctx.loop_depth;
    InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(repeat_stmt->Block()), false, tctx);
    InferNode(repeat_stmt->Exp(), tctx);
    --tctx.loop_depth;
    tctx.env.ExitScope();
    return RecordType(tctx.current_map, repeat_stmt.get(), T_UNKNOWN);
}

InferredType TypeInferencer::InferIf(const std::shared_ptr<SyntaxTreeIf> &if_stmt, TraversalContext &tctx) {
    InferNode(if_stmt->Exp(), tctx);
    InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(if_stmt->Block()), true, tctx);
    if (const auto elseifs = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(if_stmt->ElseIfs())) {
        for (size_t i = 0; i < elseifs->ElseifSize(); ++i) {
            InferNode(elseifs->ElseifExp(i), tctx);
            InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(elseifs->ElseifBlock(i)), true, tctx);
        }
    }
    InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(if_stmt->ElseBlock()), true, tctx);
    return RecordType(tctx.current_map, if_stmt.get(), T_UNKNOWN);
}

InferredType TypeInferencer::InferExp(const std::shared_ptr<SyntaxTreeExp> &exp, TraversalContext &tctx) {
    const auto exp_kind = exp->GetExpKind();
    auto &current_map = tctx.current_map;

    switch (exp_kind) {
        case ExpKind::kNumber: {
            const auto &value = exp->ExpValue();
            int64_t dummy = 0;
            const auto ret = TryParseLuaIntLiteral(value, dummy) ? T_INT : T_FLOAT;
            return RecordType(current_map, exp.get(), ret);
        }
        case ExpKind::kPrefixExp: {
            const auto ret = InferNode(exp->Right(), tctx);
            return RecordType(current_map, exp.get(), ret);
        }
        case ExpKind::kBinop: {
            const auto left_type = InferNode(exp->Left(), tctx);
            const auto right_type = InferNode(exp->Right(), tctx);

            const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(exp->Op());
            DEBUG_ASSERT(op);
            const auto op_kind = op->GetOpKind();

            if (op_kind == BinOpKind::kOr) {
                // Pattern match Lua ternary: (cond and val1) or val2
                if (exp->Left()->Type() == SyntaxTreeType::Exp) {
                    if (const auto left_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(exp->Left()); left_exp && left_exp->GetExpKind() == ExpKind::kBinop) {
                        if (const auto left_op = std::dynamic_pointer_cast<SyntaxTreeBinop>(left_exp->Op()); left_op && left_op->GetOpKind() == BinOpKind::kAnd) {
                            const auto it = current_map.find(left_exp->Right().get());
                            if (const auto val1_type = (it != current_map.end()) ? it->second : T_DYNAMIC; IsNumericInferredType(val1_type) && IsNumericInferredType(right_type)) {
                                return RecordType(current_map, exp.get(), (val1_type == right_type) ? val1_type : T_FLOAT);
                            }
                            return RecordType(current_map, exp.get(), T_DYNAMIC);
                        }
                    }
                }
                return RecordType(current_map, exp.get(), (IsNumericInferredType(left_type) && IsNumericInferredType(right_type)) ? left_type : T_DYNAMIC);
            }

            if (left_type == T_DYNAMIC || right_type == T_DYNAMIC) {
                return RecordType(current_map, exp.get(), T_DYNAMIC);
            }

            switch (op_kind) {
                // 保持 INT+INT=INT、混合→FLOAT 语义的算术运算
                case BinOpKind::kPlus:
                case BinOpKind::kMinus:
                case BinOpKind::kStar:
                case BinOpKind::kDoubleSlash:
                case BinOpKind::kMod: {
                    if (left_type == T_INT && right_type == T_INT) {
                        return RecordType(current_map, exp.get(), T_INT);
                    }
                    DEBUG_ASSERT((left_type == T_INT || left_type == T_FLOAT) && (right_type == T_INT || right_type == T_FLOAT));
                    return RecordType(current_map, exp.get(), T_FLOAT);
                }

                // 结果始终为 FLOAT 的运算
                case BinOpKind::kSlash:
                case BinOpKind::kPow: {
                    DEBUG_ASSERT((left_type == T_INT || left_type == T_FLOAT) && (right_type == T_INT || right_type == T_FLOAT));
                    return RecordType(current_map, exp.get(), T_FLOAT);
                }

                // 位运算：Lua 5.4 会将整数浮点（如3.0）自动转为 int，
                // 结果始终为 T_INT。
                case BinOpKind::kBitAnd:
                case BinOpKind::kBitOr:
                case BinOpKind::kXor:
                case BinOpKind::kLeftShift:
                case BinOpKind::kRightShift: {
                    DEBUG_ASSERT(IsNumericInferredType(left_type) && IsNumericInferredType(right_type));
                    return RecordType(current_map, exp.get(), T_INT);
                }

                // AND/OR：Lua 中整数 and 浮点数始终为真值（包括 0），因此：
                //   a and b（a 为 T_INT/T_FLOAT）：a 始终为真，结果为 b → 类型为 right_type
                case BinOpKind::kAnd: {
                    DEBUG_ASSERT((left_type == T_INT || left_type == T_FLOAT) && (right_type == T_INT || right_type == T_FLOAT));
                    return RecordType(current_map, exp.get(), right_type);
                }

                // 比较运算与字符串连接：结果为 T_DYNAMIC
                case BinOpKind::kLess:
                case BinOpKind::kLessEqual:
                case BinOpKind::kMore:
                case BinOpKind::kMoreEqual:
                case BinOpKind::kEqual:
                case BinOpKind::kNotEqual:
                case BinOpKind::kConcat:
                    break;
                default:
                    ThrowFakeluaException("unexpected binary operator kind: " + std::to_string(static_cast<int>(op_kind)));
            }

            return RecordType(current_map, exp.get(), T_DYNAMIC);
        }
        case ExpKind::kUnop: {
            const auto operand_type = InferNode(exp->Right(), tctx);
            const auto op = std::dynamic_pointer_cast<SyntaxTreeUnop>(exp->Op());
            DEBUG_ASSERT(op);
            switch (const auto op_kind = op->GetOpKind()) {
                case UnOpKind::kMinus: {
                    TableKeyKind kind = TableKeyKind::kInt;
                    std::string canonical;
                    int64_t int_value = 0;
                    double float_value = 0;
                    if (ClassifyConstNumberExp(exp, kind, canonical, int_value, float_value)) {
                        return RecordType(current_map, exp.get(), ConstNumberExpIsIntValue(kind, exp) ? T_INT : T_FLOAT);
                    }
                    if (operand_type == T_INT) {
                        return RecordType(current_map, exp.get(), T_INT);
                    }
                    if (operand_type == T_FLOAT) {
                        return RecordType(current_map, exp.get(), T_FLOAT);
                    }
                    break;
                }
                case UnOpKind::kBitNot: {
                    // Lua 5.4 会将整数浮点自动转为 int，因此 ~T_FLOAT 也是合法的。
                    if (operand_type == T_INT || operand_type == T_FLOAT) {
                        return RecordType(current_map, exp.get(), T_INT);
                    }
                    break;
                }
                case UnOpKind::kNumberSign: {
                    // # 运算符始终返回整数（字符串字节数或表元素数）。
                    // 无论操作数是字符串还是表（均为 T_DYNAMIC），结果类型始终为 T_INT。
                    return RecordType(current_map, exp.get(), T_INT);
                }
                case UnOpKind::kNot: {
                    // not 运算符始终返回布尔值，对于类型推断视为 T_DYNAMIC。
                    break;
                }
                default:
                    ThrowFakeluaException("unexpected unary operator kind: " + std::to_string(static_cast<int>(op_kind)));
            }
            return RecordType(current_map, exp.get(), T_DYNAMIC);
        }
        case ExpKind::kNil:
        case ExpKind::kTrue:
        case ExpKind::kFalse:
        case ExpKind::kString:
        case ExpKind::kVarParams:
        case ExpKind::kFunctionDef:
        case ExpKind::kTableConstructor: {
            InferNode(exp->Right(), tctx);
            return RecordType(current_map, exp.get(), T_DYNAMIC);
        }
        default:
            ThrowFakeluaException("unexpected expression kind: " + std::to_string(static_cast<int>(exp_kind)));
    }
}

InferredType TypeInferencer::InferPrefixExp(const std::shared_ptr<SyntaxTreePrefixexp> &prefix_exp, TraversalContext &tctx) {
    const auto prefix_kind = prefix_exp->GetPrefixKind();
    InferredType ret = T_DYNAMIC;

    switch (prefix_kind) {
        case PrefixExpKind::kVar:
        case PrefixExpKind::kExp:
        case PrefixExpKind::kFunctionCall:
            ret = InferNode(prefix_exp->GetValue(), tctx);
            break;
        default:
            ThrowFakeluaException("unexpected prefix expression kind: " + std::to_string(static_cast<int>(prefix_kind)));
    }

    return RecordType(tctx.current_map, prefix_exp.get(), ret);
}

InferredType TypeInferencer::InferVar(const std::shared_ptr<SyntaxTreeVar> &var, TraversalContext &tctx) {
    auto &current_map = tctx.current_map;
    switch (var->GetVarKind()) {
        case VarKind::kSimple: {
            if (ar_ && ar_->captured_var_nodes.contains(var.get())) {
                if (const auto *init = tctx.env.LookupInitNode(var->GetName())) {
                    tctx.var_define_nodes[var.get()] = init;
                }
                return RecordType(current_map, var.get(), T_DYNAMIC);
            }
            const auto ret = tctx.env.Lookup(var->GetName());
            if (const auto *init = tctx.env.LookupInitNode(var->GetName())) {
                tctx.var_define_nodes[var.get()] = init;
            }
            return RecordType(current_map, var.get(), ret);
        }
        case VarKind::kSquare: {
            // 对于"方括号"变量，处理子表达式以便内部变量
            //（例如用作表索引的整型循环变量）被记录到 current_map，
            // 从而使 CGen 在生成变量引用时能通过 LookupNodeType 查到其原生类型，
            // 而不会在需要 CVar 的地方错误地发出原始 int64_t 变量名。
            if (const auto pe = var->GetPrefixexp()) {
                InferNode(pe, tctx);
            }
            if (const auto exp = var->GetExp()) {
                InferNode(exp, tctx);
            }
            return RecordType(current_map, var.get(), T_DYNAMIC);
        }
        case VarKind::kDot: {
            // 对于"点号"变量，处理前缀表达式子节点
            if (const auto pe = var->GetPrefixexp()) {
                InferNode(pe, tctx);
            }
            return RecordType(current_map, var.get(), T_DYNAMIC);
        }
        default:
            ThrowFakeluaException("unexpected variable kind: " + std::to_string(static_cast<int>(var->GetVarKind())));
    }
}

void TypeInferencer::InferBlock(const std::shared_ptr<SyntaxTreeBlock> &block, const bool new_scope, TraversalContext &tctx) {
    if (!block) {
        return;
    }

    if (new_scope) {
        tctx.env.EnterScope();
    }

    for (const auto &stmt: block->Stmts()) {
        InferNode(stmt, tctx);
    }

    auto &current_map = tctx.current_map;

    if (!tctx.SkipPostProcessing()) {
        for (const auto &stmt: block->Stmts()) {
            if (stmt->Type() == SyntaxTreeType::LocalVar) {
                const auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
                const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(local_var->Namelist());
                DEBUG_ASSERT(namelist);
                std::vector<SyntaxTreeInterfacePtr> exps;
                if (const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(local_var->Explist())) {
                    exps = explist->Exps();
                }
                const auto &names = namelist->Names();
                for (size_t i = 0; i < names.size(); ++i) {
                    if (i < exps.size()) {
                        current_map[exps[i].get()] = tctx.env.Lookup(names[i]);
                    }
                }
            }
        }
    }

    current_map[block.get()] = T_UNKNOWN;
    if (new_scope) {
        tctx.env.ExitScope();
    }
}

// ===========================================================================
// 第三部分：特化与数学参数识别逻辑
// ===========================================================================

bool TypeInferencer::IsEligibleForMathSpec(const SyntaxTreeInterfacePtr &block_node, const AnalysisResult &ar) const {
    if (!block_node) {
        return true;
    }
    const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(block_node);
    DEBUG_ASSERT(block);
    for (const auto &stmt: block->Stmts()) {
        switch (stmt->Type()) {
            case SyntaxTreeType::Return: {
                const auto ret = std::dynamic_pointer_cast<SyntaxTreeReturn>(stmt);
                const auto el = ret->Explist() ? std::dynamic_pointer_cast<SyntaxTreeExplist>(ret->Explist()) : nullptr;
                // 裸 return（0 个返回值）：特化返回类型会退化为 CVar，通用返回路径可正确处理。
                if (!el || el->Exps().empty()) {
                    break;
                }
                const auto &ret_exps = el->Exps();
                // 多值返回：标量特化体只返回一个 int64_t/double，额外返回值在调用约定层
                // 无法承载（特化体内会生成 return FlMakeMulti(...) 导致 C 编译失败，
                // 即使编译通过 dispatcher/调用点也会丢值）。
                if (ret_exps.size() > 1) {
                    return false;
                }
                // 唯一返回值是尾位置 vararg 展开（return ...）：实际元数随调用者变化，排除。
                // 唯一返回值是尾位置函数调用（return f()）：特化体经 CompileNumericExp
                // 直发被调的标量特化，故仅当 f 的有效返回数静态可知恰好为 1 时才安全。
                // 被调按词法作用域解析：形参/局部变量，或与文件级函数同名的嵌套函数，不算 1。
                const auto &only = ret_exps[0];
                if (IsVarargExp(only)) {
                    return false;
                }
                if (IsFunctionCallExp(only)) {
                    const auto eff_it = ar.return_call_effective_returns.find(only.get());
                    if (eff_it == ar.return_call_effective_returns.end() || eff_it->second != 1) {
                        return false;
                    }
                }
                break;
            }
            case SyntaxTreeType::If: {
                const auto if_node = std::dynamic_pointer_cast<SyntaxTreeIf>(stmt);
                if (!IsEligibleForMathSpec(if_node->Block(), ar)) {
                    return false;
                }
                if (const auto elseifs = if_node->ElseIfs()) {
                    const auto el = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(elseifs);
                    for (const auto &blk: el->ElseifBlocks()) {
                        if (!IsEligibleForMathSpec(blk, ar)) {
                            return false;
                        }
                    }
                }
                if (if_node->ElseBlock() && !IsEligibleForMathSpec(if_node->ElseBlock(), ar)) {
                    return false;
                }
                break;
            }
            case SyntaxTreeType::While: {
                const auto while_node = std::dynamic_pointer_cast<SyntaxTreeWhile>(stmt);
                if (!IsEligibleForMathSpec(while_node->Block(), ar)) {
                    return false;
                }
                break;
            }
            case SyntaxTreeType::Repeat: {
                const auto rep = std::dynamic_pointer_cast<SyntaxTreeRepeat>(stmt);
                if (!IsEligibleForMathSpec(rep->Block(), ar)) {
                    return false;
                }
                break;
            }
            case SyntaxTreeType::ForLoop: {
                const auto for_loop = std::dynamic_pointer_cast<SyntaxTreeForLoop>(stmt);
                if (!IsEligibleForMathSpec(for_loop->Block(), ar)) {
                    return false;
                }
                break;
            }
            case SyntaxTreeType::ForIn: {
                const auto for_in = std::dynamic_pointer_cast<SyntaxTreeForIn>(stmt);
                if (!IsEligibleForMathSpec(for_in->Block(), ar)) {
                    return false;
                }
                break;
            }
            case SyntaxTreeType::Block:
                // do...end 块：递归检查其内部的 return。
                if (!IsEligibleForMathSpec(stmt, ar)) {
                    return false;
                }
                break;
            case SyntaxTreeType::Assign:
            case SyntaxTreeType::LocalVar:
            case SyntaxTreeType::LocalFunction:
            case SyntaxTreeType::Function:
            case SyntaxTreeType::FunctionCall:
            case SyntaxTreeType::Break:
            case SyntaxTreeType::Continue:
            case SyntaxTreeType::Goto:
            case SyntaxTreeType::Label:
            case SyntaxTreeType::Empty:
                // 不含外层函数的 return（嵌套函数定义不递归进入）。
                break;
            default:
                ThrowFakeluaException(std::format("IsEligibleForMathSpec: unexpected statement type {}", SyntaxTreeTypeToString(stmt->Type())));
        }
    }
    return true;
}

TypeInferencer::MathFuncInfoMap TypeInferencer::IdentifyMathParams(const ParseResult &pr, InferResult &ir, const AnalysisResult &ar) {
    MathFuncInfoMap math_func_info;
    const auto function_infos = CollectFunctionSpecInfos(pr);

    // 多轮迭代直到无新的数学参数被发现（解决函数处理顺序依赖问题）。
    // 发现阶段跳过 InferBlock 后处理，保留算术表达式节点的真实推断类型，
    // 使 CheckArithmeticTypeChanges 能正确检测改善/退化。
    for (int pass = 0; pass < kMaxSpecIterations; ++pass) {
        bool new_discovery = false;
        for (const auto &info: function_infos) {
            // 已知数学函数，跳过重复发现。
            if (ir.math_param_positions.contains(info.name)) {
                continue;
            }
            // 返回形态资格检查：多返回值/尾位置展开的函数只能走通用 CVar 变体，
            // 标量特化体会生成 return FlMakeMulti(...) 这类非法 C（见 FAKELUA_JIT_BUG_REPORT 缺陷 1）。
            if (!IsEligibleForMathSpec(info.block, ar)) {
                continue;
            }
            // baseline：所有参数均假设为 T_DYNAMIC；all_int：所有参数均假设为 T_INT。
            // 两次推断的对比用于判断该函数的算术表达式是否能因参数类型已知而改善。
            const auto baseline = RunTrialInference(info.block, info.params, MakeAssumedParamTypes(info.params, "", T_DYNAMIC, T_DYNAMIC), nullptr, nullptr, true, ir.var_define_nodes);
            const auto all_int = RunTrialInference(info.block, info.params, MakeAssumedParamTypes(info.params, "", T_INT, T_INT), nullptr, nullptr, true, ir.var_define_nodes);
            const auto math_indices = FindMathParamIndices(info, baseline, all_int, ir.math_param_positions, ir.var_define_nodes);

            if (math_indices.empty()) {
                continue;
            }
            if (math_indices.size() > kMaxMathSpecializedParams) {
                LOG_DEBUG(s_, "engine", "TypeInferencer: {} math params for {} exceeds limit {}, treating all as dynamic", math_indices.size(), info.name, kMaxMathSpecializedParams);
                continue;
            }
            ir.math_param_positions[info.name] = math_indices;
            math_func_info[info.name] = info;
            new_discovery = true;
            LOG_DEBUG(s_, "engine", "TypeInferencer: {} math params for {} (pass {})", math_indices.size(), info.name, pass);
        }
        if (!new_discovery) {
            break;
        }
    }

    return math_func_info;
}

namespace {

bool IsStaticallyNonNumericExp(const SyntaxTreeInterfacePtr &node) {
    if (!node || node->Type() != SyntaxTreeType::Exp) return false;
    const auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
    if (!exp) return false;
    switch (exp->GetExpKind()) {
        case ExpKind::kNil:
        case ExpKind::kTrue:
        case ExpKind::kFalse:
        case ExpKind::kString:
        case ExpKind::kTableConstructor:
        case ExpKind::kFunctionDef:
            return true;
        case ExpKind::kPrefixExp: {
            const auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(exp->Right());
            if (pe && pe->GetPrefixKind() == PrefixExpKind::kExp) {
                return IsStaticallyNonNumericExp(pe->GetValue());
            }
            return false;
        }
        case ExpKind::kUnop: {
            const auto op = std::dynamic_pointer_cast<SyntaxTreeUnop>(exp->Op());
            return op && op->GetOpKind() == UnOpKind::kNot;
        }
        case ExpKind::kBinop: {
            const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(exp->Op());
            if (!op) return false;
            switch (op->GetOpKind()) {
                case BinOpKind::kConcat:
                case BinOpKind::kLess:
                case BinOpKind::kLessEqual:
                case BinOpKind::kMore:
                case BinOpKind::kMoreEqual:
                case BinOpKind::kEqual:
                case BinOpKind::kNotEqual:
                    return true;
                case BinOpKind::kAnd:
                    return IsStaticallyNonNumericExp(exp->Right());
                case BinOpKind::kOr:
                    return IsStaticallyNonNumericExp(exp->Left()) && IsStaticallyNonNumericExp(exp->Right());
                default:
                    return false;
            }
        }
        default:
            return false;
    }
}

bool IsParamCompatibleWithMathSpec(const SyntaxTreeInterfacePtr &func_block, const std::string &param_name,
                                   const std::unordered_map<const SyntaxTreeInterface *, const SyntaxTreeInterface *> &var_define_nodes) {
    std::unordered_set<const SyntaxTreeInterface *> non_numeric_inits;
    std::unordered_set<std::string> reassigned_locals;
    WalkSyntaxTree(func_block, [&](const SyntaxTreeInterfacePtr &n) {
        if (!n) return;
        if (n->Type() == SyntaxTreeType::LocalVar) {
            const auto lv = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(n);
            const auto el = lv ? std::dynamic_pointer_cast<SyntaxTreeExplist>(lv->Explist()) : nullptr;
            if (el) {
                for (const auto &e: el->Exps()) {
                    if (IsStaticallyNonNumericExp(e)) {
                        non_numeric_inits.insert(e.get());
                    }
                }
            }
        } else if (n->Type() == SyntaxTreeType::Assign) {
            const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(n);
            const auto vl = assign ? std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist()) : nullptr;
            const auto el = assign ? std::dynamic_pointer_cast<SyntaxTreeExplist>(assign->Explist()) : nullptr;
            if (vl && !vl->Vars().empty() && el && !el->Exps().empty()) {
                const auto v = std::dynamic_pointer_cast<SyntaxTreeVar>(vl->Vars()[0]);
                if (v && v->GetVarKind() == VarKind::kSimple && !IsStaticallyNonNumericExp(el->Exps()[0])) {
                    reassigned_locals.insert(v->GetName());
                }
            }
        }
    });

    std::function<bool(const SyntaxTreeInterfacePtr &, bool &)> check_stmt = [&](const SyntaxTreeInterfacePtr &stmt, bool &shadowed) -> bool {
        if (!stmt) return true;
        switch (stmt->Type()) {
            case SyntaxTreeType::Block: {
                const auto blk = std::dynamic_pointer_cast<SyntaxTreeBlock>(stmt);
                if (!blk) return true;
                bool inner_shadowed = shadowed;
                for (const auto &s: blk->Stmts()) {
                    if (!check_stmt(s, inner_shadowed)) return false;
                }
                return true;
            }
            case SyntaxTreeType::LocalVar: {
                const auto lv = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
                if (const auto nl = lv ? std::dynamic_pointer_cast<SyntaxTreeNamelist>(lv->Namelist()) : nullptr) {
                    for (const auto &n: nl->Names()) {
                        if (n == param_name) shadowed = true;
                    }
                }
                return true;
            }
            case SyntaxTreeType::LocalFunction: {
                const auto lf = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(stmt);
                if (lf && lf->Name() == param_name) shadowed = true;
                return true;
            }
            case SyntaxTreeType::Assign: {
                if (shadowed) return true;
                const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(stmt);
                const auto vl = assign ? std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist()) : nullptr;
                const auto el = assign ? std::dynamic_pointer_cast<SyntaxTreeExplist>(assign->Explist()) : nullptr;
                if (!vl || vl->Vars().empty() || !el || el->Exps().empty()) return true;
                const auto v = std::dynamic_pointer_cast<SyntaxTreeVar>(vl->Vars()[0]);
                if (!v || v->GetVarKind() != VarKind::kSimple || v->GetName() != param_name) return true;
                const auto &rhs = el->Exps()[0];
                if (IsStaticallyNonNumericExp(rhs)) {
                    return false;
                }
                if (rhs && rhs->Type() == SyntaxTreeType::Exp) {
                    const auto rexp = std::dynamic_pointer_cast<SyntaxTreeExp>(rhs);
                    if (rexp && rexp->GetExpKind() == ExpKind::kPrefixExp) {
                        const auto rpe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(rexp->Right());
                        if (rpe && rpe->GetPrefixKind() == PrefixExpKind::kVar) {
                            const auto rvar = std::dynamic_pointer_cast<SyntaxTreeVar>(rpe->GetValue());
                            if (rvar && rvar->GetVarKind() == VarKind::kSimple && !reassigned_locals.contains(rvar->GetName())) {
                                if (const auto dit = var_define_nodes.find(rvar.get()); dit != var_define_nodes.end() && non_numeric_inits.contains(dit->second)) {
                                    return false;
                                }
                            }
                        }
                    }
                }
                return true;
            }
            case SyntaxTreeType::If: {
                const auto if_node = std::dynamic_pointer_cast<SyntaxTreeIf>(stmt);
                {
                    bool s = shadowed;
                    if (!check_stmt(if_node->Block(), s)) return false;
                }
                if (const auto elseifs = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(if_node->ElseIfs())) {
                    for (const auto &eblk: elseifs->ElseifBlocks()) {
                        bool s = shadowed;
                        if (!check_stmt(eblk, s)) return false;
                    }
                }
                if (if_node->ElseBlock()) {
                    bool s = shadowed;
                    if (!check_stmt(if_node->ElseBlock(), s)) return false;
                }
                return true;
            }
            case SyntaxTreeType::While: {
                bool s = shadowed;
                return check_stmt(std::dynamic_pointer_cast<SyntaxTreeWhile>(stmt)->Block(), s);
            }
            case SyntaxTreeType::Repeat: {
                bool s = shadowed;
                return check_stmt(std::dynamic_pointer_cast<SyntaxTreeRepeat>(stmt)->Block(), s);
            }
            case SyntaxTreeType::ForLoop: {
                const auto fl = std::dynamic_pointer_cast<SyntaxTreeForLoop>(stmt);
                bool s = shadowed || (fl->Name() == param_name);
                return check_stmt(fl->Block(), s);
            }
            case SyntaxTreeType::ForIn: {
                const auto fi = std::dynamic_pointer_cast<SyntaxTreeForIn>(stmt);
                bool s = shadowed;
                if (const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(fi->Namelist())) {
                    for (const auto &n: nl->Names()) {
                        if (n == param_name) s = true;
                    }
                }
                return check_stmt(fi->Block(), s);
            }
            default:
                return true;
        }
    };

    bool root_shadowed = false;
    return check_stmt(func_block, root_shadowed);
}

}// namespace

std::vector<int> TypeInferencer::FindMathParamIndices(const FunctionSpecInfo &info, const EvalTypeSnapshot &baseline, const EvalTypeSnapshot &all_int,
                                                      const std::unordered_map<std::string, std::vector<int>> &known_math_positions,
                                                      std::unordered_map<const SyntaxTreeInterface *, const SyntaxTreeInterface *> &var_define_nodes) {
    std::vector<int> math_indices;
    // 快速剪枝：若全 T_INT 与 baseline 无改善，函数不具备特化价值。
    if (!CheckArithmeticTypeChanges(all_int, baseline, info.block, true, known_math_positions)) {
        return math_indices;
    }

    for (int i = 0; i < static_cast<int>(info.params.size()); ++i) {
        if (!IsParamCompatibleWithMathSpec(info.block, info.params[i], var_define_nodes)) {
            continue;
        }
        // without_p：除 p_i 为 T_DYNAMIC 外，其余参数均为 T_INT。
        const auto without_p_assumed = MakeAssumedParamTypes(info.params, info.params[i], T_DYNAMIC, T_INT);
        // 若去掉 p_i 后算术/比较/for-loop 退化，则 p_i 是数学参数。
        if (const auto without_p_map = RunTrialInference(info.block, info.params, without_p_assumed, nullptr, nullptr, true, var_define_nodes);
            CheckArithmeticTypeChanges(all_int, without_p_map, info.block, false, known_math_positions)) {
            math_indices.push_back(i);
        }
    }
    return math_indices;
}

void TypeInferencer::GenerateInitialSnapshots(InferResult &ir, const MathFuncInfoMap &math_func_info) {
    for (const auto &[func_name, func_data]: math_func_info) {
        const auto &func_block = func_data.block;
        const auto &func_params = func_data.params;
        const auto &math_indices = ir.math_param_positions.at(func_name);
        const int num_specs = 1 << static_cast<int>(math_indices.size());

        auto &snapshots = ir.specialization_snapshots[func_name];
        snapshots.resize(static_cast<size_t>(num_specs));
        auto &param_types = ir.specialization_param_types[func_name];
        param_types.resize(static_cast<size_t>(num_specs));

        for (int bitmask = 0; bitmask < num_specs; ++bitmask) {
            // 构造参数类型假设：非数学参数为 T_DYNAMIC，数学参数按 bitmask 分配
            auto assumed = MakeSpecializedParamTypes(func_params, math_indices, bitmask);
            snapshots[static_cast<size_t>(bitmask)] = RunTrialInference(func_block, func_params, assumed, nullptr, nullptr, false, ir.var_define_nodes, &param_types[static_cast<size_t>(bitmask)]);
        }
    }
}

EvalTypeSnapshot TypeInferencer::RunTrialInference(const SyntaxTreeInterfacePtr &func_block, const std::vector<std::string> &params, const std::unordered_map<std::string, InferredType> &assumed_types,
                                                   const std::unordered_map<std::string, std::vector<int>> *math_positions,
                                                   const std::unordered_map<std::string, std::vector<InferredType>> *assumed_ret, bool skip_post_processing,
                                                   std::unordered_map<const SyntaxTreeInterface *, const SyntaxTreeInterface *> &var_define_nodes,
                                                   std::unordered_map<std::string, InferredType> *out_param_types) {
    // 构造试推断上下文，沿调用链传递给 ResolveCallReturnType。
    TrialInferenceContext ctx;
    ctx.math_positions = math_positions;
    ctx.assumed_ret = assumed_ret;
    ctx.skip_post_processing = skip_post_processing;

    EvalTypeSnapshot prev_map;
    EvalTypeSnapshot current_map;
    DeclOverrideMap decl_overrides;
    std::unordered_map<std::string, InferredType> final_param_types;

    for (int round = 0; round < kMaxSpecIterations; ++round) {
        // 每轮清除 func_block 节点在 current_map 中的旧条目，保证推断从干净状态开始。
        current_map.clear();

        // 以假定的参数类型初始化 trial 环境；同时注入文件级数值常量，
        // 使函数体能看到正确的文件级局部变量类型（T_INT/T_FLOAT）。
        TypeEnvironment env;
        for (const auto &[fname, ftype]: file_level_types_) {
            env.Define(fname, ftype);
        }
        for (size_t pi = 0; pi < params.size(); ++pi) {
            const auto &p = params[pi];
            const bool is_cap = ar_ && ar_->captured_decl_vars.contains({func_block.get(), p});
            const auto it = assumed_types.find(p);
            InferredType init_t = (!is_cap && it != assumed_types.end()) ? it->second : T_DYNAMIC;
            if (!is_cap) {
                if (const auto ov_it = decl_overrides.find({func_block.get(), p, pi}); ov_it != decl_overrides.end()) {
                    init_t = TypeEnvironment::MergeType(init_t, ov_it->second);
                }
            }
            env.Define(p, init_t, nullptr, func_block.get(), pi, !is_cap);
        }

        // 运行函数体类型推断（不新开作用域，参数已在当前作用域中定义）。
        // Trial 推断不消费 shadow 信息（shadow 只与 AST 结构相关，主推断已覆盖），
        // 但 TraversalContext 需要一个引用，因此用丢弃式的容器占位。
        std::set<std::pair<const SyntaxTreeInterface *, std::string>> dummy_shadowed_decls;
        TraversalContext tctx{current_map, env, &ctx, var_define_nodes, dummy_shadowed_decls, std::move(decl_overrides), false};
        InferBlock(std::dynamic_pointer_cast<SyntaxTreeBlock>(func_block), false, tctx);
        decl_overrides = std::move(tctx.decl_type_overrides);

        final_param_types.clear();
        for (const auto &p: params) {
            final_param_types[p] = env.Lookup(p);
        }

        // 快照本轮推断结果：为未被推断触及的节点补 T_UNKNOWN，
        // 使 curr_map 与 prev_map 具有相同的键集，从而能直接比较。
        EvalTypeSnapshot curr_map;
        curr_map.reserve(current_map.size() + 64);
        WalkSyntaxTree(func_block, [&](const SyntaxTreeInterfacePtr &n) {
            const auto it = current_map.find(n.get());
            curr_map[n.get()] = (it != current_map.end()) ? it->second : T_UNKNOWN;
        });

        if (curr_map == prev_map && !tctx.any_decl_widened) {
            // 已达到不动点，提前退出。
            break;
        }
        prev_map = std::move(curr_map);
    }

    if (out_param_types != nullptr) {
        *out_param_types = std::move(final_param_types);
    }
    return prev_map;
}

std::unordered_map<std::string, TypeInferencer::FuncRetInfo> TypeInferencer::BuildFunctionReturnCache(const MathFuncInfoMap &math_func_info) const {
    std::unordered_map<std::string, FuncRetInfo> func_ret_cache;
    for (const auto &[func_name, func_data]: math_func_info) {
        FuncRetInfo ret_info;
        ret_info.ends_with_return = CollectReturnExps(func_data.block, ret_info.ret_exps);
        func_ret_cache[func_name] = std::move(ret_info);
    }
    return func_ret_cache;
}

void TypeInferencer::InferSpecializationReturnTypes(InferResult &ir, const MathFuncInfoMap &math_func_info, const std::unordered_map<std::string, FuncRetInfo> &func_ret_cache) {
    // 乐观初始值：所有特化版本均假设返回 T_INT。
    for (const auto &[func_name, math_params]: ir.math_param_positions) {
        ir.specialization_return_types[func_name].assign(static_cast<size_t>(1 << static_cast<int>(math_params.size())), T_INT);
    }

    for (int round = 0; round < kMaxSpecIterations; ++round) {
        bool changed = false;
        for (const auto &[func_name, func_data]: math_func_info) {
            const auto &func_block = func_data.block;
            const auto &func_params = func_data.params;
            const auto &math_indices = ir.math_param_positions.at(func_name);
            const auto &ret_info = func_ret_cache.at(func_name);
            const int num_specs = 1 << static_cast<int>(math_indices.size());

            for (int bitmask = 0; bitmask < num_specs; ++bitmask) {
                // 以当前 assumed_ret 为提示重新运行试推断，生成精确快照。
                auto assumed = MakeSpecializedParamTypes(func_params, math_indices, bitmask);
                std::unordered_map<std::string, InferredType> new_param_types;
                auto new_snapshot = RunTrialInference(func_block, func_params, assumed, &ir.math_param_positions, &ir.specialization_return_types, false, ir.var_define_nodes, &new_param_types);

                // 从新快照中直接读取 return 表达式节点的类型。
                const auto new_ret = ComputeReturnTypeFromSnapshot(new_snapshot, ret_info);

                // 若快照、返回类型或形参体内槽类型有变化，则更新并标记 changed。
                const auto bitmask_sz = static_cast<size_t>(bitmask);
                auto &cur_ret = ir.specialization_return_types[func_name][bitmask_sz];
                auto &cur_param_types = ir.specialization_param_types[func_name][bitmask_sz];
                if (auto &cur_snap = ir.specialization_snapshots[func_name][bitmask_sz]; new_ret != cur_ret || new_snapshot != cur_snap || new_param_types != cur_param_types) {
                    cur_ret = new_ret;
                    cur_snap = std::move(new_snapshot);
                    cur_param_types = std::move(new_param_types);
                    changed = true;
                }
            }
        }
        if (!changed) {
            break;
        }
    }
}

// ===========================================================================
// 第四部分：AST 分析与辅助工具函数
// ===========================================================================

std::unordered_map<std::string, InferredType> TypeInferencer::MakeAssumedParamTypes(const std::vector<std::string> &params, const std::string &special_param, const InferredType special_type,
                                                                                    const InferredType default_type) const {
    std::unordered_map<std::string, InferredType> assumed;
    for (const auto &param: params) {
        assumed[param] = (!special_param.empty() && param == special_param) ? special_type : default_type;
    }
    return assumed;
}

std::unordered_map<std::string, InferredType> TypeInferencer::MakeSpecializedParamTypes(const std::vector<std::string> &params, const std::vector<int> &math_indices, const int bitmask) const {
    std::unordered_map<std::string, InferredType> assumed;
    for (const auto &p: params) {
        assumed[p] = T_DYNAMIC;
    }
    for (int i = 0; i < static_cast<int>(math_indices.size()); ++i) {
        assumed[params[static_cast<size_t>(math_indices[i])]] = (MathParamKindOf(bitmask, i) == kMathParamFloat) ? T_FLOAT : T_INT;
    }
    return assumed;
}

bool TypeInferencer::IsArithmeticExpr(const SyntaxTreeInterfacePtr &node) const {
    if (node->Type() != SyntaxTreeType::Exp) {
        return false;
    }
    const auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
    if (exp->GetExpKind() == ExpKind::kBinop) {
        const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(exp->Op());
        DEBUG_ASSERT(op);
        const auto k = op->GetOpKind();
        return k == BinOpKind::kPlus || k == BinOpKind::kMinus || k == BinOpKind::kStar || k == BinOpKind::kSlash || k == BinOpKind::kDoubleSlash || k == BinOpKind::kPow || k == BinOpKind::kMod ||
               k == BinOpKind::kBitAnd || k == BinOpKind::kXor || k == BinOpKind::kBitOr || k == BinOpKind::kLeftShift || k == BinOpKind::kRightShift;
    }
    if (exp->GetExpKind() == ExpKind::kUnop) {
        const auto op = std::dynamic_pointer_cast<SyntaxTreeUnop>(exp->Op());
        DEBUG_ASSERT(op);
        // 一元负号：-T_INT=T_INT，-T_FLOAT=T_FLOAT，随参数类型改变。
        // 按位取反：~T_INT=T_INT，仅对整数参数有意义。
        return op->GetOpKind() == UnOpKind::kMinus || op->GetOpKind() == UnOpKind::kBitNot;
    }
    return false;
}

bool TypeInferencer::IsNativeComparisonExpr(const SyntaxTreeInterfacePtr &node) const {
    if (node->Type() != SyntaxTreeType::Exp) {
        return false;
    }
    const auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
    if (exp->GetExpKind() != ExpKind::kBinop) {
        return false;
    }
    const auto op = std::dynamic_pointer_cast<SyntaxTreeBinop>(exp->Op());
    DEBUG_ASSERT(op);
    const auto k = op->GetOpKind();
    return k == BinOpKind::kLess || k == BinOpKind::kLessEqual || k == BinOpKind::kMore || k == BinOpKind::kMoreEqual;
}

namespace {

// 统一的节点类型变化检测：谓词为真时检查节点在 typed_map/compare_map 间的类型变化。
// 合并了原 CheckArithmeticNodeChange 和 CheckForLoopNodeChange 的共同模式。
bool CheckNodeChangeCommon(const SyntaxTreeInterfacePtr &node, const EvalTypeSnapshot &typed_map, const EvalTypeSnapshot &compare_map, const bool improvement_mode,
                           const std::function<bool(const SyntaxTreeInterfacePtr &)> &predicate) {
    if (!predicate(node)) {
        return false;
    }
    const auto it_typed = typed_map.find(node.get());
    const auto it_compare = compare_map.find(node.get());
    DEBUG_ASSERT(it_typed != typed_map.end() && it_compare != compare_map.end());
    return IsNumericInferredType(it_typed->second) && (improvement_mode ? (it_compare->second == T_DYNAMIC) : (it_compare->second != it_typed->second));
}

}// namespace

bool TypeInferencer::CheckArithmeticNodeChange(const SyntaxTreeInterfacePtr &node, const EvalTypeSnapshot &typed_map, const EvalTypeSnapshot &compare_map, const bool improvement_mode) const {
    return CheckNodeChangeCommon(node, typed_map, compare_map, improvement_mode, [this](const SyntaxTreeInterfacePtr &n) { return IsArithmeticExpr(n); });
}

bool TypeInferencer::CheckComparisonNodeChange(const SyntaxTreeInterfacePtr &node, const EvalTypeSnapshot &typed_map, const EvalTypeSnapshot &compare_map, const bool improvement_mode) const {
    if (!IsNativeComparisonExpr(node)) {
        return false;
    }
    const auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
    const auto left = exp->Left();
    const auto right = exp->Right();
    DEBUG_ASSERT(left && right);
    const auto lt_typed = typed_map.find(left.get());
    const auto rt_typed = typed_map.find(right.get());
    const auto lt_compare = compare_map.find(left.get());
    const auto rt_compare = compare_map.find(right.get());
    DEBUG_ASSERT(lt_typed != typed_map.end() && rt_typed != typed_map.end() && lt_compare != compare_map.end() && rt_compare != compare_map.end());
    if (IsNumericInferredType(lt_typed->second) && IsNumericInferredType(rt_typed->second)) {
        if (improvement_mode) {
            return (lt_compare->second == T_DYNAMIC || rt_compare->second == T_DYNAMIC);
        } else {
            return (lt_compare->second != lt_typed->second || rt_compare->second != rt_typed->second);
        }
    }
    return false;
}

bool TypeInferencer::CheckForLoopNodeChange(const SyntaxTreeInterfacePtr &node, const EvalTypeSnapshot &typed_map, const EvalTypeSnapshot &compare_map, const bool improvement_mode) const {
    return CheckNodeChangeCommon(node, typed_map, compare_map, improvement_mode, [](const SyntaxTreeInterfacePtr &n) { return n->Type() == SyntaxTreeType::ForLoop; });
}

bool TypeInferencer::CheckCallNodeChange(const SyntaxTreeInterfacePtr &node, const EvalTypeSnapshot &typed_map, const EvalTypeSnapshot &compare_map,
                                         const std::unordered_map<std::string, std::vector<int>> &math_param_positions) const {
    if (node->Type() != SyntaxTreeType::FunctionCall) {
        return false;
    }
    const auto fc = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(node);
    if (!fc) {
        return false;
    }
    // 只处理 callee(args) 这种简单直接调用。方法调用 obj:m(args)、对调用结果再调用
    // f():m(args)、成员调用 a.b(args) 的被调者都不是简单变量名，必须提前返回：
    // 否则下面的 dynamic_pointer_cast 得到空指针，Release 下 DEBUG_ASSERT 被编译掉，
    // 会在空指针上取名字而崩溃（issue #36）。
    if (!fc->Name().empty()) {
        return false;
    }
    const auto callee_pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(fc->prefixexp());
    if (!callee_pe || callee_pe->GetPrefixKind() != PrefixExpKind::kVar) {
        return false;
    }
    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(callee_pe->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kSimple) {
        return false;
    }
    if (ar_ && ar_->callee_names.contains(fc.get()) && ar_->callee_names.at(fc.get()).empty()) {
        return false;
    }
    const auto &callee_name = callee_var->GetName();
    if (const auto math_it = math_param_positions.find(callee_name); math_it != math_param_positions.end()) {
        const auto args_ptr = std::dynamic_pointer_cast<SyntaxTreeArgs>(fc->Args());
        DEBUG_ASSERT(args_ptr);
        const auto raw_args = ExtractCallRawArgs(args_ptr);
        for (const int param_pos: math_it->second) {
            if (param_pos >= static_cast<int>(raw_args.size())) {
                return false;
            }
            const auto &arg = raw_args[static_cast<size_t>(param_pos)];
            const auto it_typed = typed_map.find(arg.get());
            const auto it_comp = compare_map.find(arg.get());
            DEBUG_ASSERT(it_typed != typed_map.end() && it_comp != compare_map.end());
            if ((it_typed->second == T_INT || it_typed->second == T_FLOAT) && it_comp->second != it_typed->second) {
                return true;
            }
        }
        return false;
    }
    return false;
}

bool TypeInferencer::CheckArithmeticTypeChanges(const EvalTypeSnapshot &typed_map, const EvalTypeSnapshot &compare_map, const SyntaxTreeInterfacePtr &func_block, const bool improvement_mode,
                                                const std::unordered_map<std::string, std::vector<int>> &math_param_positions) const {
    bool found = false;
    WalkSyntaxTree(func_block, [&](const SyntaxTreeInterfacePtr &node) {
        if (found) {
            return;
        }
        if (CheckArithmeticNodeChange(node, typed_map, compare_map, improvement_mode) || CheckComparisonNodeChange(node, typed_map, compare_map, improvement_mode) ||
            CheckForLoopNodeChange(node, typed_map, compare_map, improvement_mode) || CheckCallNodeChange(node, typed_map, compare_map, math_param_positions)) {
            found = true;
        }
    });
    return found;
}

std::vector<TypeInferencer::FunctionSpecInfo> TypeInferencer::CollectFunctionSpecInfos(const ParseResult &pr) const {
    std::vector<FunctionSpecInfo> infos;
    const auto chunk = pr.chunk;
    DEBUG_ASSERT(chunk && chunk->Type() == SyntaxTreeType::Block);

    const auto top_block = std::dynamic_pointer_cast<SyntaxTreeBlock>(chunk);
    for (const auto &stmt: top_block->Stmts()) {
        std::string name;
        SyntaxTreeInterfacePtr funcbody;
        if (stmt->Type() == SyntaxTreeType::Function) {
            const auto func = std::dynamic_pointer_cast<SyntaxTreeFunction>(stmt);
            const auto funcname = std::dynamic_pointer_cast<SyntaxTreeFuncname>(func->Funcname());
            const auto fnlist = std::dynamic_pointer_cast<SyntaxTreeFuncnamelist>(funcname->FuncNameList());
            name = fnlist->Funcnames()[0];
            funcbody = func->Funcbody();
        } else if (stmt->Type() == SyntaxTreeType::LocalFunction) {
            const auto func = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(stmt);
            name = func->Name();
            funcbody = func->Funcbody();
        }
        if (name.empty() || !funcbody) {
            continue;
        }
        const auto funcbody_ptr = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(funcbody);
        const auto parlist_node = funcbody_ptr->Parlist();
        if (!parlist_node) {
            continue;
        }
        const auto parlist_ptr = std::dynamic_pointer_cast<SyntaxTreeParlist>(parlist_node);
        const auto namelist_node = parlist_ptr->Namelist();
        DEBUG_ASSERT(namelist_node);
        const auto params = std::dynamic_pointer_cast<SyntaxTreeNamelist>(namelist_node)->Names();
        DEBUG_ASSERT(!params.empty());
        FunctionSpecInfo info;
        info.name = name;
        info.block = funcbody_ptr->Block();
        info.params = params;
        infos.emplace_back(std::move(info));
    }
    return infos;
}

bool TypeInferencer::AllPathsReturn(const SyntaxTreeInterfacePtr &block_node) const {
    DEBUG_ASSERT(block_node);
    const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(block_node);
    if (!block || block->Stmts().empty()) {
        return false;
    }
    switch (const auto &last = block->Stmts().back(); last->Type()) {
        case SyntaxTreeType::Return:
            return true;
        case SyntaxTreeType::Block:
            // do...end 块：无条件执行（不同于 if/while 可能跳过），内部可含任意控制流。
            // 若其所有路径均以 return 结束，则外层函数视为已返回。
            return AllPathsReturn(last);
        case SyntaxTreeType::If: {
            const auto if_node = std::dynamic_pointer_cast<SyntaxTreeIf>(last);
            // if 分支必须返回。
            if (!AllPathsReturn(if_node->Block())) {
                return false;
            }
            // 所有 elseif 分支必须返回。
            if (const auto elseifs = if_node->ElseIfs()) {
                const auto el = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(elseifs);
                for (const auto &blk: el->ElseifBlocks()) {
                    if (!AllPathsReturn(blk)) {
                        return false;
                    }
                }
            }
            // 必须有 else 分支且它也返回，否则无法保证所有路径均返回。
            if (!if_node->ElseBlock()) {
                return false;
            }
            return AllPathsReturn(if_node->ElseBlock());
        }
        case SyntaxTreeType::Assign:
        case SyntaxTreeType::LocalVar:
        case SyntaxTreeType::LocalFunction:
        case SyntaxTreeType::Function:
        case SyntaxTreeType::FunctionCall:
        case SyntaxTreeType::While:
        case SyntaxTreeType::Repeat:
        case SyntaxTreeType::ForLoop:
        case SyntaxTreeType::ForIn:
        case SyntaxTreeType::Break:
        case SyntaxTreeType::Continue:
        case SyntaxTreeType::Goto:
        case SyntaxTreeType::Label:
        case SyntaxTreeType::Empty:
            return false;
        default:
            ThrowFakeluaException(std::format("AllPathsReturn: unexpected statement type {}", SyntaxTreeTypeToString(last->Type())));
    }
}

bool TypeInferencer::CollectReturnExps(const SyntaxTreeInterfacePtr &block_node, std::vector<SyntaxTreeInterfacePtr> &ret_exps) const {
    if (!block_node) {
        return false;
    }
    const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(block_node);
    DEBUG_ASSERT(block);
    const auto &stmts = block->Stmts();
    if (stmts.empty()) {
        return false;
    }
    const bool ends_with_return = AllPathsReturn(block_node);
    for (const auto &stmt: stmts) {
        switch (stmt->Type()) {
            case SyntaxTreeType::Return: {
                const auto ret = std::dynamic_pointer_cast<SyntaxTreeReturn>(stmt);
                const auto el = std::dynamic_pointer_cast<SyntaxTreeExplist>(ret->Explist());
                ret_exps.push_back((el && !el->Exps().empty()) ? el->Exps()[0] : nullptr);
                break;
            }
            case SyntaxTreeType::If: {
                const auto if_node = std::dynamic_pointer_cast<SyntaxTreeIf>(stmt);
                CollectReturnExps(if_node->Block(), ret_exps);
                if (const auto elseifs = if_node->ElseIfs()) {
                    const auto el = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(elseifs);
                    for (const auto &blk: el->ElseifBlocks()) {
                        CollectReturnExps(blk, ret_exps);
                    }
                }
                CollectReturnExps(if_node->ElseBlock(), ret_exps);
                break;
            }
            case SyntaxTreeType::While: {
                const auto while_node = std::dynamic_pointer_cast<SyntaxTreeWhile>(stmt);
                CollectReturnExps(while_node->Block(), ret_exps);
                break;
            }
            case SyntaxTreeType::Repeat: {
                const auto rep = std::dynamic_pointer_cast<SyntaxTreeRepeat>(stmt);
                CollectReturnExps(rep->Block(), ret_exps);
                break;
            }
            case SyntaxTreeType::ForLoop: {
                const auto for_loop = std::dynamic_pointer_cast<SyntaxTreeForLoop>(stmt);
                CollectReturnExps(for_loop->Block(), ret_exps);
                break;
            }
            case SyntaxTreeType::ForIn: {
                const auto for_in = std::dynamic_pointer_cast<SyntaxTreeForIn>(stmt);
                CollectReturnExps(for_in->Block(), ret_exps);
                break;
            }
            case SyntaxTreeType::Block:
                // do...end 块：递归收集其内部的 return 表达式。
                CollectReturnExps(stmt, ret_exps);
                break;
            case SyntaxTreeType::Assign:
            case SyntaxTreeType::LocalVar:
            case SyntaxTreeType::LocalFunction:
            case SyntaxTreeType::Function:
            case SyntaxTreeType::FunctionCall:
            case SyntaxTreeType::Break:
            case SyntaxTreeType::Continue:
            case SyntaxTreeType::Goto:
            case SyntaxTreeType::Label:
            case SyntaxTreeType::Empty:
                // 不含 return，无需递归。
                break;
            default:
                ThrowFakeluaException(std::format("CollectReturnExps: unexpected statement type {}", SyntaxTreeTypeToString(stmt->Type())));
        }
    }
    return ends_with_return;
}

InferredType TypeInferencer::ResolveCallReturnType(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const TraversalContext &tctx) const {
    if (!tctx.IsTrialInference() || !tctx.ctx->math_positions || !tctx.ctx->assumed_ret) {
        return T_DYNAMIC;
    }
    // 提取被调函数名（仅支持简单形式 callee(...)，方法调用形式不处理）。
    // 这里必须真判断而不能只靠 DEBUG_ASSERT：f():m() 的被调者是一个函数调用节点，
    // dynamic_pointer_cast 会得到空指针，Release 下会在空指针上取名字而崩溃。
    if (!fc->Name().empty()) {
        return T_DYNAMIC;
    }
    const auto callee_pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(fc->prefixexp());
    if (!callee_pe || callee_pe->GetPrefixKind() != PrefixExpKind::kVar) {
        return T_DYNAMIC;
    }
    const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(callee_pe->GetValue());
    if (!callee_var || callee_var->GetVarKind() != VarKind::kSimple) {
        return T_DYNAMIC;
    }
    if (ar_ && ar_->callee_names.contains(fc.get()) && ar_->callee_names.at(fc.get()).empty()) {
        return T_DYNAMIC;
    }
    const auto &callee_name = callee_var->GetName();
    if (tctx.env.Has(callee_name)) {
        return T_DYNAMIC;
    }

    const auto math_it = tctx.ctx->math_positions->find(callee_name);
    if (math_it == tctx.ctx->math_positions->end()) {
        return T_DYNAMIC;
    }
    const auto ret_it = tctx.ctx->assumed_ret->find(callee_name);
    DEBUG_ASSERT(ret_it != tctx.ctx->assumed_ret->end());

    // 从已推断的实参类型（tctx.current_map 中已由 InferNode(Args) 填充）构造 bitmask。
    const auto args_ptr = std::dynamic_pointer_cast<SyntaxTreeArgs>(fc->Args());
    DEBUG_ASSERT(args_ptr);
    const auto raw_args = ExtractCallRawArgs(args_ptr);
    const auto &math_params = math_it->second;

    int bitmask = 0;
    for (int i = 0; i < static_cast<int>(math_params.size()); ++i) {
        const int param_pos = math_params[static_cast<size_t>(i)];
        if (param_pos >= static_cast<int>(raw_args.size())) {
            return T_DYNAMIC;
        }
        const auto arg_it = tctx.current_map.find(raw_args[static_cast<size_t>(param_pos)].get());
        DEBUG_ASSERT(arg_it != tctx.current_map.end());
        if (arg_it->second == T_FLOAT) {
            bitmask |= (1 << i);
        } else if (arg_it->second != T_INT) {
            // 实参不是数值类型，无法确定特化 bitmask。
            return T_DYNAMIC;
        }
    }

    const auto &ret_types = ret_it->second;
    DEBUG_ASSERT(bitmask < static_cast<int>(ret_types.size()));
    return ret_types[static_cast<size_t>(bitmask)];
}

InferredType TypeInferencer::ComputeReturnTypeFromSnapshot(const EvalTypeSnapshot &snapshot, const FuncRetInfo &ret_info) const {
    if (!ret_info.ends_with_return || ret_info.ret_exps.empty()) {
        return T_DYNAMIC;
    }
    InferredType actual_ret = T_INT;// 乐观初值
    for (const auto &ret_exp: ret_info.ret_exps) {
        if (!ret_exp) {
            // nullptr 代表显式的 nil return（return 无表达式）。
            return T_DYNAMIC;
        }
        const auto inferred = [&]() {
            if (const auto it = snapshot.find(ret_exp.get()); it != snapshot.end()) {
                return it->second;
            }
            return T_DYNAMIC;
        }();
        if (inferred == T_FLOAT) {
            if (actual_ret == T_INT) {
                actual_ret = T_FLOAT;
            }
        } else if (inferred != T_INT) {
            return T_DYNAMIC;
        }
    }
    return actual_ret;
}

void TypeInferencer::CollectGlobalConstVars(const ParseResult &pr, const EvalTypeSnapshot &current_map, InferResult &ir) {
    DEBUG_ASSERT(pr.chunk->Type() == SyntaxTreeType::Block);
    const auto block = std::dynamic_pointer_cast<SyntaxTreeBlock>(pr.chunk);
    for (const auto &stmt: block->Stmts()) {
        if (stmt->Type() == SyntaxTreeType::LocalVar) {
            const auto [names, exps] = UnpackLocalVar(stmt);
            for (size_t i = 0; i < names.size(); ++i) {
                InferredType type = T_DYNAMIC;
                if (i < exps.size()) {
                    if (auto it = current_map.find(exps[i].get()); it != current_map.end()) {
                        type = it->second;
                    }
                }
                ir.global_const_vars[names[i]] = type;
            }
        }
    }
}

void TypeInferencer::MergeFieldsInto(std::vector<TableFieldInfo> &dst, const std::vector<TableFieldInfo> &src) {
    // 按 key 描述符去重并集：已存在则保留 dst 条目（不覆盖），否则追加。
    std::unordered_set<std::string> dst_descs;
    for (const auto &f: dst) {
        dst_descs.insert(TableFieldDescriptor(f));
    }
    for (const auto &f: src) {
        const auto desc = TableFieldDescriptor(f);
        if (!dst_descs.contains(desc)) {
            dst.push_back(f);
            dst_descs.insert(desc);
        }
    }
}

bool TypeInferencer::BuildCtorFields(const SyntaxTreeInterfacePtr &tc, std::vector<TableFieldInfo> &out) {
    out.clear();
    if (!tc || tc->Type() != SyntaxTreeType::TableConstructor) return false;
    const auto tc_ptr = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(tc);
    if (!tc_ptr->Fieldlist()) return false;
    const auto fieldlist = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(tc_ptr->Fieldlist());
    if (!fieldlist) return false;

    struct Entry {
        TableFieldInfo info;
        std::string desc;
    };

    std::unordered_map<std::string, Entry> unique;
    std::vector<std::string> order;
    int array_idx = 1;

    for (const auto &field: fieldlist->Fields()) {
        const auto fp = std::dynamic_pointer_cast<SyntaxTreeField>(field);
        if (!fp) return false;

        TableFieldInfo f;
        f.type = T_DYNAMIC;// 类型由 CGen 在 emit 时重新推导，这里只关心 key 布局
        std::string desc;

        if (fp->GetFieldKind() == FieldKind::kObject) {
            f.key = fp->Name();
            f.key_kind = TableKeyKind::kString;
            f.c_field_name = SpecStringFieldCName(f.key);
            desc = "S_" + f.key;
        } else {
            // FieldKind::kArray
            if (fp->Key() == nullptr) {
                // 隐式索引：值不能是函数调用或 varargs（可能多返回）
                auto val_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(fp->Value());
                if (val_exp) {
                    if (val_exp->GetExpKind() == ExpKind::kPrefixExp) {
                        auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(val_exp->Right());
                        if (pe && pe->GetPrefixKind() == PrefixExpKind::kFunctionCall) return false;
                        if (pe && pe->GetPrefixKind() == PrefixExpKind::kVar) {
                            auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe->GetValue());
                            if (var && var->GetVarKind() == VarKind::kSimple && var->GetName().rfind("__fakelua_vararg_", 0) == 0) return false;
                        }
                    } else if (val_exp->GetExpKind() == ExpKind::kVarParams) {
                        return false;
                    }
                }
                f.key = std::to_string(array_idx);
                f.key_kind = TableKeyKind::kInt;
                f.c_field_name = "_int_" + f.key;
                f.int_value = array_idx;
                desc = "I_" + f.key;
                array_idx++;
            } else {
                const auto key_exp = std::dynamic_pointer_cast<SyntaxTreeExp>(fp->Key());
                if (!key_exp) return false;
                auto kind = key_exp->GetExpKind();
                if (kind == ExpKind::kString) {
                    f.key = key_exp->ExpValue();
                    f.key_kind = TableKeyKind::kString;
                    f.c_field_name = SpecStringFieldCName(f.key);
                    desc = "S_" + f.key;
                } else if (kind == ExpKind::kTrue) {
                    f.key = "true";
                    f.key_kind = TableKeyKind::kBool;
                    f.c_field_name = "_bool_true";
                    f.bool_value = true;
                    desc = "B_true";
                } else if (kind == ExpKind::kFalse) {
                    f.key = "false";
                    f.key_kind = TableKeyKind::kBool;
                    f.c_field_name = "_bool_false";
                    f.bool_value = false;
                    desc = "B_false";
                } else {
                    TableKeyKind nkind = TableKeyKind::kInt;
                    std::string canonical;
                    int64_t int_value = 0;
                    double float_value = 0;
                    if (!ClassifyConstNumberExp(key_exp, nkind, canonical, int_value, float_value)) {
                        return false;// 非静态 key
                    }
                    if (nkind == TableKeyKind::kInt) {
                        f.key = canonical;
                        f.key_kind = TableKeyKind::kInt;
                        f.int_value = int_value;
                        std::string sanitized = f.key;
                        std::replace(sanitized.begin(), sanitized.end(), '-', '_');
                        f.c_field_name = "_int_" + sanitized;
                        desc = "I_" + f.key;
                    } else {
                        f.key = canonical;
                        f.key_kind = TableKeyKind::kFloat;
                        std::string sanitized = canonical;
                        std::replace(sanitized.begin(), sanitized.end(), '.', '_');
                        std::replace(sanitized.begin(), sanitized.end(), '-', '_');
                        std::replace(sanitized.begin(), sanitized.end(), '+', '_');
                        f.c_field_name = "_float_" + sanitized;
                        f.float_value = float_value;
                        desc = "F_" + f.key;
                    }
                }
            }
        }

        if (!unique.contains(desc)) {
            unique[desc] = {f, desc};
            order.push_back(desc);
        } else {
            ThrowFakeluaException(std::format("duplicate key in table constructor: {}", desc.substr(2)));
        }
    }

    out.reserve(order.size());
    for (const auto &d: order) {
        out.push_back(unique[d].info);
    }
    UniquifySpecFieldCNames(out);
    return true;
}

void TypeInferencer::AnalyzeTableShapes(const SyntaxTreeInterfacePtr &chunk, InferResult &ir) {
    // 流不敏感的 per-variable 字段并集分析（函数级隔离）。
    // 原理：为让 if-else 两分支构造的不同 shape table（如 {x} 和 {y}）能统一到同一
    // 结构体布局，每个 constructor 必须按其目标变量的「所有赋值字段并集」来 emit。
    // 这样两分支的 constructor 产生相同的 spec-type-name（由字段签名决定），
    // CGen 侧 Phase 1 的字符串比较 join 自然判定为一致并保留，字段访问走 FL_SPEC。
    // optional 标记：某字段在当前 constructor 字面量中不存在（由兄弟分支贡献），
    // CGen emit 时需显式 nil 初始化该字段，避免 temp allocator 不清零导致的未定义读。
    // 函数级隔离：不同函数的局部变量即使同名也独立分析，避免跨函数并集导致
    // shape 膨胀（如 test_table_basic 的 {1..5} 和 test_table_string_keys 的
    // {name,age,city} 被错误合并成 15 字段结构体）。嵌套函数体进入时压栈、退出时清栈。

    std::unordered_map<const SyntaxTreeInterface *, std::vector<TableFieldInfo>> ctor_own_fields;

    struct FuncAnalysisArena {
        std::unordered_map<const SyntaxTreeInterface *, std::string> ctor_target_vars;
        std::unordered_map<std::string, std::vector<TableFieldInfo>> var_fields;
    };

    std::vector<std::shared_ptr<FuncAnalysisArena>> frames;
    std::vector<int> frame_stack;
    auto PushFrame = [&]() {
        const int idx = static_cast<int>(frames.size());
        frames.push_back(std::make_shared<FuncAnalysisArena>());
        frame_stack.push_back(idx);
    };
    auto PopFrame = [&]() {
        if (frame_stack.size() > 1) {
            frame_stack.pop_back();
        }
    };
    PushFrame();// 顶层 frame（文件级 / __fakelua_init）

    // 辅助：从 table constructor 节点构建 own_fields 并登记
    auto RecordCtorNode = [&](const SyntaxTreeInterfacePtr &tc) -> const SyntaxTreeInterface * {
        if (!tc || tc->Type() != SyntaxTreeType::TableConstructor) return nullptr;
        std::vector<TableFieldInfo> own;
        if (!BuildCtorFields(tc, own) || own.empty()) return nullptr;
        const auto *key = tc.get();
        ctor_own_fields[key] = std::move(own);
        return key;
    };
    // 辅助：若 exp 是 table constructor 表达式，提取其 tc 节点并登记
    auto record_ctor_exp = [&](const SyntaxTreeInterfacePtr &exp) -> const SyntaxTreeInterface * {
        if (!exp || exp->Type() != SyntaxTreeType::Exp) return nullptr;
        auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
        if (!e || e->GetExpKind() != ExpKind::kTableConstructor) return nullptr;
        // SyntaxTreeExp 将 table constructor 存于 Right()
        return RecordCtorNode(e->Right());
    };

    // 延迟处理：LocalVar / Assign 需要在子节点遍历完毕后才能调用
    // MergeFieldsInto，因为 ctor_own_fields 由遍历 Exp 子节点时填充。
    struct PendingVarCtor {
        std::string var_name;
        SyntaxTreeInterfacePtr exp;
        int frame_idx;
    };

    std::vector<PendingVarCtor> pending_var_ctors;

    std::function<void(const SyntaxTreeInterfacePtr &)> walk_shapes = [&](const SyntaxTreeInterfacePtr &sub_root) {
        WalkSyntaxTreePruned(sub_root, [&](const SyntaxTreeInterfacePtr &node) -> bool {
            if (!node) return false;
            switch (node->Type()) {
                case SyntaxTreeType::TableConstructor:
                    RecordCtorNode(node);
                    return true;
                case SyntaxTreeType::Exp: {
                    auto exp = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
                    if (exp->GetExpKind() == ExpKind::kTableConstructor) {
                        RecordCtorNode(exp->Right());
                    }
                    return true;
                }
                case SyntaxTreeType::Function: {
                    if (node.get() == sub_root.get()) return true;
                    PushFrame();
                    walk_shapes(std::dynamic_pointer_cast<SyntaxTreeFunction>(node)->Funcbody());
                    PopFrame();
                    return false;
                }
                case SyntaxTreeType::LocalFunction: {
                    if (node.get() == sub_root.get()) return true;
                    PushFrame();
                    walk_shapes(std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(node)->Funcbody());
                    PopFrame();
                    return false;
                }
                case SyntaxTreeType::FunctionDef: {
                    if (node.get() == sub_root.get()) return true;
                    PushFrame();
                    walk_shapes(std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(node)->Funcbody());
                    PopFrame();
                    return false;
                }
                case SyntaxTreeType::LocalVar: {
                    auto lv = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(node);
                    const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(lv->Namelist());
                    const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(lv->Explist());
                    if (namelist && explist) {
                        const auto &names = namelist->Names();
                        const auto &exps = explist->Exps();
                        const int frame_idx = frame_stack.back();
                        for (size_t i = 0; i < names.size() && i < exps.size(); ++i) {
                            pending_var_ctors.push_back({names[i], exps[i], frame_idx});
                        }
                    }
                    return true;
                }
                case SyntaxTreeType::Assign: {
                    auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(node);
                    const auto varlist = std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist());
                    const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(assign->Explist());
                    if (varlist && explist && !explist->Exps().empty()) {
                        const auto v = varlist->Vars().empty() ? nullptr : std::dynamic_pointer_cast<SyntaxTreeVar>(varlist->Vars()[0]);
                        if (v && v->GetVarKind() == VarKind::kSimple) {
                            pending_var_ctors.push_back({v->GetName(), explist->Exps()[0], frame_stack.back()});
                        }
                    }
                    return true;
                }
                default:
                    return true;
            }
        });
    };
    walk_shapes(chunk);

    // 后处理：此时所有子节点已遍历，ctor_own_fields 已填充完毕
    for (const auto &pending: pending_var_ctors) {
        if (const auto *tc_key = record_ctor_exp(pending.exp)) {
            auto &frame = *frames[static_cast<size_t>(pending.frame_idx)];
            frame.ctor_target_vars[tc_key] = pending.var_name;
            MergeFieldsInto(frame.var_fields[pending.var_name], ctor_own_fields[tc_key]);
        }
    }

    // 并集后同一变量上 ["a-b"] 与 a_b 会落到相同 C 名，必须再 uniquify，
    // 否则 optional FL_SET_SPEC 会写到错误的 struct 字段。
    for (const auto &frame_ptr: frames) {
        for (auto &[name, fields]: frame_ptr->var_fields) {
            (void) name;
            UniquifySpecFieldCNames(fields);
        }
    }

    // 为每个登记过的 constructor 节点计算其应 emit 的合并字段布局
    for (const auto &[tc_key, own]: ctor_own_fields) {
        TableSpecInfo info;
        info.can_specialize = true;

        std::unordered_set<std::string> own_descs;
        for (const auto &f: own) {
            own_descs.insert(TableFieldDescriptor(f));
        }

        // 在所有函数 frame 中查找该 ctor 的目标变量（ctor 节点唯一，只可能在一个 frame 中）
        const std::vector<TableFieldInfo> *merged_ptr = nullptr;
        for (const auto &frame_ptr: frames) {
            const auto &frame = *frame_ptr;
            const auto tv_it = frame.ctor_target_vars.find(tc_key);
            if (tv_it != frame.ctor_target_vars.end()) {
                merged_ptr = &frame.var_fields.at(tv_it->second);
                break;
            }
        }

        if (merged_ptr != nullptr) {
            // 有目标变量：用变量的字段并集作为布局，标记 optional
            info.fields = *merged_ptr;
            for (auto &f: info.fields) {
                if (!own_descs.contains(TableFieldDescriptor(f))) {
                    f.optional = true;
                } else {
                    f.optional = false;
                }
            }
        } else {
            // 无目标变量（如函数参数、返回值）：用自身字段，全部 non-optional
            info.fields = own;
        }
        ir.table_spec_infos[tc_key] = std::move(info);
    }
}

// ===========================================================================
// 流敏感 table 特化前向分析
// ===========================================================================
// 为目标：为每个 Var(kSquare)/Var(kDot)「读」引用节点标注"在该程序点上，该变量的 spec
// 类型名（空串 = dynamic）"。CGen 在 CompileVar 中通过 var_spec_annotations[node] 读取，
// 不再自行维护 table_spec_types_ / global_table_spec_types_。
// 状态 (FlowState)：
//   local : 变量名 → spec 类型名。每函数清空；if-else 汇合时各分支一致才保留。
//   global: 顶层 chunk（即 __fakelua_init 函数）的局部变量 → spec 类型名，跨函数持久。
//           跨函数写入条件等价于 CGen "cur_spec_func_name_.empty() || ==__fakelua_init"：
//           即任意 __fakelua_init 内赋值（顶层 chunk 编译）写入 global；其它函数仅写 local。
//           每个函数内同样在 if-else 汇合时按 local 规则合并。
// 读取优先级 local -> global 对应 GetSpecTypeForVar 的两级 map 查找。
// 语义关键：对同一被赋值变量，CGen 为字面量构造器引用的是合并布局（ir.table_spec_infos），
// 这与 AnalyzeTableShapes 的跨分支字段并集一致 → if 两分支即使构造字面量字段不同也产出同一
// spec 类型名，汇合后自然保留。fcn-call / varargs 多返回值一律降为空（不设 spec）。

std::string TypeInferencer::LookupSpec(const FlowState &st, const std::string &name) {
    if (name.empty()) return "";
    if (auto it = st.local.find(name); it != st.local.end()) return it->second;
    if (auto git = st.global.find(name); git != st.global.end()) return git->second;
    return "";
}

std::string TypeInferencer::SpecFromRhs(const SyntaxTreeInterfacePtr &exp, const FlowState &st, const InferResult &ir) {
    // 只有 Exp 能是构造器 / 前缀引用 / 字面量。
    if (!exp || exp->Type() != SyntaxTreeType::Exp) return "";
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    const auto kind = e->GetExpKind();

    // 情形 1：字面量构造器。用合并布局（若可特化且登记过）。
    if (kind == ExpKind::kTableConstructor) {
        const auto tc = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(e->Right());
        if (!tc) return "";
        const auto it = ir.table_spec_infos.find(tc.get());
        if (it == ir.table_spec_infos.end()) return "";
        if (it->second.fields.empty()) return "";
        return ComputeTableSpecName(it->second.fields);
    }

    // 情形 2：简单变量拷贝 — 与 CGen 的 table_spec_types_.find(copy) 等价。
    const auto name = GetSimpleVarName(exp);
    if (!name.empty()) return LookupSpec(st, name);

    // 情形 3：函数调用 / varargs / 二元运算… 一律 dynamic。
    return "";
}

void TypeInferencer::AnnotateExprs(const SyntaxTreeInterfacePtr &node, FlowState &st, InferResult &ir, const FlowContext &fctx) {
    if (!fctx.emit || !node) return;

    switch (node->Type()) {
        case SyntaxTreeType::Var: {
            const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(node);
            const auto var_kind = var->GetVarKind();
            if (var_kind == VarKind::kSquare || var_kind == VarKind::kDot) {
                // 字段读：receiver 指代的变量在其程序点上应取到的 spec 类型名。
                // 以 prefixexp 节点为 key，与 CGen 在 GetSpecTypeForVar(pe) 处的查找保持一致。
                const SyntaxTreeInterfacePtr receiver = var->GetPrefixexp();
                if (receiver) {
                    const auto receiver_name = GetSimpleVarName(receiver);
                    const auto spec = LookupSpec(st, receiver_name);
                    if (!spec.empty()) {
                        ir.var_spec_annotations[receiver.get()] = spec;
                    }
                    // CGen 会通过 CompileExp 继续编译 prefixexp 子表达式：若它本身是 Var 字段读，
                    // 则会被单独再调一次 CompileVar + GetSpecTypeForVar，故这里也递归前缀以逐层标注。
                    AnnotateExprs(receiver, st, ir, fctx);
                }
            }
            if (var_kind == VarKind::kSquare) {
                // 下标表达式里可能含字段读。
                AnnotateExprs(var->GetExp(), st, ir, fctx);
            }
            return;
        }
        case SyntaxTreeType::FunctionCall: {
            const auto fc = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(node);
            // FAKELUA_SET_TABLE(t, key, val)：receiver 是 args[0] 里的 prefixExp。
            if (const auto pf = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(fc->prefixexp())) {
                if (pf->GetPrefixKind() == PrefixExpKind::kVar) {
                    const auto fn_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pf->GetValue());
                    if (fn_var && fn_var->GetVarKind() == VarKind::kSimple && fn_var->GetName() == "FAKELUA_SET_TABLE") {
                        const auto args = std::dynamic_pointer_cast<SyntaxTreeArgs>(fc->Args());
                        if (args && args->GetArgsKind() == ArgsKind::kExpList) {
                            const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(args->Explist());
                            if (explist && !explist->Exps().empty()) {
                                const auto first = explist->Exps()[0];
                                const auto recv_name = GetSimpleVarName(first);
                                const auto spec = LookupSpec(st, recv_name);
                                if (!spec.empty()) {
                                    ir.var_spec_annotations[first.get()] = spec;
                                }
                                AnnotateExprs(first, st, ir, fctx);
                                for (size_t ai = 1; ai < explist->Exps().size(); ++ai) {
                                    AnnotateExprs(explist->Exps()[ai], st, ir, fctx);
                                }
                            }
                        }
                        return;
                    }
                }
            }
            // 普通调用：遍历前缀与参数，捕获其内的字段读。
            AnnotateExprs(fc->prefixexp(), st, ir, fctx);
            AnnotateExprs(fc->Args(), st, ir, fctx);
            return;
        }
        case SyntaxTreeType::Args: {
            const auto args = std::dynamic_pointer_cast<SyntaxTreeArgs>(node);
            AnnotateExprs(args->Explist(), st, ir, fctx);
            AnnotateExprs(args->Tableconstructor(), st, ir, fctx);
            AnnotateExprs(args->String(), st, ir, fctx);
            return;
        }
        case SyntaxTreeType::ExpList: {
            const auto el = std::dynamic_pointer_cast<SyntaxTreeExplist>(node);
            for (const auto &exp: el->Exps()) AnnotateExprs(exp, st, ir, fctx);
            return;
        }
        case SyntaxTreeType::Exp: {
            const auto exp_node = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
            const auto k = exp_node->GetExpKind();
            if (k == ExpKind::kPrefixExp) {
                AnnotateExprs(exp_node->Right(), st, ir, fctx);
            } else if (k == ExpKind::kBinop) {
                AnnotateExprs(exp_node->Left(), st, ir, fctx);
                AnnotateExprs(exp_node->Right(), st, ir, fctx);
            } else if (k == ExpKind::kUnop) {
                AnnotateExprs(exp_node->Right(), st, ir, fctx);
            } else if (k == ExpKind::kTableConstructor) {
                // 构造器字段值里可能包含字段读。
                const auto tc = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(exp_node->Right());
                if (tc) AnnotateExprs(tc->Fieldlist(), st, ir, fctx);
            } else if (k == ExpKind::kFunctionDef) {
                const auto fdef = std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(exp_node->Right());
                if (fdef && fdef->Funcbody() && fctx.mutated_captured_defs) {
                    std::unordered_set<std::string> enclosing;
                    for (const auto &[lname, _]: st.local) enclosing.insert(lname);
                    FlowFuncBody(fdef->Funcbody(), st.global, enclosing, *fctx.mutated_captured_defs, ir);
                }
            }
            return;
        }
        case SyntaxTreeType::FieldList: {
            const auto fl = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(node);
            for (const auto &field: fl->Fields()) AnnotateExprs(field, st, ir, fctx);
            return;
        }
        case SyntaxTreeType::Field: {
            const auto field_node = std::dynamic_pointer_cast<SyntaxTreeField>(node);
            AnnotateExprs(field_node->Key(), st, ir, fctx);
            AnnotateExprs(field_node->Value(), st, ir, fctx);
            return;
        }
        case SyntaxTreeType::PrefixExp: {
            const auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(node);
            AnnotateExprs(pe->GetValue(), st, ir, fctx);
            return;
        }
        case SyntaxTreeType::TableConstructor: {
            const auto tc = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(node);
            AnnotateExprs(tc->Fieldlist(), st, ir, fctx);
            return;
        }
        case SyntaxTreeType::Return: {
            const auto ret = std::dynamic_pointer_cast<SyntaxTreeReturn>(node);
            AnnotateExprs(ret->Explist(), st, ir, fctx);
            return;
        }
        default:
            return;
    }
}

namespace {

void DeclareFlowLocal(const std::string &name, const std::string &spec, TypeInferencer::FlowState &st, TypeInferencer::FlowContext &fctx) {
    if (!fctx.is_top_level && !fctx.scope_saved_locals.empty()) {
        auto &saved = fctx.scope_saved_locals.back();
        if (!saved.contains(name)) {
            if (const auto it = st.local.find(name); it != st.local.end()) {
                saved[name] = it->second;
            } else {
                saved[name] = std::nullopt;
            }
        }
    }
    if (fctx.is_top_level) {
        if (spec.empty()) {
            st.local.erase(name);
            st.global.erase(name);
        } else {
            st.local[name] = spec;
            st.global[name] = spec;
        }
    } else {
        // 函数局部始终保留 st.local[name]（空串代表 dynamic），防止同名遮蔽回退到 st.global。
        st.local[name] = spec;
    }
}

void RestoreFlowScope(TypeInferencer::FlowState &st, const std::unordered_map<std::string, std::optional<std::string>> &saved) {
    for (const auto &[name, prev]: saved) {
        if (prev.has_value()) {
            st.local[name] = *prev;
        } else {
            st.local.erase(name);
        }
    }
}

TypeInferencer::FlowState UnwindFlowStateToLoopDepth(const TypeInferencer::FlowState &st, const TypeInferencer::FlowContext &fctx) {
    TypeInferencer::FlowState copy = st;
    for (size_t d = fctx.scope_saved_locals.size(); d > fctx.loop_scope_depth; --d) {
        RestoreFlowScope(copy, fctx.scope_saved_locals[d - 1]);
    }
    return copy;
}

}// namespace

bool TypeInferencer::FlowBlock(const SyntaxTreeInterfacePtr &block, FlowState &st, InferResult &ir, FlowContext &fctx, const bool new_scope) {
    if (!block || block->Type() != SyntaxTreeType::Block) return false;
    const auto block_ptr = std::dynamic_pointer_cast<SyntaxTreeBlock>(block);
    if (new_scope && !fctx.is_top_level) {
        fctx.scope_saved_locals.emplace_back();
    }
    bool terminated = false;
    for (const auto &stmt: block_ptr->Stmts()) {
        if (FlowStmt(stmt, st, ir, fctx) && !fctx.has_goto_or_label) {
            terminated = true;
        }
    }
    if (new_scope && !fctx.is_top_level) {
        RestoreFlowScope(st, fctx.scope_saved_locals.back());
        fctx.scope_saved_locals.pop_back();
    }
    return terminated;
}

bool TypeInferencer::FlowStmt(const SyntaxTreeInterfacePtr &stmt, FlowState &st, InferResult &ir, FlowContext &fctx) {
    if (!stmt) return false;

    switch (stmt->Type()) {
        case SyntaxTreeType::Block: {
            return FlowBlock(stmt, st, ir, fctx, true);
        }
        case SyntaxTreeType::LocalVar: {
            const auto lv = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
            if (const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(lv->Explist())) {
                for (const auto &exp: explist->Exps()) AnnotateExprs(exp, st, ir, fctx);
            }
            const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(lv->Namelist());
            if (!namelist) return false;
            const auto exps = [&]() -> std::vector<SyntaxTreeInterfacePtr> {
                if (const auto el = std::dynamic_pointer_cast<SyntaxTreeExplist>(lv->Explist())) return el->Exps();
                return {};
            }();
            const auto &names = namelist->Names();
            const bool multi_return = names.size() > exps.size();
            for (size_t i = 0; i < names.size(); ++i) {
                const auto &name = names[i];
                std::string spec;
                if (i < exps.size()) {
                    spec = SpecFromRhs(exps[i], st, ir);
                }
                if (multi_return && static_cast<int>(i) >= static_cast<int>(exps.size()) - 1) {
                    spec.clear();
                }
                if (fctx.mutated_captured_defs && fctx.mutated_captured_defs->contains({lv.get(), name})) {
                    spec.clear();
                }
                if (fctx.goto_reassigned_names && fctx.goto_reassigned_names->contains(name)) {
                    spec.clear();
                }
                DeclareFlowLocal(name, spec, st, fctx);
            }
            return false;
        }
        case SyntaxTreeType::LocalFunction: {
            const auto lf = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(stmt);
            DeclareFlowLocal(lf->Name(), "", st, fctx);
            if (fctx.emit && lf->Funcbody() && fctx.mutated_captured_defs) {
                std::unordered_set<std::string> enclosing;
                for (const auto &[lname, _]: st.local) enclosing.insert(lname);
                FlowFuncBody(lf->Funcbody(), st.global, enclosing, *fctx.mutated_captured_defs, ir);
            }
            return false;
        }
        case SyntaxTreeType::Assign: {
            const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(stmt);
            const auto varlist = std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist());
            const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(assign->Explist());
            if (varlist) {
                for (const auto &vnode: varlist->Vars()) {
                    if (const auto v = std::dynamic_pointer_cast<SyntaxTreeVar>(vnode)) {
                        AnnotateExprs(v->GetPrefixexp(), st, ir, fctx);
                        AnnotateExprs(v->GetExp(), st, ir, fctx);
                    }
                }
            }
            if (explist) {
                for (const auto &exp: explist->Exps()) AnnotateExprs(exp, st, ir, fctx);
            }
            if (!varlist || !explist || varlist->Vars().empty() || explist->Exps().empty()) return false;
            const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(varlist->Vars()[0]);
            if (!var || var->GetVarKind() != VarKind::kSimple) return false;
            const auto name = var->GetName();
            std::string spec = SpecFromRhs(explist->Exps()[0], st, ir);
            if ((ar_ && ar_->captured_var_nodes.contains(var.get())) || (fctx.goto_reassigned_names && fctx.goto_reassigned_names->contains(name))) {
                spec.clear();
            }
            if (fctx.is_top_level) {
                if (spec.empty()) {
                    st.local.erase(name);
                    st.global.erase(name);
                } else {
                    st.local[name] = spec;
                    st.global[name] = spec;
                }
            } else {
                st.local[name] = spec;
            }
            return false;
        }
        case SyntaxTreeType::If: {
            const auto if_node = std::dynamic_pointer_cast<SyntaxTreeIf>(stmt);
            AnnotateExprs(if_node->Exp(), st, ir, fctx);

            const FlowState snapshot = st;
            std::vector<FlowState> branch_states;
            bool all_terminated = true;

            {
                FlowState branch = snapshot;
                const bool term = FlowBlock(if_node->Block(), branch, ir, fctx, true);
                if (!term) {
                    all_terminated = false;
                    branch_states.push_back(std::move(branch));
                }
            }
            if (const auto elseifs = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(if_node->ElseIfs())) {
                for (size_t i = 0; i < elseifs->ElseifSize(); ++i) {
                    AnnotateExprs(elseifs->ElseifExp(i), st, ir, fctx);
                    FlowState branch = snapshot;
                    const bool term = FlowBlock(elseifs->ElseifBlock(i), branch, ir, fctx, true);
                    if (!term) {
                        all_terminated = false;
                        branch_states.push_back(std::move(branch));
                    }
                }
            }
            if (const auto else_block = if_node->ElseBlock()) {
                FlowState branch = snapshot;
                const bool term = FlowBlock(else_block, branch, ir, fctx, true);
                if (!term) {
                    all_terminated = false;
                    branch_states.push_back(std::move(branch));
                }
            } else {
                all_terminated = false;
                branch_states.push_back(snapshot);
            }

            if (!branch_states.empty()) {
                JoinFlowStates(branch_states, st);
            }
            return all_terminated;
        }
        case SyntaxTreeType::While: {
            const auto while_node = std::dynamic_pointer_cast<SyntaxTreeWhile>(stmt);
            FlowState head = st;
            for (int iter = 0; iter < kMaxSpecIterations; ++iter) {
                std::vector<FlowState> breaks;
                std::vector<FlowState> continues;
                FlowContext dry_ctx = fctx;
                dry_ctx.emit = false;
                dry_ctx.loop_breaks = &breaks;
                dry_ctx.loop_continues = &continues;
                dry_ctx.loop_scope_depth = dry_ctx.scope_saved_locals.size();
                FlowState body_end = head;
                const bool body_term = FlowBlock(while_node->Block(), body_end, ir, dry_ctx, true);
                std::vector<FlowState> back_states = {head};
                if (!body_term) back_states.push_back(std::move(body_end));
                for (auto &cs: continues) back_states.push_back(std::move(cs));
                FlowState next_head;
                JoinFlowStates(back_states, next_head);
                if (next_head == head) break;
                head = std::move(next_head);
            }

            st = head;
            AnnotateExprs(while_node->Exp(), st, ir, fctx);
            std::vector<FlowState> breaks;
            std::vector<FlowState> continues;
            auto *saved_breaks = fctx.loop_breaks;
            auto *saved_continues = fctx.loop_continues;
            const size_t saved_depth = fctx.loop_scope_depth;
            fctx.loop_breaks = &breaks;
            fctx.loop_continues = &continues;
            fctx.loop_scope_depth = fctx.scope_saved_locals.size();
            FlowState body_end = head;
            FlowBlock(while_node->Block(), body_end, ir, fctx, true);
            fctx.loop_breaks = saved_breaks;
            fctx.loop_continues = saved_continues;
            fctx.loop_scope_depth = saved_depth;

            std::vector<FlowState> exit_states = {head};
            for (auto &bs: breaks) exit_states.push_back(std::move(bs));
            JoinFlowStates(exit_states, st);
            return false;
        }
        case SyntaxTreeType::Repeat: {
            const auto rep = std::dynamic_pointer_cast<SyntaxTreeRepeat>(stmt);
            FlowState head = st;
            for (int iter = 0; iter < kMaxSpecIterations; ++iter) {
                std::vector<FlowState> breaks;
                std::vector<FlowState> continues;
                FlowContext dry_ctx = fctx;
                dry_ctx.emit = false;
                if (!dry_ctx.is_top_level) {
                    dry_ctx.scope_saved_locals.emplace_back();
                }
                dry_ctx.loop_breaks = &breaks;
                dry_ctx.loop_continues = &continues;
                dry_ctx.loop_scope_depth = dry_ctx.scope_saved_locals.size();
                FlowState body_end = head;
                const bool body_term = FlowBlock(rep->Block(), body_end, ir, dry_ctx, false);
                std::vector<FlowState> until_states;
                if (!body_term) until_states.push_back(std::move(body_end));
                for (auto &cs: continues) until_states.push_back(std::move(cs));
                FlowState until_joined = head;
                if (!until_states.empty()) {
                    JoinFlowStates(until_states, until_joined);
                }
                if (!dry_ctx.is_top_level) {
                    RestoreFlowScope(until_joined, dry_ctx.scope_saved_locals.back());
                    dry_ctx.scope_saved_locals.pop_back();
                }
                FlowState next_head;
                std::vector<FlowState> back_states = {head};
                if (!until_states.empty()) back_states.push_back(std::move(until_joined));
                JoinFlowStates(back_states, next_head);
                if (next_head == head) break;
                head = std::move(next_head);
            }

            std::vector<FlowState> breaks;
            std::vector<FlowState> continues;
            auto *saved_breaks = fctx.loop_breaks;
            auto *saved_continues = fctx.loop_continues;
            const size_t saved_depth = fctx.loop_scope_depth;
            const size_t outer_scope_depth = fctx.scope_saved_locals.size();
            if (!fctx.is_top_level) {
                fctx.scope_saved_locals.emplace_back();
            }
            fctx.loop_breaks = &breaks;
            fctx.loop_continues = &continues;
            // continue 落在 flua_until_N（仍在 repeat body 作用域内），break 跳出整个 repeat
            fctx.loop_scope_depth = fctx.scope_saved_locals.size();
            FlowState body_end = head;
            const bool body_term = FlowBlock(rep->Block(), body_end, ir, fctx, false);
            fctx.loop_breaks = saved_breaks;
            fctx.loop_continues = saved_continues;
            fctx.loop_scope_depth = saved_depth;

            std::vector<FlowState> until_states;
            if (!body_term) until_states.push_back(std::move(body_end));
            for (auto &cs: continues) until_states.push_back(std::move(cs));
            FlowState until_state = head;
            if (!until_states.empty()) {
                JoinFlowStates(until_states, until_state);
            }
            AnnotateExprs(rep->Exp(), until_state, ir, fctx);
            if (!fctx.is_top_level) {
                RestoreFlowScope(until_state, fctx.scope_saved_locals.back());
                for (auto &bs: breaks) {
                    if (fctx.scope_saved_locals.size() > outer_scope_depth) {
                        RestoreFlowScope(bs, fctx.scope_saved_locals.back());
                    }
                }
                fctx.scope_saved_locals.pop_back();
            }

            std::vector<FlowState> exit_states;
            if (!until_states.empty()) exit_states.push_back(std::move(until_state));
            for (auto &bs: breaks) exit_states.push_back(std::move(bs));
            if (!exit_states.empty()) {
                JoinFlowStates(exit_states, st);
            } else {
                st = head;
            }
            return false;
        }
        case SyntaxTreeType::ForLoop: {
            const auto for_node = std::dynamic_pointer_cast<SyntaxTreeForLoop>(stmt);
            AnnotateExprs(for_node->ExpBegin(), st, ir, fctx);
            AnnotateExprs(for_node->ExpEnd(), st, ir, fctx);
            if (for_node->ExpStep()) AnnotateExprs(for_node->ExpStep(), st, ir, fctx);

            FlowState head = st;
            for (int iter = 0; iter < kMaxSpecIterations; ++iter) {
                std::vector<FlowState> breaks;
                std::vector<FlowState> continues;
                FlowContext dry_ctx = fctx;
                dry_ctx.emit = false;
                if (!dry_ctx.is_top_level) {
                    dry_ctx.scope_saved_locals.emplace_back();
                }
                FlowState body_end = head;
                DeclareFlowLocal(for_node->Name(), "", body_end, dry_ctx);
                dry_ctx.loop_breaks = &breaks;
                dry_ctx.loop_continues = &continues;
                dry_ctx.loop_scope_depth = dry_ctx.scope_saved_locals.size();
                const bool body_term = FlowBlock(for_node->Block(), body_end, ir, dry_ctx, true);
                if (!dry_ctx.is_top_level) {
                    RestoreFlowScope(body_end, dry_ctx.scope_saved_locals.back());
                    for (auto &cs: continues) RestoreFlowScope(cs, dry_ctx.scope_saved_locals.back());
                    dry_ctx.scope_saved_locals.pop_back();
                }
                std::vector<FlowState> back_states = {head};
                if (!body_term) back_states.push_back(std::move(body_end));
                for (auto &cs: continues) back_states.push_back(std::move(cs));
                FlowState next_head;
                JoinFlowStates(back_states, next_head);
                if (next_head == head) break;
                head = std::move(next_head);
            }

            std::vector<FlowState> breaks;
            std::vector<FlowState> continues;
            auto *saved_breaks = fctx.loop_breaks;
            auto *saved_continues = fctx.loop_continues;
            const size_t saved_depth = fctx.loop_scope_depth;
            if (!fctx.is_top_level) {
                fctx.scope_saved_locals.emplace_back();
            }
            FlowState body_end = head;
            DeclareFlowLocal(for_node->Name(), "", body_end, fctx);
            fctx.loop_breaks = &breaks;
            fctx.loop_continues = &continues;
            fctx.loop_scope_depth = fctx.scope_saved_locals.size();
            FlowBlock(for_node->Block(), body_end, ir, fctx, true);
            fctx.loop_breaks = saved_breaks;
            fctx.loop_continues = saved_continues;
            fctx.loop_scope_depth = saved_depth;
            if (!fctx.is_top_level) {
                RestoreFlowScope(body_end, fctx.scope_saved_locals.back());
                for (auto &bs: breaks) RestoreFlowScope(bs, fctx.scope_saved_locals.back());
                fctx.scope_saved_locals.pop_back();
            }

            std::vector<FlowState> exit_states = {head};
            for (auto &bs: breaks) exit_states.push_back(std::move(bs));
            JoinFlowStates(exit_states, st);
            return false;
        }
        case SyntaxTreeType::ForIn: {
            const auto for_in = std::dynamic_pointer_cast<SyntaxTreeForIn>(stmt);
            if (const auto explist = std::dynamic_pointer_cast<SyntaxTreeExplist>(for_in->Explist())) {
                for (const auto &exp: explist->Exps()) AnnotateExprs(exp, st, ir, fctx);
            }
            const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(for_in->Namelist());

            FlowState head = st;
            for (int iter = 0; iter < kMaxSpecIterations; ++iter) {
                std::vector<FlowState> breaks;
                std::vector<FlowState> continues;
                FlowContext dry_ctx = fctx;
                dry_ctx.emit = false;
                if (!dry_ctx.is_top_level) {
                    dry_ctx.scope_saved_locals.emplace_back();
                }
                FlowState body_end = head;
                if (nl) {
                    for (const auto &vname: nl->Names()) DeclareFlowLocal(vname, "", body_end, dry_ctx);
                }
                dry_ctx.loop_breaks = &breaks;
                dry_ctx.loop_continues = &continues;
                dry_ctx.loop_scope_depth = dry_ctx.scope_saved_locals.size();
                const bool body_term = FlowBlock(for_in->Block(), body_end, ir, dry_ctx, true);
                if (!dry_ctx.is_top_level) {
                    RestoreFlowScope(body_end, dry_ctx.scope_saved_locals.back());
                    for (auto &cs: continues) RestoreFlowScope(cs, dry_ctx.scope_saved_locals.back());
                    dry_ctx.scope_saved_locals.pop_back();
                }
                std::vector<FlowState> back_states = {head};
                if (!body_term) back_states.push_back(std::move(body_end));
                for (auto &cs: continues) back_states.push_back(std::move(cs));
                FlowState next_head;
                JoinFlowStates(back_states, next_head);
                if (next_head == head) break;
                head = std::move(next_head);
            }

            std::vector<FlowState> breaks;
            std::vector<FlowState> continues;
            auto *saved_breaks = fctx.loop_breaks;
            auto *saved_continues = fctx.loop_continues;
            const size_t saved_depth = fctx.loop_scope_depth;
            if (!fctx.is_top_level) {
                fctx.scope_saved_locals.emplace_back();
            }
            FlowState body_end = head;
            if (nl) {
                for (const auto &vname: nl->Names()) DeclareFlowLocal(vname, "", body_end, fctx);
            }
            fctx.loop_breaks = &breaks;
            fctx.loop_continues = &continues;
            fctx.loop_scope_depth = fctx.scope_saved_locals.size();
            FlowBlock(for_in->Block(), body_end, ir, fctx, true);
            fctx.loop_breaks = saved_breaks;
            fctx.loop_continues = saved_continues;
            fctx.loop_scope_depth = saved_depth;
            if (!fctx.is_top_level) {
                RestoreFlowScope(body_end, fctx.scope_saved_locals.back());
                for (auto &bs: breaks) RestoreFlowScope(bs, fctx.scope_saved_locals.back());
                fctx.scope_saved_locals.pop_back();
            }

            std::vector<FlowState> exit_states = {head};
            for (auto &bs: breaks) exit_states.push_back(std::move(bs));
            JoinFlowStates(exit_states, st);
            return false;
        }
        case SyntaxTreeType::Break: {
            if (fctx.loop_breaks) {
                fctx.loop_breaks->push_back(UnwindFlowStateToLoopDepth(st, fctx));
            }
            return true;
        }
        case SyntaxTreeType::Continue: {
            if (fctx.loop_continues) {
                fctx.loop_continues->push_back(UnwindFlowStateToLoopDepth(st, fctx));
            }
            return true;
        }
        case SyntaxTreeType::Return: {
            AnnotateExprs(stmt, st, ir, fctx);
            return true;
        }
        default:
            AnnotateExprs(stmt, st, ir, fctx);
            return false;
    }
}

void TypeInferencer::JoinFlowStates(const std::vector<FlowState> &branch_states, FlowState &out) {
    // local：保留所有分支共有的局部键（防止同名局部遮蔽消失而回退到 st.global），
    // 但仅当所有分支都含同一非空 spec 时保留该 spec，否则置为空串（dynamic）。
    {
        std::unordered_map<std::string, std::string> joined_local;
        std::unordered_set<std::string> keys;
        for (const auto &bs: branch_states) {
            for (const auto &[k, _]: bs.local) keys.insert(k);
        }
        for (const auto &k: keys) {
            bool first = true;
            std::string consistent;
            bool conflict = false;
            for (const auto &bs: branch_states) {
                const auto it = bs.local.find(k);
                if (it == bs.local.end() || it->second.empty()) {
                    conflict = true;
                    break;
                }
                if (first) {
                    consistent = it->second;
                    first = false;
                } else if (consistent != it->second) {
                    conflict = true;
                    break;
                }
            }
            joined_local[k] = conflict ? "" : consistent;
        }
        out.local = std::move(joined_local);
    }

    // global：任一分支缺失该 key 或为空或不一致 → 不写入 out.global（即 dynamic）。
    {
        std::unordered_map<std::string, std::string> joined_global;
        std::unordered_set<std::string> keys;
        for (const auto &bs: branch_states) {
            for (const auto &[k, _]: bs.global) keys.insert(k);
        }
        for (const auto &k: keys) {
            bool first = true;
            std::string consistent;
            bool conflict = false;
            for (const auto &bs: branch_states) {
                const auto it = bs.global.find(k);
                if (it == bs.global.end() || it->second.empty()) {
                    conflict = true;
                    break;
                }
                if (first) {
                    consistent = it->second;
                    first = false;
                } else if (consistent != it->second) {
                    conflict = true;
                    break;
                }
            }
            if (!conflict) joined_global[k] = consistent;
        }
        out.global = std::move(joined_global);
    }
}

void TypeInferencer::FlowFuncBody(const SyntaxTreeInterfacePtr &funcbody, const std::unordered_map<std::string, std::string> &global_specs, const std::unordered_set<std::string> &enclosing_locals,
                                  const std::set<std::pair<const SyntaxTreeInterface *, std::string>> &mutated_captured_defs, InferResult &ir) {
    if (!funcbody || funcbody->Type() != SyntaxTreeType::FuncBody) return;
    const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(funcbody);
    if (!fb || !fb->Block()) return;

    bool has_goto_or_label = false;
    std::unordered_set<std::string> goto_reassigned_names;
    WalkSyntaxTreePruned(fb->Block(), [&](const SyntaxTreeInterfacePtr &n) -> bool {
        if (!n) return false;
        if (n->Type() == SyntaxTreeType::Function || n->Type() == SyntaxTreeType::LocalFunction || n->Type() == SyntaxTreeType::FunctionDef) {
            return false;
        }
        if (n->Type() == SyntaxTreeType::Goto || n->Type() == SyntaxTreeType::Label) {
            has_goto_or_label = true;
        } else if (n->Type() == SyntaxTreeType::Assign) {
            const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(n);
            const auto vl = assign ? std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist()) : nullptr;
            if (vl && !vl->Vars().empty()) {
                const auto v = std::dynamic_pointer_cast<SyntaxTreeVar>(vl->Vars()[0]);
                if (v && v->GetVarKind() == VarKind::kSimple) {
                    goto_reassigned_names.insert(v->GetName());
                }
            }
        }
        return true;
    });

    FlowState func_state;
    func_state.global = global_specs;
    for (const auto &ename: enclosing_locals) {
        func_state.local[ename] = "";
    }
    if (const auto parlist = std::dynamic_pointer_cast<SyntaxTreeParlist>(fb->Parlist())) {
        if (const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(parlist->Namelist())) {
            for (const auto &pname: nl->Names()) {
                func_state.local[pname] = "";
            }
        }
    }

    FlowContext fctx;
    fctx.is_top_level = false;
    fctx.emit = true;
    fctx.has_goto_or_label = has_goto_or_label;
    fctx.mutated_captured_defs = &mutated_captured_defs;
    fctx.goto_reassigned_names = has_goto_or_label ? &goto_reassigned_names : nullptr;
    FlowBlock(fb->Block(), func_state, ir, fctx, true);
}

void TypeInferencer::ComputeVarSpecAnnotations(const ParseResult &pr, InferResult &ir) {
    if (!pr.chunk || pr.chunk->Type() != SyntaxTreeType::Block) return;
    const auto top_block = std::dynamic_pointer_cast<SyntaxTreeBlock>(pr.chunk);

    // 预扫描：找出所有被内层闭包捕获且在声明之外发生过再赋值的变量声明 (def_node, name)。
    std::set<std::pair<const SyntaxTreeInterface *, std::string>> mutated_captured_defs;
    if (ar_ && !ar_->captured_var_nodes.empty()) {
        std::vector<std::unordered_map<std::string, const SyntaxTreeInterface *>> def_scopes;
        std::function<void(const SyntaxTreeInterfacePtr &)> scan_captured_assigns = [&](const SyntaxTreeInterfacePtr &node) {
            if (!node) return;
            switch (node->Type()) {
                case SyntaxTreeType::Block: {
                    const auto blk = std::dynamic_pointer_cast<SyntaxTreeBlock>(node);
                    def_scopes.emplace_back();
                    for (const auto &s: blk->Stmts()) scan_captured_assigns(s);
                    def_scopes.pop_back();
                    break;
                }
                case SyntaxTreeType::Repeat: {
                    const auto rep = std::dynamic_pointer_cast<SyntaxTreeRepeat>(node);
                    def_scopes.emplace_back();
                    if (const auto blk = std::dynamic_pointer_cast<SyntaxTreeBlock>(rep->Block())) {
                        for (const auto &s: blk->Stmts()) scan_captured_assigns(s);
                    }
                    scan_captured_assigns(rep->Exp());
                    def_scopes.pop_back();
                    break;
                }
                case SyntaxTreeType::LocalVar: {
                    const auto lv = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(node);
                    scan_captured_assigns(lv->Explist());
                    if (const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(lv->Namelist())) {
                        for (const auto &n: nl->Names()) def_scopes.back()[n] = lv.get();
                    }
                    break;
                }
                case SyntaxTreeType::ForLoop: {
                    const auto fl = std::dynamic_pointer_cast<SyntaxTreeForLoop>(node);
                    scan_captured_assigns(fl->ExpBegin());
                    scan_captured_assigns(fl->ExpEnd());
                    scan_captured_assigns(fl->ExpStep());
                    def_scopes.emplace_back();
                    def_scopes.back()[fl->Name()] = fl.get();
                    scan_captured_assigns(fl->Block());
                    def_scopes.pop_back();
                    break;
                }
                case SyntaxTreeType::ForIn: {
                    const auto fi = std::dynamic_pointer_cast<SyntaxTreeForIn>(node);
                    scan_captured_assigns(fi->Explist());
                    def_scopes.emplace_back();
                    if (const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(fi->Namelist())) {
                        for (const auto &n: nl->Names()) def_scopes.back()[n] = fi.get();
                    }
                    scan_captured_assigns(fi->Block());
                    def_scopes.pop_back();
                    break;
                }
                case SyntaxTreeType::Function:
                case SyntaxTreeType::LocalFunction:
                case SyntaxTreeType::FunctionDef: {
                    SyntaxTreeInterfacePtr fb_node;
                    if (node->Type() == SyntaxTreeType::LocalFunction) {
                        const auto lf = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(node);
                        if (!def_scopes.empty()) def_scopes.back()[lf->Name()] = lf.get();
                        fb_node = lf->Funcbody();
                    } else if (node->Type() == SyntaxTreeType::Function) {
                        fb_node = std::dynamic_pointer_cast<SyntaxTreeFunction>(node)->Funcbody();
                    } else {
                        fb_node = std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(node)->Funcbody();
                    }
                    def_scopes.emplace_back();
                    if (const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(fb_node)) {
                        if (const auto pl = std::dynamic_pointer_cast<SyntaxTreeParlist>(fb->Parlist())) {
                            if (const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(pl->Namelist())) {
                                for (const auto &p: nl->Names()) def_scopes.back()[p] = pl.get();
                            }
                        }
                        scan_captured_assigns(fb->Block());
                    }
                    def_scopes.pop_back();
                    break;
                }
                case SyntaxTreeType::Assign: {
                    const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(node);
                    if (const auto vl = std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist())) {
                        for (const auto &vn: vl->Vars()) {
                            const auto v = std::dynamic_pointer_cast<SyntaxTreeVar>(vn);
                            if (v && v->GetVarKind() == VarKind::kSimple && ar_->captured_var_nodes.contains(v.get())) {
                                for (auto it = def_scopes.rbegin(); it != def_scopes.rend(); ++it) {
                                    if (const auto dit = it->find(v->GetName()); dit != it->end()) {
                                        mutated_captured_defs.insert({dit->second, v->GetName()});
                                        break;
                                    }
                                }
                            }
                            scan_captured_assigns(vn);
                        }
                    }
                    scan_captured_assigns(assign->Explist());
                    break;
                }
                case SyntaxTreeType::If: {
                    const auto if_s = std::dynamic_pointer_cast<SyntaxTreeIf>(node);
                    scan_captured_assigns(if_s->Exp());
                    scan_captured_assigns(if_s->Block());
                    if (const auto elseifs = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(if_s->ElseIfs())) {
                        for (size_t i = 0; i < elseifs->ElseifSize(); ++i) {
                            scan_captured_assigns(elseifs->ElseifExp(i));
                            scan_captured_assigns(elseifs->ElseifBlock(i));
                        }
                    }
                    scan_captured_assigns(if_s->ElseBlock());
                    break;
                }
                case SyntaxTreeType::While: {
                    const auto w = std::dynamic_pointer_cast<SyntaxTreeWhile>(node);
                    scan_captured_assigns(w->Exp());
                    scan_captured_assigns(w->Block());
                    break;
                }
                case SyntaxTreeType::Return:
                    scan_captured_assigns(std::dynamic_pointer_cast<SyntaxTreeReturn>(node)->Explist());
                    break;
                case SyntaxTreeType::FunctionCall: {
                    const auto fc = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(node);
                    scan_captured_assigns(fc->prefixexp());
                    scan_captured_assigns(fc->Args());
                    break;
                }
                case SyntaxTreeType::Args: {
                    const auto args = std::dynamic_pointer_cast<SyntaxTreeArgs>(node);
                    scan_captured_assigns(args->Explist());
                    scan_captured_assigns(args->Tableconstructor());
                    scan_captured_assigns(args->String());
                    break;
                }
                case SyntaxTreeType::ExpList: {
                    const auto el = std::dynamic_pointer_cast<SyntaxTreeExplist>(node);
                    for (const auto &e: el->Exps()) scan_captured_assigns(e);
                    break;
                }
                case SyntaxTreeType::Exp: {
                    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(node);
                    scan_captured_assigns(e->Left());
                    scan_captured_assigns(e->Right());
                    break;
                }
                case SyntaxTreeType::PrefixExp:
                    scan_captured_assigns(std::dynamic_pointer_cast<SyntaxTreePrefixexp>(node)->GetValue());
                    break;
                case SyntaxTreeType::Var: {
                    const auto v = std::dynamic_pointer_cast<SyntaxTreeVar>(node);
                    scan_captured_assigns(v->GetPrefixexp());
                    scan_captured_assigns(v->GetExp());
                    break;
                }
                case SyntaxTreeType::TableConstructor:
                    scan_captured_assigns(std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(node)->Fieldlist());
                    break;
                case SyntaxTreeType::FieldList: {
                    const auto fl = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(node);
                    for (const auto &f: fl->Fields()) scan_captured_assigns(f);
                    break;
                }
                case SyntaxTreeType::Field: {
                    const auto f = std::dynamic_pointer_cast<SyntaxTreeField>(node);
                    scan_captured_assigns(f->Key());
                    scan_captured_assigns(f->Value());
                    break;
                }
                default:
                    break;
            }
        };
        scan_captured_assigns(pr.chunk);
    }

    FlowState st;
    std::vector<SyntaxTreeInterfacePtr> funcs;
    std::vector<SyntaxTreeInterfacePtr> top_stmts;
    SyntaxTreeInterfacePtr init_func_stmt;
    const auto is_init = [](const SyntaxTreeInterfacePtr &stmt) -> bool {
        if (stmt->Type() == SyntaxTreeType::Function) {
            const auto f = std::dynamic_pointer_cast<SyntaxTreeFunction>(stmt);
            const auto fn = std::dynamic_pointer_cast<SyntaxTreeFuncname>(f->Funcname());
            const auto fnl = std::dynamic_pointer_cast<SyntaxTreeFuncnamelist>(fn->FuncNameList());
            const auto &names = fnl->Funcnames();
            return names.size() == 1 && names[0] == kInitFunctionName;
        }
        if (stmt->Type() == SyntaxTreeType::LocalFunction) {
            const auto lf = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(stmt);
            return lf->Name() == kInitFunctionName;
        }
        return false;
    };
    for (const auto &stmt: top_block->Stmts()) {
        if (is_init(stmt)) {
            init_func_stmt = stmt;
        } else if (stmt->Type() == SyntaxTreeType::Function || stmt->Type() == SyntaxTreeType::LocalFunction) {
            funcs.push_back(stmt);
        } else {
            top_stmts.push_back(stmt);
        }
    }

    FlowContext top_ctx;
    top_ctx.is_top_level = true;
    top_ctx.emit = true;
    top_ctx.mutated_captured_defs = &mutated_captured_defs;
    for (const auto &stmt: top_stmts) {
        FlowStmt(stmt, st, ir, top_ctx);
    }

    if (init_func_stmt) {
        FlowState init_state;
        init_state.global = st.global;
        if (auto bb = FuncBodyBlock(init_func_stmt)) FlowBlock(bb, init_state, ir, top_ctx, false);
        st.global = std::move(init_state.global);
    }

    const std::unordered_set<std::string> empty_enclosing;
    for (const auto &func: funcs) {
        SyntaxTreeInterfacePtr funcbody;
        if (func->Type() == SyntaxTreeType::Function) {
            funcbody = std::dynamic_pointer_cast<SyntaxTreeFunction>(func)->Funcbody();
        } else if (func->Type() == SyntaxTreeType::LocalFunction) {
            funcbody = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(func)->Funcbody();
        }
        FlowFuncBody(funcbody, st.global, empty_enclosing, mutated_captured_defs, ir);
    }
}

// 辅助：取函数语句（Function/LocalFunction）的 body block。
SyntaxTreeInterfacePtr TypeInferencer::FuncBodyBlock(const SyntaxTreeInterfacePtr &func) {
    if (!func) return nullptr;
    if (func->Type() == SyntaxTreeType::Function) {
        const auto f = std::dynamic_pointer_cast<SyntaxTreeFunction>(func);
        const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(f->Funcbody());
        return fb ? fb->Block() : nullptr;
    }
    if (func->Type() == SyntaxTreeType::LocalFunction) {
        const auto lf = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(func);
        const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(lf->Funcbody());
        return fb ? fb->Block() : nullptr;
    }
    return nullptr;
}

void TypeInferencer::ComputeSpecTypeMetadata(InferResult &ir) {
    // 遍历所有已登记的 table constructor（ir.table_spec_infos），按 spec 类型名去重。
    // 同名类型必有相同字段布局（spec 类型名是字段签名的哈希），取任一即可。
    for (const auto &[tc, info]: ir.table_spec_infos) {
        if (!info.can_specialize || info.fields.empty()) continue;
        const auto spec_type = ComputeTableSpecName(info.fields);
        if (ir.spec_type_metadata.contains(spec_type)) continue;// 已登记，跳过

        SpecTypeMetadata meta;
        meta.name = spec_type;
        meta.fields = info.fields;
        UniquifySpecFieldCNames(meta.fields);
        for (const auto &f: meta.fields) {
            switch (f.key_kind) {
                case TableKeyKind::kString:
                    meta.has_string_keys = true;
                    break;
                case TableKeyKind::kInt:
                    meta.has_int_keys = true;
                    break;
                case TableKeyKind::kFloat:
                    meta.has_float_keys = true;
                    break;
                case TableKeyKind::kBool:
                    meta.has_bool_keys = true;
                    break;
            }
            const auto desc = TableFieldDescriptor(f);
            meta.field_key_descs.insert(desc);
            meta.c_field_names[desc] = f.c_field_name;
            meta.field_types[desc] = f.type;
        }
        // 字段索引：按 emit 顺序（fields 已是排序后布局）编号，与 CGen 原行为一致。
        int idx = 0;
        for (const auto &f: meta.fields) {
            meta.field_indices[TableFieldDescriptor(f)] = idx++;
        }
        ir.spec_type_metadata[spec_type] = std::move(meta);
    }
}

void TypeInferencer::ComputeSpecFuncContext(InferResult &ir, const MathFuncInfoMap &math_func_info) {
    // 为每个含数学参数的函数、每个特化 bitmask 预计算 SpecFuncContext。
    // 同时填充 param_names（全参数名列表）和 param_types（数学参数名→特化类型），
    // 使 CGen::CompileFuncBody 直接读取而无需手动拼接 bitmask + func_params。
    for (const auto &[func_name, snaps]: ir.specialization_snapshots) {
        auto &ctx_vec = ir.spec_func_context[func_name];
        ctx_vec.resize(snaps.size());

        // 从 math_func_info 中取该函数的参数名列表
        const std::vector<std::string> *func_params = nullptr;
        if (const auto it = math_func_info.find(func_name); it != math_func_info.end()) {
            func_params = &it->second.params;
        }

        const auto &math_indices = ir.math_param_positions.at(func_name);

        for (size_t bitmask = 0; bitmask < snaps.size(); ++bitmask) {
            SpecFuncContext &ctx = ctx_vec[bitmask];
            ctx.func_name = func_name;
            ctx.bitmask = static_cast<int>(bitmask);
            ctx.snapshot = &snaps[bitmask];

            if (func_params) {
                // 填充 param_names（所有参数按位置顺序）
                ctx.param_names = *func_params;

                // 填充 entry_param_types（入口签名类型）与 param_types（函数体内实际槽类型）
                const auto ptypes_it = ir.specialization_param_types.find(func_name);
                const std::unordered_map<std::string, InferredType> *body_param_types =
                        (ptypes_it != ir.specialization_param_types.end() && bitmask < ptypes_it->second.size()) ? &ptypes_it->second[bitmask] : nullptr;
                for (int i = 0; i < static_cast<int>(math_indices.size()); ++i) {
                    const int param_pos = math_indices[i];
                    if (param_pos < static_cast<int>(func_params->size())) {
                        const auto &pname = (*func_params)[static_cast<size_t>(param_pos)];
                        const InferredType entry_t = (MathParamKindOf(static_cast<int>(bitmask), i) == kMathParamFloat) ? T_FLOAT : T_INT;
                        ctx.entry_param_types[pname] = entry_t;
                        InferredType body_t = entry_t;
                        if (body_param_types) {
                            if (const auto bit = body_param_types->find(pname); bit != body_param_types->end()) {
                                body_t = bit->second;
                            }
                        }
                        ctx.param_types[pname] = body_t;
                    }
                }
            }
        }
    }
}

}// namespace fakelua
