#include "interp/codegen.h"

#include "compile/compile_common.h"
#include "interp/interpreter.h"
#include "interp/runtime.h"
#include "jit/vm.h"
#include "state/const_string.h"
#include "state/state.h"
#include "util/exception.h"
#include "util/string_util.h"
#include "var/var.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>

namespace fakelua {

namespace {

// 把「当前行」临时切到节点的源码行，离开作用域还原：嵌套表达式编译完后，
// 外层语句后续的 Emit 仍要盖外层自己的行号。
class LineScope {
public:
    LineScope(int &cur, const SyntaxTreeInterface *node) : cur_(cur), saved_(cur) {
        if (node) {
            cur_ = static_cast<int>(node->Loc().begin.line);
        }
    }

    ~LineScope() {
        cur_ = saved_;
    }

    LineScope(const LineScope &) = delete;
    LineScope &operator=(const LineScope &) = delete;

private:
    int &cur_;
    int saved_;
};

}// namespace

InterpCodegen::InterpCodegen(State *s) : s_(s) {
}

[[noreturn]] void InterpCodegen::ThrowError(const std::string &msg, const SyntaxTreeInterfacePtr &ptr) {
    ThrowFakeluaException(std::format("Code generate failed, {} at {}", msg, SyntaxTreeLocationStr(file_name_, ptr)));
}

int InterpCodegen::AllocReg() {
    if (stack_top_ < local_top_) {
        stack_top_ = local_top_;
    }
    const int r = stack_top_++;
    if (r > kMaxFunctionRegisterIndex) {
        ThrowFakeluaException("function uses too many registers");
    }
    if (cur_proto_ && stack_top_ > cur_proto_->max_stack) {
        cur_proto_->max_stack = stack_top_;
    }
    return r;
}

int InterpCodegen::AllocLocal() {
    // 循环控制槽是 AllocReg 临时量，循环体里的 AllocLocal 不能踩上去。
    if (local_top_ < stack_top_) {
        local_top_ = stack_top_;
    }
    const int r = local_top_++;
    stack_top_ = local_top_;
    if (r > kMaxFunctionRegisterIndex) {
        ThrowFakeluaException("function uses too many registers");
    }
    if (cur_proto_ && stack_top_ > cur_proto_->max_stack) {
        cur_proto_->max_stack = stack_top_;
    }
    return r;
}

void InterpCodegen::FreeTo(int top) {
    if (top < local_top_) {
        top = local_top_;
    }
    stack_top_ = top;
}

void InterpCodegen::EnsureStack(int n) {
    if (stack_top_ < n) {
        stack_top_ = n;
    }
    if (cur_proto_ && stack_top_ > cur_proto_->max_stack) {
        cur_proto_->max_stack = stack_top_;
    }
}

int InterpCodegen::CodeSize() const {
    return check_only_ ? check_ip_ : static_cast<int>(cur_proto_->code.size());
}

int64_t InterpCodegen::StringId(const std::string &s) {
    return check_only_ ? 0 : s_->GetConstString().Alloc(s);
}

int InterpCodegen::AddConst(const CVar &v) {
    if (check_only_) return 0;
    cur_proto_->constants.push_back(v);
    return static_cast<int>(cur_proto_->constants.size()) - 1;
}

int InterpCodegen::AddStringConst(const std::string &s) {
    if (check_only_) return 0;
    CVar v{};
    v.type_ = static_cast<int>(VarType::StringId);
    v.data_.i = StringId(s);
    return AddConst(v);
}

int InterpCodegen::Emit(Op op, int a, int b, int c, int sbx) {
    if (a < 0 || a > kMaxFunctionRegisterIndex || b < 0 || b > kMaxFunctionRegisterIndex || c < 0 || c > kMaxFunctionRegisterIndex) {
        ThrowFakeluaException("interpreter: instruction operand out of range");
    }
    if (check_only_) return check_ip_++;
    Inst inst;
    inst.op = op;
    inst.a = static_cast<uint8_t>(a);
    inst.b = static_cast<uint8_t>(b);
    inst.c = static_cast<uint8_t>(c);
    inst.sbx = sbx;
    if (op == Op::NEWBOX) {
        cur_proto_->uses_boxes = true;
    }
    const int ip = CodeSize();
    cur_proto_->code.push_back(inst);
    cur_proto_->lineinfo.push_back(cur_line_);
    return ip;
}

void InterpCodegen::PatchSbx(int ip, int dest) {
    if (check_only_) return;
    cur_proto_->code[static_cast<size_t>(ip)].sbx = dest - ip - 1;
}

int InterpCodegen::LoadConstTo(int dest, const CVar &v) {
    if (v.type_ == static_cast<int>(VarType::Nil)) {
        Emit(Op::LOADNIL, dest);
        return dest;
    }
    if (v.type_ == static_cast<int>(VarType::Bool)) {
        Emit(Op::LOADBOOL, dest, v.data_.b ? 1 : 0);
        return dest;
    }
    const int k = AddConst(v);
    Emit(Op::LOADK, dest, 0, 0, k);
    return dest;
}

int InterpCodegen::MoveTo(int dest, int src) {
    if (dest != src) {
        Emit(Op::MOVE, dest, src);
    }
    return dest;
}

int InterpCodegen::CommitDest(int dest, int src) {
    return dest >= 0 ? MoveTo(dest, src) : src;
}

int InterpCodegen::LocalAssignDest(const SyntaxTreeVar *var) {
    if (!var || var->GetVarKind() != VarKind::kSimple) {
        return -1;
    }
    const auto it = var_to_def_map_.find(var);
    if (it == var_to_def_map_.end()) {
        return -1;
    }
    VarDef *def = it->second;
    if (def->defining_func == cur_func_ && def->reg >= 0) {
        return def->reg;
    }
    return -1;
}

void InterpCodegen::StoreLocal(int dest, int src) {
    MoveTo(dest, src);
}

int InterpCodegen::LoadLocal(VarDef *def) {
    if (def->defining_func == cur_func_) {
        return def->reg;
    }
    if (def->defining_func != nullptr) {
        int idx = 0;
        if (cur_func_) {
            const auto it = std::find(cur_func_->captured_vars.begin(), cur_func_->captured_vars.end(), def);
            if (it != cur_func_->captured_vars.end()) {
                idx = static_cast<int>(it - cur_func_->captured_vars.begin());
            }
        }
        const int r = AllocReg();
        Emit(Op::GETUPVAL, r, idx);
        return r;
    }
    const int r = AllocReg();
    Emit(Op::GETGLOBAL, r, 0, 0, AddStringConst(def->name));
    return r;
}

int InterpCodegen::EmitThrow(const std::string &msg) {
    return Emit(Op::THROW, 0, 0, 0, AddStringConst(msg));
}

bool InterpCodegen::LastPreservesMulti(const SyntaxTreeInterfacePtr &exp) const {
    if (!ar_) return false;
    if (IsVarargExp(exp)) return true;
    if (!ar_->function_call_exps.contains(exp.get())) return false;
    const std::string callee = ar_->callee_names.contains(exp.get()) ? ar_->callee_names.at(exp.get()) : "";
    if (!callee.empty() && ar_->function_max_returns.contains(callee) && ar_->function_max_returns.at(callee) == 1) {
        return false;
    }
    return true;
}

bool InterpCodegen::IsPackageHeaderStmt(const SyntaxTreeInterfacePtr &stmt) const {
    if (cur_package_name_.empty()) return false;
    std::string ignored;
    return ExtractPackageName(stmt, ignored);
}

bool InterpCodegen::IsLocalVarAssigned(const VarDef *def) const {
    return def != nullptr && def->is_assigned;
}

CVar InterpCodegen::LiteralFromExp(const SyntaxTreeInterfacePtr &exp) {
    CVar v = interp_rt::Nil();
    if (!exp || exp->Type() != SyntaxTreeType::Exp) return v;
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    switch (e->GetExpKind()) {
        case ExpKind::kNil:
            return interp_rt::Nil();
        case ExpKind::kTrue:
            return interp_rt::Bool(true);
        case ExpKind::kFalse:
            return interp_rt::Bool(false);
        case ExpKind::kNumber:
            if (IsInteger(e->ExpValue())) {
                return interp_rt::Int(ToInteger(e->ExpValue()));
            }
            return interp_rt::Float(ToFloat(e->ExpValue()));
        case ExpKind::kUnop: {
            TableKeyKind kind = TableKeyKind::kInt;
            std::string canonical;
            int64_t int_value = 0;
            double float_value = 0;
            if (ClassifyConstNumberExp(exp, kind, canonical, int_value, float_value)) {
                if (ConstNumberExpIsIntValue(kind, exp)) {
                    return interp_rt::Int(int_value);
                }
                return interp_rt::Float(ConstNumberExpToDouble(kind, int_value, float_value, exp));
            }
            return interp_rt::Nil();
        }
        case ExpKind::kString: {
            CVar s{};
            s.type_ = static_cast<int>(VarType::StringId);
            s.data_.i = StringId(e->ExpValue());
            return s;
        }
        case ExpKind::kPrefixExp: {
            // `(1.5)` 这类括号字面量：预处理不当成复杂表达式，必须在这里拆开。
            const auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
            if (pe && pe->GetPrefixKind() == PrefixExpKind::kExp) {
                return LiteralFromExp(pe->GetValue());
            }
            return interp_rt::Nil();
        }
        default:
            return interp_rt::Nil();
    }
}

int InterpCodegen::ResolveSimpleName(const SyntaxTreeVar *var, const std::string &name, bool as_callee) {
    (void) as_callee;
    if (const auto it = var_to_def_map_.find(var); it != var_to_def_map_.end()) {
        VarDef *def = it->second;
        if (def->defining_func == cur_func_ || def->defining_func != nullptr) {
            return LoadLocal(def);
        }
        // 文件级 local function：没有函数内局部槽，按绑定定义节点的原型构造闭包（对齐 CGen FlMakeClosure）。
        if (def->def_node && def->def_node->Type() == SyntaxTreeType::LocalFunction) {
            if (const auto fit = func_map_.find(def->def_node); fit != func_map_.end() && (check_only_ || fit->second->proto)) {
                const int r = AllocReg();
                int idx = 0;
                if (!check_only_) {
                    idx = static_cast<int>(cur_proto_->child_protos.size());
                    cur_proto_->child_protos.push_back(fit->second->proto);
                }
                Emit(Op::CLOSURE, r, 0, 0, idx);
                return r;
            }
        }
    } else if (const auto nit = named_protos_.find(name); nit != named_protos_.end()) {
        const int r = AllocReg();
        int idx = 0;
        if (!check_only_) {
            idx = static_cast<int>(cur_proto_->child_protos.size());
            cur_proto_->child_protos.push_back(nit->second);
        }
        Emit(Op::CLOSURE, r, 0, 0, idx);
        return r;
    }
    if (name == "_VERSION") {
        const int r = AllocReg();
        CVar v{};
        v.type_ = static_cast<int>(VarType::StringId);
        v.data_.i = StringId(std::string("Fakelua ") + FAKELUA_VERSION_STRING);
        LoadConstTo(r, v);
        return r;
    }
    const int r = AllocReg();
    Emit(Op::GETGLOBAL, r, 0, 0, AddStringConst(name));
    return r;
}

void InterpCodegen::AssignToVar(const SyntaxTreeVar *var, int src) {
    const auto it = var_to_def_map_.find(var);
    if (it != var_to_def_map_.end()) {
        VarDef *def = it->second;
        if (def->defining_func == cur_func_) {
            StoreLocal(def->reg, src);
            return;
        }
        if (def->defining_func != nullptr) {
            int idx = 0;
            if (cur_func_) {
                const auto vit = std::find(cur_func_->captured_vars.begin(), cur_func_->captured_vars.end(), def);
                if (vit != cur_func_->captured_vars.end()) {
                    idx = static_cast<int>(vit - cur_func_->captured_vars.begin());
                }
            }
            Emit(Op::SETUPVAL, src, idx);
            return;
        }
        Emit(Op::SETGLOBAL, src, 0, 0, AddStringConst(def->name));
        return;
    }
    Emit(Op::SETGLOBAL, src, 0, 0, AddStringConst(var->GetName()));
}

std::string InterpCodegen::CompileFuncName(const SyntaxTreeInterfacePtr &ptr) {
    const auto name = std::dynamic_pointer_cast<SyntaxTreeFuncname>(ptr);
    const auto funcnamelistptr = name->FuncNameList();
    const auto funcnamelist = std::dynamic_pointer_cast<SyntaxTreeFuncnamelist>(funcnamelistptr);
    const auto &namelist = funcnamelist->Funcnames();
    return namelist[0];
}

void InterpCodegen::ResolveScopes(const SyntaxTreeInterfacePtr &node, std::vector<Scope> &scopes, std::vector<FuncInfo *> &func_stack, FuncInfo *cur_func) {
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
        VarDef *ptr = def.get();
        scopes.back().vars[name] = ptr;
        all_defs_.push_back(std::move(def));
        stmt_var_to_def_[{def_node, name}] = ptr;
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

            std::string orig_name;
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
                new_func->unique_c_name = orig_name;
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
                            VarDef *ptr = def.get();
                            all_defs_.push_back(std::move(def));
                            scopes.back().vars[pname] = ptr;
                            stmt_var_to_def_[{parlist.get(), pname}] = ptr;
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
            if (const auto vl = std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist())) {
                for (const auto &v: vl->Vars()) {
                    const auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(v);
                    if (var && var->GetVarKind() == VarKind::kSimple) {
                        if (const auto it = var_to_def_map_.find(var.get()); it != var_to_def_map_.end()) {
                            it->second->is_assigned = true;
                        }
                    }
                }
            }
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
            // Enter/Exit，否则 until 里的名字会掉出作用域被当成 global。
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

int InterpCodegen::EmitClosure(FuncInfo *child) {
    CompileFunction(child);
    if (check_only_) {
        const int r = AllocReg();
        Emit(Op::CLOSURE, r);
        return r;
    }
    child->proto->upvalues.clear();
    for (VarDef *def: child->captured_vars) {
        UpvalDesc uv;
        if (def->defining_func == cur_func_) {
            uv.in_stack = true;
            uv.idx = static_cast<uint16_t>(def->reg);
        } else {
            uv.in_stack = false;
            int idx = 0;
            if (cur_func_) {
                const auto it = std::find(cur_func_->captured_vars.begin(), cur_func_->captured_vars.end(), def);
                if (it != cur_func_->captured_vars.end()) {
                    idx = static_cast<int>(it - cur_func_->captured_vars.begin());
                }
            }
            uv.idx = static_cast<uint16_t>(idx);
        }
        child->proto->upvalues.push_back(uv);
        if (uv.in_stack) {
            cur_proto_->uses_boxes = true;
        }
    }
    const int idx = static_cast<int>(cur_proto_->child_protos.size());
    cur_proto_->child_protos.push_back(child->proto);
    const int r = AllocReg();
    Emit(Op::CLOSURE, r, 0, 0, idx);
    return r;
}

void InterpCodegen::CompileFunction(FuncInfo *func) {
    if (!func || func->compiled) {
        return;
    }
    const LineScope func_line(cur_line_, func->node);
    FuncInfo *prev_func = cur_func_;
    FuncProto *prev_proto = cur_proto_;
    const int prev_stack = stack_top_;
    const int prev_local = local_top_;
    auto prev_loops = std::move(loops_);
    auto prev_label_scopes = std::move(label_scopes_);

    func->compiled = true;
    const int prev_check_ip = check_ip_;
    check_ip_ = 0;
    if (!check_only_ && !func->proto) {
        auto proto = std::make_unique<FuncProto>();
        proto->unit = unit_;
        proto->name = LuaCallFrameName(func->name, func->parent == nullptr, cur_package_name_);
        proto->param_count = static_cast<int>(func->params.size());
        proto->is_vararg = func->is_vararg;
        proto->max_stack = proto->param_count;
        func->proto = proto.get();
        unit_->protos.push_back(std::move(proto));
    }

    if (func->parent == nullptr) {
        const bool is_local_fn = func->node && func->node->Type() == SyntaxTreeType::LocalFunction;
        if (is_local_fn) {
            if (!check_only_ && !func->name.empty()) {
                unit_->local_funcs[func->name] = func->proto;
            }
        } else if (!func->unique_c_name.empty()) {
            named_protos_[func->unique_c_name] = func->proto;
            if (!func->name.empty() && func->name != func->unique_c_name) {
                named_protos_[func->name] = func->proto;
            }
        }
    }

    cur_func_ = func;
    cur_proto_ = func->proto;
    stack_top_ = static_cast<int>(func->params.size());
    local_top_ = stack_top_;
    loops_.clear();
    label_scopes_.clear();

    if (func->funcbody) {
        const auto fb = std::dynamic_pointer_cast<SyntaxTreeFuncbody>(func->funcbody);
        if (const auto parlist = std::dynamic_pointer_cast<SyntaxTreeParlist>(fb->Parlist())) {
            if (const auto namelist = std::dynamic_pointer_cast<SyntaxTreeNamelist>(parlist->Namelist())) {
                int i = 0;
                for (const auto &pname: namelist->Names()) {
                    if (const auto it = stmt_var_to_def_.find({parlist.get(), pname}); it != stmt_var_to_def_.end()) {
                        it->second->reg = i;
                        if (it->second->is_captured) {
                            Emit(Op::NEWBOX, i);
                        }
                    }
                    ++i;
                }
            }
        }
        CompileStmtBlock(fb->Block());
        const auto block_ptr = std::dynamic_pointer_cast<SyntaxTreeBlock>(fb->Block());
        const bool ends_ret = block_ptr && !block_ptr->Stmts().empty() && block_ptr->Stmts().back()->Type() == SyntaxTreeType::Return;
        if (!ends_ret) {
            const int r = AllocReg();
            Emit(Op::LOADNIL, r);
            Emit(Op::RETURN, r, 1);
        }
    } else {
        const int r = AllocReg();
        Emit(Op::LOADNIL, r);
        Emit(Op::RETURN, r, 1);
    }

    if (!check_only_ && func->proto) {
        func->proto->call_cache.assign(func->proto->code.size(), {});
    }

    check_ip_ = prev_check_ip;
    cur_func_ = prev_func;
    cur_proto_ = prev_proto;
    stack_top_ = prev_stack;
    local_top_ = prev_local;
    loops_ = std::move(prev_loops);
    label_scopes_ = std::move(prev_label_scopes);
}

void InterpCodegen::CompileStmtBlock(const SyntaxTreeInterfacePtr &block) {
    if (!block) return;
    const auto block_ptr = std::dynamic_pointer_cast<SyntaxTreeBlock>(block);
    label_scopes_.emplace_back();
    for (const auto &stmt: block_ptr->Stmts()) {
        CompileStmt(stmt);
    }
    LabelScope &sc = label_scopes_.back();
    if (label_scopes_.size() == 1) {
        for (auto &[label, ips]: sc.pending) {
            const auto it = sc.defined.find(label);
            if (it == sc.defined.end()) {
                ThrowError("no visible label '" + label + "' for goto", block);
            }
            for (int ip: ips) {
                PatchSbx(ip, it->second);
            }
        }
    } else {
        LabelScope &parent = label_scopes_[label_scopes_.size() - 2];
        for (auto &[label, ips]: sc.pending) {
            bool resolved = false;
            for (int i = static_cast<int>(label_scopes_.size()) - 2; i >= 0; --i) {
                const auto it = label_scopes_[static_cast<size_t>(i)].defined.find(label);
                if (it != label_scopes_[static_cast<size_t>(i)].defined.end()) {
                    for (int ip: ips) {
                        PatchSbx(ip, it->second);
                    }
                    resolved = true;
                    break;
                }
            }
            if (!resolved) {
                auto &dst = parent.pending[label];
                dst.insert(dst.end(), ips.begin(), ips.end());
            }
        }
    }
    label_scopes_.pop_back();
}

void InterpCodegen::CompileStmt(const SyntaxTreeInterfacePtr &stmt) {
    if (!stmt) return;
    if (IsPackageHeaderStmt(stmt)) return;
    const LineScope line(cur_line_, stmt.get());
    const int saved = stack_top_;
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
            CompileFunctioncall(stmt, false);
            FreeTo(saved);
            break;
        case SyntaxTreeType::Block:
            CompileStmtBlock(stmt);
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
            CompileStmtBreak();
            break;
        case SyntaxTreeType::Continue:
            CompileStmtContinue();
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
}

void InterpCodegen::CompileStmtReturn(const SyntaxTreeInterfacePtr &stmt) {
    const auto return_stmt = std::dynamic_pointer_cast<SyntaxTreeReturn>(stmt);
    auto explist = return_stmt->Explist();
    if (!explist) {
        const int r = AllocReg();
        Emit(Op::LOADNIL, r);
        Emit(Op::RETURN, r, 1);
        return;
    }
    const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(explist);
    const auto &exps = explist_ptr->Exps();
    if (exps.empty()) {
        const int r = AllocReg();
        Emit(Op::LOADNIL, r);
        Emit(Op::RETURN, r, 1);
        return;
    }
    if (exps.size() == 1) {
        // Lua 语义：`return f(...)` 是尾调用；`return (f(...))` 不是（括号是 kExp）。
        if (IsFunctionCallExp(exps[0])) {
            const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exps[0]);
            const auto pe = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(e->Right());
            CompileFunctioncall(pe->GetValue(), true, true);
            return;
        }
        const int r = CompileExp(exps[0], true);
        Emit(Op::RETURN, r, 0);
        return;
    }
    const bool last_multi = LastPreservesMulti(exps.back());
    std::vector<int> regs;
    for (size_t i = 0; i < exps.size(); ++i) {
        const bool pres = (i + 1 == exps.size()) && last_multi;
        regs.push_back(CompileExp(exps[i], pres));
    }
    // 必须在 CompileExp 之后再取 base：表达式临时槽从当时的 stack_top_ 往上长，
    // 若先占 [base, base+n) 再 MoveTo，会把已经算好的字面量/临时量冲掉
    // （return f, t, 0 在 t 是参数时会变成 f, t, t）。
    const int base = stack_top_;
    EnsureStack(base + static_cast<int>(regs.size()));
    for (size_t i = 0; i < regs.size(); ++i) {
        MoveTo(base + static_cast<int>(i), regs[i]);
    }
    if (last_multi) {
        Emit(Op::COMBINE, base, static_cast<int>(regs.size()) - 1);
        Emit(Op::RETURN, base, 0);
    } else {
        Emit(Op::MAKEMULTI, base, static_cast<int>(regs.size()));
        Emit(Op::RETURN, base, 0);
    }
}

void InterpCodegen::CompileStmtLocalVar(const SyntaxTreeInterfacePtr &stmt) {
    const auto local_var = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
    const auto namelist_ptr = std::dynamic_pointer_cast<SyntaxTreeNamelist>(local_var->Namelist());
    const auto &names = namelist_ptr->Names();
    static const std::vector<SyntaxTreeInterfacePtr> empty_exps;
    const auto explist = local_var->Explist();
    const auto &exps = explist ? std::dynamic_pointer_cast<SyntaxTreeExplist>(explist)->Exps() : empty_exps;

    std::vector<VarDef *> defs;
    defs.reserve(names.size());
    for (const auto &name: names) {
        VarDef *def = stmt_var_to_def_.at({stmt.get(), name});
        if (def->defining_func == nullptr) {
            file_level_names_.insert(name);
            def->reg = -1;
        } else if (def->reg < 0) {
            def->reg = AllocLocal();
            if (def->is_captured) {
                Emit(Op::NEWBOX, def->reg);
            }
        }
        defs.push_back(def);
    }

    const bool last_multi = !exps.empty() && LastPreservesMulti(exps.back()) && names.size() > exps.size();
    if (last_multi) {
        for (size_t i = 0; i + 1 < exps.size(); ++i) {
            const int r = CompileExp(exps[i], false);
            if (defs[i]->defining_func == nullptr) {
                Emit(Op::SETGLOBAL, r, 0, 0, AddStringConst(names[i]));
            } else {
                StoreLocal(defs[i]->reg, r);
            }
        }
        const int callr = CompileExp(exps.back(), true);
        for (size_t i = exps.size() - 1; i < names.size(); ++i) {
            const int r = AllocReg();
            Emit(Op::UNBOX, r, callr, static_cast<int>(i - (exps.size() - 1)));
            if (defs[i]->defining_func == nullptr) {
                Emit(Op::SETGLOBAL, r, 0, 0, AddStringConst(names[i]));
            } else {
                StoreLocal(defs[i]->reg, r);
            }
        }
        return;
    }

    for (size_t i = 0; i < names.size(); ++i) {
        int r;
        const int dest = (defs[i]->defining_func == nullptr) ? -1 : defs[i]->reg;
        if (i < exps.size()) {
            r = CompileExp(exps[i], false, dest);
        } else {
            r = dest >= 0 ? dest : AllocReg();
            Emit(Op::LOADNIL, r);
        }
        if (defs[i]->defining_func == nullptr) {
            Emit(Op::SETGLOBAL, r, 0, 0, AddStringConst(names[i]));
        } else if (r != dest) {
            StoreLocal(defs[i]->reg, r);
        }
    }
    for (size_t i = names.size(); i < exps.size(); ++i) {
        CompileExp(exps[i], false);
    }
}

void InterpCodegen::CompileStmtAssign(const SyntaxTreeInterfacePtr &stmt) {
    const auto assign = std::dynamic_pointer_cast<SyntaxTreeAssign>(stmt);
    const auto varlist_ptr = std::dynamic_pointer_cast<SyntaxTreeVarlist>(assign->Varlist());
    const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(assign->Explist());
    const auto &vars = varlist_ptr->Vars();
    const auto &exps = explist_ptr->Exps();
    const auto v_ptr = std::dynamic_pointer_cast<SyntaxTreeVar>(vars[0]);
    const int dest = LocalAssignDest(v_ptr.get());
    const int r = CompileExp(exps[0], false, dest);
    if (dest < 0) {
        AssignToVar(v_ptr.get(), r);
    } else if (r != dest) {
        StoreLocal(dest, r);
    }
}

void InterpCodegen::CompileStmtWhile(const SyntaxTreeInterfacePtr &stmt) {
    const auto while_stmt = std::dynamic_pointer_cast<SyntaxTreeWhile>(stmt);
    LoopInfo loop;
    loop.kind = LoopInfo::kWhile;
    loop.continue_ip = CodeSize();
    const int saved = stack_top_;
    const int cond = CompileExp(while_stmt->Exp(), false);
    const int jmpf = Emit(Op::TESTJMP, cond, 0);
    FreeTo(saved);
    loops_.push_back(std::move(loop));
    CompileStmtBlock(while_stmt->Block());
    Emit(Op::JMP, 0, 0, 0, loops_.back().continue_ip - CodeSize() - 1);
    const int end = CodeSize();
    PatchSbx(jmpf, end);
    for (int ip: loops_.back().break_jmps) {
        PatchSbx(ip, end);
    }
    loops_.pop_back();
}

void InterpCodegen::CompileStmtRepeat(const SyntaxTreeInterfacePtr &stmt) {
    const auto repeat_stmt = std::dynamic_pointer_cast<SyntaxTreeRepeat>(stmt);
    LoopInfo loop;
    loop.kind = LoopInfo::kRepeat;
    const int start = CodeSize();
    loops_.push_back(std::move(loop));
    CompileStmtBlock(repeat_stmt->Block());
    loops_.back().continue_ip = CodeSize();
    const int saved = stack_top_;
    const int cond = CompileExp(repeat_stmt->Exp(), false);
    const int jmp_true = Emit(Op::TESTJMP, cond, 1);
    Emit(Op::JMP, 0, 0, 0, start - CodeSize() - 1);
    const int end = CodeSize();
    PatchSbx(jmp_true, end);
    for (int ip: loops_.back().break_jmps) {
        PatchSbx(ip, end);
    }
    for (int ip: loops_.back().continue_jmps) {
        PatchSbx(ip, loops_.back().continue_ip);
    }
    FreeTo(saved);
    loops_.pop_back();
}

void InterpCodegen::CompileStmtIf(const SyntaxTreeInterfacePtr &stmt) {
    const auto if_stmt = std::dynamic_pointer_cast<SyntaxTreeIf>(stmt);
    std::vector<int> end_jmps;
    auto emit_branch = [&](const SyntaxTreeInterfacePtr &cond_exp, const SyntaxTreeInterfacePtr &block) {
        const int saved = stack_top_;
        const int cond = CompileExp(cond_exp, false);
        const int jmpf = Emit(Op::TESTJMP, cond, 0);
        FreeTo(saved);
        CompileStmtBlock(block);
        end_jmps.push_back(Emit(Op::JMP));
        PatchSbx(jmpf, CodeSize());
    };
    emit_branch(if_stmt->Exp(), if_stmt->Block());
    if (const auto elseifs_node = if_stmt->ElseIfs()) {
        const auto elseif_list = std::dynamic_pointer_cast<SyntaxTreeElseiflist>(elseifs_node);
        for (size_t i = 0; i < elseif_list->ElseifSize(); ++i) {
            emit_branch(elseif_list->ElseifExp(i), elseif_list->ElseifBlock(i));
        }
    }
    if (const auto else_block = if_stmt->ElseBlock()) {
        CompileStmtBlock(else_block);
    }
    const int end = CodeSize();
    for (int ip: end_jmps) {
        PatchSbx(ip, end);
    }
}

void InterpCodegen::CompileStmtBreak() {
    if (loops_.empty()) {
        ThrowFakeluaException("break not inside loop");
    }
    loops_.back().break_jmps.push_back(Emit(Op::JMP));
}

void InterpCodegen::CompileStmtContinue() {
    if (loops_.empty()) {
        ThrowFakeluaException("continue not inside loop");
    }
    if (loops_.back().continue_ip >= 0) {
        const int ip = Emit(Op::JMP);
        PatchSbx(ip, loops_.back().continue_ip);
    } else {
        loops_.back().continue_jmps.push_back(Emit(Op::JMP));
    }
}

void InterpCodegen::CompileStmtGoto(const SyntaxTreeInterfacePtr &stmt) {
    const auto goto_stmt = std::dynamic_pointer_cast<SyntaxTreeGoto>(stmt);
    const auto &label = goto_stmt->GetLabel();
    const int ip = Emit(Op::JMP);
    for (int i = static_cast<int>(label_scopes_.size()) - 1; i >= 0; --i) {
        const auto it = label_scopes_[static_cast<size_t>(i)].defined.find(label);
        if (it != label_scopes_[static_cast<size_t>(i)].defined.end()) {
            PatchSbx(ip, it->second);
            return;
        }
    }
    if (label_scopes_.empty()) {
        ThrowError("no visible label '" + label + "' for goto", stmt);
    }
    label_scopes_.back().pending[label].push_back(ip);
}

void InterpCodegen::CompileStmtLabel(const SyntaxTreeInterfacePtr &stmt) {
    const auto label_stmt = std::dynamic_pointer_cast<SyntaxTreeLabel>(stmt);
    const auto &name = label_stmt->GetName();
    if (label_scopes_.empty()) {
        ThrowError("label '" + name + "' outside a block", stmt);
    }
    LabelScope &sc = label_scopes_.back();
    if (sc.defined.contains(name)) {
        ThrowError("label '" + name + "' already defined", stmt);
    }
    const int ip = CodeSize();
    sc.defined[name] = ip;
    if (const auto it = sc.pending.find(name); it != sc.pending.end()) {
        for (int jmp: it->second) {
            PatchSbx(jmp, ip);
        }
        sc.pending.erase(it);
    }
}

void InterpCodegen::CompileStmtForLoop(const SyntaxTreeInterfacePtr &stmt) {
    const auto for_stmt = std::dynamic_pointer_cast<SyntaxTreeForLoop>(stmt);
    const int saved = stack_top_;
    const int ctrl = AllocReg();
    const int endv = AllocReg();
    const int step = AllocReg();
    VarDef *ldef = stmt_var_to_def_.at({stmt.get(), for_stmt->Name()});
    if (ldef->reg < 0) {
        ldef->reg = AllocLocal();
    }
    // FORPREP/FORLOOP 约定 R(A+3) 就是用户可见的循环变量；先占槽再编译初值，
    // 避免 begin/end/step 的临时寄存器插到 ctrl 和 i 中间。
    if (ldef->reg != ctrl + 3) {
        ThrowError("numeric for: loop variable is not R(A+3)", stmt);
    }
    CompileExp(for_stmt->ExpBegin(), false, ctrl);
    CompileExp(for_stmt->ExpEnd(), false, endv);
    if (for_stmt->ExpStep()) {
        CompileExp(for_stmt->ExpStep(), false, step);
    } else {
        LoadConstTo(step, interp_rt::Int(1));
    }

    LoopInfo loop;
    loop.kind = LoopInfo::kFor;
    const int prep = Emit(Op::FORPREP, ctrl);
    const int loop_head = CodeSize();
    // 先换新 box。FORLOOP 写 R(A+3) 时会清 box 指针，避免写穿上一轮闭包。
    if (ldef->is_captured) {
        Emit(Op::NEWBOX, ldef->reg);
    }

    loop.continue_ip = -1;
    loops_.push_back(std::move(loop));
    CompileStmtBlock(for_stmt->Block());
    loops_.back().continue_ip = CodeSize();
    for (int ip: loops_.back().continue_jmps) {
        PatchSbx(ip, loops_.back().continue_ip);
    }
    const int loop_op = Emit(Op::FORLOOP, ctrl);
    PatchSbx(loop_op, loop_head);
    const int end = CodeSize();
    PatchSbx(prep, end);
    for (int ip: loops_.back().break_jmps) {
        PatchSbx(ip, end);
    }
    loops_.pop_back();
    FreeTo(saved);
}

InterpCodegen::PairsIpairsKind InterpCodegen::TryMatchPairsIpairs(const std::shared_ptr<SyntaxTreeExplist> &explist_ptr, SyntaxTreeInterfacePtr &out_tbl_arg) {
    if (explist_ptr->Exps().size() != 1) return PairsIpairsKind::kNone;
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

void InterpCodegen::CompileStmtForIn(const SyntaxTreeInterfacePtr &stmt) {
    const auto for_in = std::dynamic_pointer_cast<SyntaxTreeForIn>(stmt);
    const auto namelist_ptr = std::dynamic_pointer_cast<SyntaxTreeNamelist>(for_in->Namelist());
    const auto &names = namelist_ptr->Names();
    const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(for_in->Explist());

    std::vector<VarDef *> defs;
    for (const auto &n: names) {
        VarDef *def = stmt_var_to_def_.at({stmt.get(), n});
        if (def->reg < 0) {
            def->reg = AllocLocal();
        }
        defs.push_back(def);
    }

    SyntaxTreeInterfacePtr tbl_exp_node;
    const auto kind = TryMatchPairsIpairs(explist_ptr, tbl_exp_node);
    auto bind_loop_vars = [&](int kreg, int vreg) {
        if (defs[0]->is_captured) {
            Emit(Op::NEWBOX, defs[0]->reg);
        }
        StoreLocal(defs[0]->reg, kreg);
        if (defs.size() >= 2) {
            if (defs[1]->is_captured) {
                Emit(Op::NEWBOX, defs[1]->reg);
            }
            StoreLocal(defs[1]->reg, vreg);
        }
        for (size_t i = 2; i < defs.size(); ++i) {
            if (defs[i]->is_captured) {
                Emit(Op::NEWBOX, defs[i]->reg);
            }
            Emit(Op::LOADNIL, defs[i]->reg);
        }
    };
    if (kind == PairsIpairsKind::kIpairs) {
        const int tbl = CompileExp(tbl_exp_node, false);
        const int idx = AllocReg();
        LoadConstTo(idx, interp_rt::Int(1));
        LoopInfo loop;
        loop.kind = LoopInfo::kForIn;
        const int head = CodeSize();
        loop.continue_ip = -1;
        const int vreg = AllocReg();
        Emit(Op::GETTABLE, vreg, tbl, idx);
        const int nlit = AllocReg();
        Emit(Op::LOADNIL, nlit);
        const int vnil = AllocReg();
        Emit(Op::EQ, vnil, vreg, nlit);
        const int jmp_exit = Emit(Op::TESTJMP, vnil, 1);
        bind_loop_vars(idx, vreg);
        loops_.push_back(std::move(loop));
        CompileStmtBlock(for_in->Block());
        const int cont = CodeSize();
        loops_.back().continue_ip = cont;
        for (int ip: loops_.back().continue_jmps) {
            PatchSbx(ip, cont);
        }
        const int one = AllocReg();
        LoadConstTo(one, interp_rt::Int(1));
        Emit(Op::ADD, idx, idx, one);
        Emit(Op::JMP, 0, 0, 0, head - CodeSize() - 1);
        const int end = CodeSize();
        PatchSbx(jmp_exit, end);
        for (int ip: loops_.back().break_jmps) {
            PatchSbx(ip, end);
        }
        loops_.pop_back();
        return;
    }
    if (kind == PairsIpairsKind::kPairs) {
        const int tbl = CompileExp(tbl_exp_node, false);
        const int sz = AllocReg();
        Emit(Op::TABCOUNT, sz, tbl);
        const int idx = AllocReg();
        LoadConstTo(idx, interp_rt::Int(0));
        LoopInfo loop;
        loop.kind = LoopInfo::kForIn;
        const int head = CodeSize();
        loop.continue_ip = -1;
        const int cmp = AllocReg();
        Emit(Op::LT, cmp, idx, sz);
        const int jmp_exit = Emit(Op::TESTJMP, cmp, 0);
        const int kreg = AllocReg();
        const int vreg = AllocReg();
        Emit(Op::TABENT, tbl, kreg, vreg, 0);
        if (!check_only_) cur_proto_->code.back().sbx = idx;
        const int vnil = AllocReg();
        const int nlit = AllocReg();
        Emit(Op::LOADNIL, nlit);
        Emit(Op::EQ, vnil, vreg, nlit);
        const int skip_body = Emit(Op::TESTJMP, vnil, 1);
        bind_loop_vars(kreg, vreg);
        loops_.push_back(std::move(loop));
        CompileStmtBlock(for_in->Block());
        const int cont = CodeSize();
        loops_.back().continue_ip = cont;
        for (int ip: loops_.back().continue_jmps) {
            PatchSbx(ip, cont);
        }
        PatchSbx(skip_body, cont);
        const int one = AllocReg();
        LoadConstTo(one, interp_rt::Int(1));
        Emit(Op::ADD, idx, idx, one);
        Emit(Op::JMP, 0, 0, 0, head - CodeSize() - 1);
        const int end = CodeSize();
        PatchSbx(jmp_exit, end);
        for (int ip: loops_.back().break_jmps) {
            PatchSbx(ip, end);
        }
        loops_.pop_back();
        return;
    }

    const auto &exps = explist_ptr->Exps();
    // 迭代器三元组必须是 local：CALL 的结果槽是 AllocReg 临时量，
    // 若 f/s/var 也只是 temp，stack_top_ 回落后会和 CALL 帧重叠，
    // 第一次迭代就把函数冲掉，或 MoveTo 把 state/ctrl 搅乱。
    const int iter_f = AllocLocal();
    const int iter_s = AllocLocal();
    const int iter_var = AllocLocal();
    if (exps.size() == 1) {
        const int e0 = CompileExp(exps[0], true);
        // Always unbox 0,1,2 — UnboxMulti on non-multi returns the value for idx 0 and nil else.
        Emit(Op::UNBOX, iter_f, e0, 0);
        Emit(Op::UNBOX, iter_s, e0, 1);
        Emit(Op::UNBOX, iter_var, e0, 2);
    } else if (exps.size() == 2) {
        MoveTo(iter_f, CompileExp(exps[0], false));
        const int e1 = CompileExp(exps[1], true);
        Emit(Op::UNBOX, iter_f, iter_f, 0);
        Emit(Op::UNBOX, iter_s, e1, 0);
        Emit(Op::UNBOX, iter_var, e1, 1);
    } else {
        MoveTo(iter_f, CompileExp(exps[0], false));
        MoveTo(iter_s, CompileExp(exps[1], false));
        const int e2 = CompileExp(exps[2], exps.size() == 3);
        Emit(Op::UNBOX, iter_f, iter_f, 0);
        Emit(Op::UNBOX, iter_s, iter_s, 0);
        Emit(Op::UNBOX, iter_var, e2, 0);
        for (size_t i = 3; i < exps.size(); ++i) {
            (void) CompileExp(exps[i], i + 1 == exps.size());
        }
    }

    LoopInfo loop;
    loop.kind = LoopInfo::kForIn;
    const int head = CodeSize();
    loop.continue_ip = head;
    const int base = stack_top_;
    EnsureStack(base + 3);
    MoveTo(base, iter_f);
    MoveTo(base + 1, iter_s);
    MoveTo(base + 2, iter_var);
    Emit(Op::CALL, base, 2, 0);
    stack_top_ = base + 1;
    const int res = base;
    for (size_t i = 0; i < defs.size(); ++i) {
        const int r = AllocReg();
        Emit(Op::UNBOX, r, res, static_cast<int>(i));
        if (defs[i]->is_captured) {
            Emit(Op::NEWBOX, defs[i]->reg);
        }
        StoreLocal(defs[i]->reg, r);
    }
    const int first = defs[0]->reg;
    const int nlit = AllocReg();
    Emit(Op::LOADNIL, nlit);
    const int isnil = AllocReg();
    Emit(Op::EQ, isnil, first, nlit);
    const int jmp_exit = Emit(Op::TESTJMP, isnil, 1);
    MoveTo(iter_var, first);
    loops_.push_back(std::move(loop));
    CompileStmtBlock(for_in->Block());
    const int cont = CodeSize();
    loops_.back().continue_ip = cont;
    for (int ip: loops_.back().continue_jmps) {
        PatchSbx(ip, cont);
    }
    Emit(Op::JMP, 0, 0, 0, head - CodeSize() - 1);
    const int end = CodeSize();
    PatchSbx(jmp_exit, end);
    for (int ip: loops_.back().break_jmps) {
        PatchSbx(ip, end);
    }
    loops_.pop_back();
}

void InterpCodegen::CompileStmtLocalFunction(const SyntaxTreeInterfacePtr &stmt) {
    const auto lf = std::dynamic_pointer_cast<SyntaxTreeLocalFunction>(stmt);
    const auto &name = lf->Name();
    FuncInfo *func = func_map_[lf.get()];
    VarDef *def = stmt_var_to_def_.at({stmt.get(), name});
    if (def->defining_func == nullptr) {
        file_level_names_.insert(name);
        const int cl = EmitClosure(func);
        Emit(Op::SETGLOBAL, cl, 0, 0, AddStringConst(name));
        return;
    }
    if (def->reg < 0) {
        def->reg = AllocLocal();
    }
    if (def->is_captured) {
        Emit(Op::NEWBOX, def->reg);
    }
    const int cl = EmitClosure(func);
    StoreLocal(def->reg, cl);
}

int InterpCodegen::CompileExp(const SyntaxTreeInterfacePtr &exp, bool preserve_multi, int dest) {
    const LineScope line(cur_line_, exp.get());
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    if (e->GetExpKind() == ExpKind::kNumber || e->GetExpKind() == ExpKind::kUnop) {
        TableKeyKind kind = TableKeyKind::kInt;
        std::string canonical;
        int64_t int_value = 0;
        double float_value = 0;
        if (ClassifyConstNumberExp(exp, kind, canonical, int_value, float_value)) {
            const int r = dest >= 0 ? dest : AllocReg();
            if (ConstNumberExpIsIntValue(kind, exp)) {
                LoadConstTo(r, interp_rt::Int(int_value));
            } else {
                LoadConstTo(r, interp_rt::Float(ConstNumberExpToDouble(kind, int_value, float_value, exp)));
            }
            return r;
        }
    }
    switch (e->GetExpKind()) {
        case ExpKind::kNil: {
            const int r = dest >= 0 ? dest : AllocReg();
            Emit(Op::LOADNIL, r);
            return r;
        }
        case ExpKind::kFalse: {
            const int r = dest >= 0 ? dest : AllocReg();
            Emit(Op::LOADBOOL, r, 0);
            return r;
        }
        case ExpKind::kTrue: {
            const int r = dest >= 0 ? dest : AllocReg();
            Emit(Op::LOADBOOL, r, 1);
            return r;
        }
        case ExpKind::kNumber: {
            const int r = dest >= 0 ? dest : AllocReg();
            if (IsInteger(e->ExpValue())) {
                LoadConstTo(r, interp_rt::Int(ToInteger(e->ExpValue())));
            } else {
                LoadConstTo(r, interp_rt::Float(ToFloat(e->ExpValue())));
            }
            return r;
        }
        case ExpKind::kString: {
            const int r = dest >= 0 ? dest : AllocReg();
            CVar v{};
            v.type_ = static_cast<int>(VarType::StringId);
            v.data_.i = StringId(e->ExpValue());
            LoadConstTo(r, v);
            return r;
        }
        case ExpKind::kPrefixExp:
            return CompilePrefixexp(e->Right(), preserve_multi, dest);
        case ExpKind::kTableConstructor:
            return CommitDest(dest, CompileTableconstructor(e->Right()));
        case ExpKind::kFunctionDef: {
            const auto func_def = std::dynamic_pointer_cast<SyntaxTreeFunctiondef>(e->Right());
            return CommitDest(dest, EmitClosure(func_map_[func_def.get()]));
        }
        case ExpKind::kBinop:
            return CompileBinop(exp, dest);
        case ExpKind::kUnop:
            return CompileUnop(exp, dest);
        default:
            ThrowError("unsupported expression kind", e);
    }
}

int InterpCodegen::CompilePrefixexp(const SyntaxTreeInterfacePtr &pe, bool preserve_multi, int dest) {
    const auto pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(pe);
    if (pe_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
        const int r = CompileVar(pe_ptr->GetValue());
        const auto var_node = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_ptr->GetValue());
        if (!preserve_multi && var_node && var_node->GetVarKind() == VarKind::kSimple && var_node->GetName().rfind("__fakelua_vararg_", 0) == 0) {
            const int o = dest >= 0 ? dest : AllocReg();
            Emit(Op::UNBOX, o, r, 0);
            return o;
        }
        return CommitDest(dest, r);
    }
    if (pe_ptr->GetPrefixKind() == PrefixExpKind::kFunctionCall) {
        return CommitDest(dest, CompileFunctioncall(pe_ptr->GetValue(), preserve_multi));
    }
    // Lua 语义：括号表达式 `(exp)` 强制把多返回值与 `...` 截断成单个标量值。
    return CompileExp(pe_ptr->GetValue(), false, dest);
}

int InterpCodegen::CompileVar(const SyntaxTreeInterfacePtr &v) {
    const auto v_ptr = std::dynamic_pointer_cast<SyntaxTreeVar>(v);
    if (v_ptr->GetVarKind() == VarKind::kSimple) {
        return ResolveSimpleName(v_ptr.get(), v_ptr->GetName(), false);
    }
    if (v_ptr->GetVarKind() == VarKind::kSquare) {
        const int t = CompilePrefixexp(v_ptr->GetPrefixexp(), false);
        const int k = CompileExp(v_ptr->GetExp(), false);
        const int r = AllocReg();
        Emit(Op::GETTABLE, r, t, k);
        return r;
    }
    // kDot
    const auto pe = v_ptr->GetPrefixexp();
    const auto name = v_ptr->GetName();
    if (pe && pe->Type() == SyntaxTreeType::PrefixExp) {
        if (const auto pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(pe); pe_ptr && pe_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
            const auto base_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_ptr->GetValue());
            if (base_var && base_var->GetVarKind() == VarKind::kSimple && !var_to_def_map_.contains(base_var.get())) {
                if (base_var->GetName() == "math") {
                    const int r = AllocReg();
                    if (name == "pi") {
                        LoadConstTo(r, interp_rt::Float(3.14159265358979323846));
                        return r;
                    }
                    if (name == "huge") {
                        LoadConstTo(r, interp_rt::Float(HUGE_VAL));
                        return r;
                    }
                    if (name == "maxinteger") {
                        LoadConstTo(r, interp_rt::Int(std::numeric_limits<int64_t>::max()));
                        return r;
                    }
                    if (name == "mininteger") {
                        LoadConstTo(r, interp_rt::Int(std::numeric_limits<int64_t>::min()));
                        return r;
                    }
                }
                if (base_var->GetName() == "string" && name == "charpattern") {
                    // Lua 5.4：[\0-\255]，匹配任意单字节。
                    static const std::string kCharPattern = [] {
                        std::string p = "[";
                        p.push_back('\0');
                        p.push_back('-');
                        p.push_back(static_cast<char>(0xFF));
                        p.push_back(']');
                        return p;
                    }();
                    const int r = AllocReg();
                    CVar s{};
                    s.type_ = static_cast<int>(VarType::StringId);
                    s.data_.i = StringId(kCharPattern);
                    LoadConstTo(r, s);
                    return r;
                }
                if (base_var->GetName() == "utf8" && name == "charpattern") {
                    // Lua 5.4 utf8.charpattern：由原始字节构成的 Lua 模式
                    // [\0-\x7F\xC2-\xF4][\x80-\xBF]*（非字面 \xHH）。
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
                    const int r = AllocReg();
                    CVar s{};
                    s.type_ = static_cast<int>(VarType::StringId);
                    s.data_.i = StringId(kUtf8Pattern);
                    LoadConstTo(r, s);
                    return r;
                }
                if (base_var->GetName() == "io" && (name == "stdin" || name == "stdout" || name == "stderr")) {
                    // Lua 5.4 中 io.stdin/stdout/stderr 是标准流文件对象而非函数，
                    // 编译为对内部取值函数 io.__std_* 的 0 参调用。
                    const int r = AllocReg();
                    Emit(Op::CALLNAME, r, 0, 1, AddStringConst("io.__std_" + name));
                    return r;
                }
            }
        }
    }
    const int t = CompilePrefixexp(pe, false);
    const int k = AllocReg();
    CVar key{};
    key.type_ = static_cast<int>(VarType::StringId);
    key.data_.i = StringId(name);
    LoadConstTo(k, key);
    const int r = AllocReg();
    Emit(Op::GETTABLE, r, t, k);
    return r;
}

void InterpCodegen::EmitCallArgs(const std::shared_ptr<SyntaxTreeArgs> &args_ptr, std::vector<int> &arg_regs, bool &last_expand) {
    last_expand = false;
    if (!args_ptr) return;
    const auto args_kind = args_ptr->GetArgsKind();
    if (args_kind == ArgsKind::kExpList) {
        const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(args_ptr->Explist());
        const auto &raw_args = explist_ptr->Exps();
        last_expand = !raw_args.empty() && LastPreservesMulti(raw_args.back());
        for (size_t i = 0; i < raw_args.size(); ++i) {
            const bool pres = last_expand && (i + 1 == raw_args.size());
            arg_regs.push_back(CompileExp(raw_args[i], pres));
        }
    } else if (args_kind == ArgsKind::kTableConstructor) {
        arg_regs.push_back(CompileTableconstructor(args_ptr->Tableconstructor()));
    } else if (args_kind == ArgsKind::kString) {
        arg_regs.push_back(CompileExp(args_ptr->String(), false));
    }
}

int InterpCodegen::CompileFunctioncall(const SyntaxTreeInterfacePtr &functioncall, bool preserve_multi, bool is_tail) {
    const auto fc = std::dynamic_pointer_cast<SyntaxTreeFunctioncall>(functioncall);
    const auto args_ptr = std::dynamic_pointer_cast<SyntaxTreeArgs>(fc->Args());
    const auto pe_pre_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(fc->prefixexp());
    const int unbox = preserve_multi ? 0 : 1;

    std::vector<int> arg_regs;
    bool last_expand = false;
    auto self_tail_c = [&](int n, bool named, const std::string &name, bool self_closure, bool local_unit_func = false, const SyntaxTreeInterface *local_def_node = nullptr) -> int {
        if (!is_tail || last_expand || !cur_func_ || cur_func_->is_vararg || !cur_func_->proto) {
            return 0;
        }
        if (n != cur_func_->proto->param_count) {
            return 0;
        }
        if (self_closure) {
            return kTailSelfExact;
        }
        if (named && cur_func_->parent == nullptr && !name.empty()) {
            if (cur_func_->node && cur_func_->node->Type() == SyntaxTreeType::LocalFunction) {
                return (local_unit_func && local_def_node == cur_func_->node) ? kTailSelfExact : 0;
            }
            if (!local_unit_func) {
                if (name == cur_func_->name || name == cur_func_->unique_c_name) {
                    return kTailSelfExact;
                }
                if (!cur_package_name_.empty() && !cur_func_->name.empty() && name == cur_package_name_ + "." + cur_func_->name) {
                    return kTailSelfExact;
                }
            }
        }
        return 0;
    };
    auto place_callname = [&](const std::string &name, const std::vector<int> &args, bool local_unit_func = false, const SyntaxTreeInterface *local_def_node = nullptr) {
        const int n = static_cast<int>(args.size());
        // 末尾是 f() / ... 这类展开时实参个数运行期才知道，检查不了。
        if (!last_expand) {
            if (const auto it = file_func_sigs_.find(name); it != file_func_sigs_.end()) {
                const auto &[expected, is_vararg] = it->second;
                if (!is_vararg && expected != n) {
                    ThrowError(std::format("wrong number of arguments to '{}': expected {}, got {}", name, expected, n), functioncall);
                }
            }
        }
        int base;
        if (n == 0) {
            base = AllocReg();
        } else {
            base = stack_top_;
            EnsureStack(base + n);
            for (int i = 0; i < n; ++i) {
                MoveTo(base + i, args[i]);
            }
            stack_top_ = base + n;
        }
        int c = is_tail ? self_tail_c(n, true, name, false, local_unit_func, local_def_node) : unbox;
        if (local_unit_func) {
            c |= kCallLocalUnit;
        }
        Emit(is_tail ? Op::TAILNAME : Op::CALLNAME, base, n, c, AddStringConst(name));
        stack_top_ = base + 1;
        return base;
    };
    auto place_call = [&](int fn, const std::vector<int> &args, bool self_closure = false) {
        const int n = static_cast<int>(args.size());
        const int base = stack_top_;
        EnsureStack(base + 1 + n);
        MoveTo(base, fn);
        for (int i = 0; i < n; ++i) {
            MoveTo(base + 1 + i, args[i]);
        }
        stack_top_ = base + 1 + n;
        const int c = is_tail ? self_tail_c(n, false, {}, self_closure) : unbox;
        Emit(is_tail ? Op::TAIL : Op::CALL, base, n, c);
        stack_top_ = base + 1;
        return base;
    };

    if (pe_pre_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
        const auto callee_var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
        if (callee_var && callee_var->GetVarKind() == VarKind::kSimple && callee_var->GetName() == "FAKELUA_SET_TABLE") {
            const auto explist_ptr = std::dynamic_pointer_cast<SyntaxTreeExplist>(args_ptr->Explist());
            const auto &raw = explist_ptr->Exps();
            const int t = CompileExp(raw[0], false);
            const int k = CompileExp(raw[1], false);
            const int val = CompileExp(raw[2], false);
            Emit(Op::SETTABLE, t, k, val);
            const int r = AllocReg();
            Emit(Op::LOADNIL, r);
            if (is_tail) {
                Emit(Op::RETURN, r, 1);
            }
            return r;
        }
    }

    int method_obj = -1;
    if (!fc->Name().empty()) {
        if (pe_pre_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
            method_obj = CompileVar(pe_pre_ptr->GetValue());
        } else {
            method_obj = CompilePrefixexp(fc->prefixexp(), false);
        }
    }

    EmitCallArgs(args_ptr, arg_regs, last_expand);

    if (!fc->Name().empty()) {
        std::vector<int> final_args;
        final_args.push_back(method_obj);
        for (int a: arg_regs) final_args.push_back(a);
        if (StringLibraryMethods().contains(fc->Name())) {
            const int n = static_cast<int>(final_args.size());
            const int base = stack_top_;
            EnsureStack(base + n);
            for (int i = 0; i < n; ++i) {
                MoveTo(base + i, final_args[i]);
            }
            stack_top_ = base + n;
            const int k = AddStringConst(fc->Name());
            (void) AddStringConst("string." + fc->Name());
            Emit(Op::STRMETHOD, base, n, is_tail ? kStrMethodTail : unbox, k);
            stack_top_ = base + 1;
            return base;
        }
        const int k = AllocReg();
        CVar key{};
        key.type_ = static_cast<int>(VarType::StringId);
        key.data_.i = StringId(fc->Name());
        LoadConstTo(k, key);
        const int method = AllocReg();
        Emit(Op::GETTABLE, method, method_obj, k);
        return place_call(method, final_args);
    }

    std::string func_name;
    const SyntaxTreeVar *var_ptr = nullptr;
    const SyntaxTreeInterface *local_def_node = nullptr;
    bool is_local_callee = false;
    bool file_level_func = false;
    if (pe_pre_ptr->GetPrefixKind() == PrefixExpKind::kVar) {
        auto var = std::dynamic_pointer_cast<SyntaxTreeVar>(pe_pre_ptr->GetValue());
        if (var && var->GetVarKind() == VarKind::kSimple) {
            func_name = var->GetName();
            var_ptr = var.get();
            if (const auto it = var_to_def_map_.find(var_ptr); it != var_to_def_map_.end()) {
                is_local_callee = true;
                local_def_node = it->second->def_node;
                // 只有文件级 local function 才能走 CALLNAME：local_funcs 只登记
                // 文件级 local function。文件级 local 变量（如 local gv = f）即使 defining_func
                // 为 nullptr 也必须按闭包调用（与 C 后端一致）。
                file_level_func = it->second->defining_func == nullptr && it->second->def_node != nullptr && it->second->def_node->Type() == SyntaxTreeType::LocalFunction;
            } else if (!cur_package_name_.empty() && pkg_func_names_.contains(func_name)) {
                // 本 package 内导出的同名函数走包限定名，既与其他 package 的同名函数隔离，又保留本包热更新语义。
                func_name = cur_package_name_ + "." + func_name;
            }
        } else if (var && var->GetVarKind() == VarKind::kDot) {
            const auto base_pe = var->GetPrefixexp();
            if (base_pe && base_pe->Type() == SyntaxTreeType::PrefixExp) {
                const auto base_pe_ptr = std::dynamic_pointer_cast<SyntaxTreePrefixexp>(base_pe);
                if (base_pe_ptr && base_pe_ptr->GetPrefixKind() == PrefixExpKind::kVar && base_pe_ptr->GetValue()) {
                    const auto base_var = std::dynamic_pointer_cast<SyntaxTreeVar>(base_pe_ptr->GetValue());
                    if (base_var && base_var->GetVarKind() == VarKind::kSimple && !var_to_def_map_.contains(base_var.get())) {
                        func_name = base_var->GetName() + "." + var->GetName();
                    }
                }
            }
        }
    }

    // 形参、局部变量、嵌套 local function 即使与文件级函数同名，也必须调用这个绑定。
    // 前向引用后面才声明的文件级 local function 时，名字尚未绑到定义，
    // 但仍应走本单元 local_funcs，不能退化成跨文件的全局按名查找。
    if (!is_local_callee && !func_name.empty() && unit_ != nullptr && unit_->local_funcs.contains(func_name)) {
        file_level_func = true;
    }
    if (!func_name.empty() && (!is_local_callee || file_level_func)) {
        return place_callname(func_name, arg_regs, file_level_func, local_def_node);
    }

    int fn;
    if (var_ptr) {
        fn = CompileVar(pe_pre_ptr->GetValue());
    } else {
        fn = CompilePrefixexp(fc->prefixexp(), false);
    }
    bool self_closure = false;
    if (is_tail && is_local_callee && var_ptr && cur_func_ && cur_func_->node) {
        if (const auto it = var_to_def_map_.find(var_ptr); it != var_to_def_map_.end() && it->second->def_node == cur_func_->node && !IsLocalVarAssigned(it->second)) {
            self_closure = true;
        }
    }
    return place_call(fn, arg_regs, self_closure);
}

int InterpCodegen::CompileTableconstructor(const SyntaxTreeInterfacePtr &tc) {
    const auto tc_ptr = std::dynamic_pointer_cast<SyntaxTreeTableconstructor>(tc);
    const int tbl = AllocReg();
    Emit(Op::NEWTABLE, tbl);
    if (const auto fieldlist = tc_ptr->Fieldlist()) {
        const auto fieldlist_ptr = std::dynamic_pointer_cast<SyntaxTreeFieldlist>(fieldlist);
        std::shared_ptr<SyntaxTreeField> last_array_field;
        for (const auto &field: fieldlist_ptr->Fields()) {
            const auto field_ptr = std::dynamic_pointer_cast<SyntaxTreeField>(field);
            if (field_ptr->GetFieldKind() == FieldKind::kArray && !field_ptr->Key()) {
                last_array_field = field_ptr;
            }
        }
        int array_idx = 1;
        for (const auto &field: fieldlist_ptr->Fields()) {
            const auto field_ptr = std::dynamic_pointer_cast<SyntaxTreeField>(field);
            const bool is_expand = (field_ptr == last_array_field) && LastPreservesMulti(field_ptr->Value());
            const int saved = stack_top_;
            const int val = CompileExp(field_ptr->Value(), is_expand);
            if (field_ptr->GetFieldKind() == FieldKind::kObject) {
                const int k = AllocReg();
                CVar key{};
                key.type_ = static_cast<int>(VarType::StringId);
                key.data_.i = StringId(field_ptr->Name());
                LoadConstTo(k, key);
                Emit(Op::SETTABLE, tbl, k, val);
            } else if (const auto key = field_ptr->Key()) {
                const int k = CompileExp(key, false);
                Emit(Op::SETTABLE, tbl, k, val);
            } else if (is_expand) {
                Emit(Op::SETLIST, tbl, 0, val, array_idx);
            } else {
                const int k = AllocReg();
                LoadConstTo(k, interp_rt::Int(array_idx));
                Emit(Op::SETTABLE, tbl, k, val);
                ++array_idx;
            }
            FreeTo(saved);
        }
    }
    return tbl;
}

int InterpCodegen::CompileBinop(const SyntaxTreeInterfacePtr &exp, int dest) {
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    const auto op_ptr = std::dynamic_pointer_cast<SyntaxTreeBinop>(e->Op());
    const auto op_kind = op_ptr->GetOpKind();
    if (op_kind == BinOpKind::kAnd || op_kind == BinOpKind::kOr) {
        const int result = dest >= 0 ? dest : AllocReg();
        const int left = CompileExp(e->Left(), false);
        const int jmp = Emit(Op::TESTJMP, left, op_kind == BinOpKind::kAnd ? 0 : 1);
        const int right = CompileExp(e->Right(), false);
        MoveTo(result, right);
        const int jmp_end = Emit(Op::JMP);
        PatchSbx(jmp, CodeSize());
        MoveTo(result, left);
        PatchSbx(jmp_end, CodeSize());
        return result;
    }
    const int left = CompileExp(e->Left(), false);
    const int right = CompileExp(e->Right(), false);
    const int r = dest >= 0 ? dest : AllocReg();
    switch (op_kind) {
        case BinOpKind::kPlus:
            Emit(Op::ADD, r, left, right);
            break;
        case BinOpKind::kMinus:
            Emit(Op::SUB, r, left, right);
            break;
        case BinOpKind::kStar:
            Emit(Op::MUL, r, left, right);
            break;
        case BinOpKind::kSlash:
            Emit(Op::DIV, r, left, right);
            break;
        case BinOpKind::kDoubleSlash:
            Emit(Op::IDIV, r, left, right);
            break;
        case BinOpKind::kPow:
            Emit(Op::POW, r, left, right);
            break;
        case BinOpKind::kMod:
            Emit(Op::MOD, r, left, right);
            break;
        case BinOpKind::kBitAnd:
            Emit(Op::BAND, r, left, right);
            break;
        case BinOpKind::kXor:
            Emit(Op::BXOR, r, left, right);
            break;
        case BinOpKind::kBitOr:
            Emit(Op::BOR, r, left, right);
            break;
        case BinOpKind::kLeftShift:
            Emit(Op::SHL, r, left, right);
            break;
        case BinOpKind::kRightShift:
            Emit(Op::SHR, r, left, right);
            break;
        case BinOpKind::kConcat:
            Emit(Op::CONCAT, r, left, right);
            break;
        case BinOpKind::kLess:
            Emit(Op::LT, r, left, right);
            break;
        case BinOpKind::kLessEqual:
            Emit(Op::LE, r, left, right);
            break;
        case BinOpKind::kMore:
            Emit(Op::LT, r, right, left);
            break;
        case BinOpKind::kMoreEqual:
            Emit(Op::LE, r, right, left);
            break;
        case BinOpKind::kEqual:
            Emit(Op::EQ, r, left, right);
            break;
        case BinOpKind::kNotEqual:
            Emit(Op::EQ, r, left, right);
            Emit(Op::NOT, r, r);
            break;
        default:
            ThrowError("binary operator not supported", e->Op());
    }
    return r;
}

int InterpCodegen::CompileUnop(const SyntaxTreeInterfacePtr &exp, int dest) {
    const auto e = std::dynamic_pointer_cast<SyntaxTreeExp>(exp);
    const auto op_ptr = std::dynamic_pointer_cast<SyntaxTreeUnop>(e->Op());
    const int operand = CompileExp(e->Right(), false);
    const int r = dest >= 0 ? dest : AllocReg();
    switch (op_ptr->GetOpKind()) {
        case UnOpKind::kNot:
            Emit(Op::NOT, r, operand);
            break;
        case UnOpKind::kMinus:
            Emit(Op::UNM, r, operand);
            break;
        case UnOpKind::kBitNot:
            Emit(Op::BNOT, r, operand);
            break;
        case UnOpKind::kNumberSign:
            Emit(Op::LEN, r, operand);
            break;
        default:
            ThrowError("unary operator not supported", e->Op());
    }
    return r;
}

void InterpCodegen::Build(const ParseResult &pr, const AnalysisResult &ar) {
    Walk(pr, ar);
}

void InterpCodegen::Walk(const ParseResult &pr, const AnalysisResult &ar) {
    file_name_ = pr.file_name;
    ar_ = &ar;

    cur_package_name_.clear();
    pkg_func_names_.clear();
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

    std::vector<Scope> scopes;
    std::vector<FuncInfo *> func_stack;
    ResolveScopes(pr.chunk, scopes, func_stack, nullptr);

    // 先登记所有文件级函数的签名：调用点可能在函数定义之前，等 CompileFunction 再登记就漏了。
    for (const auto &func: all_funcs_) {
        if (func->parent != nullptr) continue;
        const std::pair<int, bool> sig(static_cast<int>(func->params.size()), func->is_vararg);
        if (!func->name.empty()) file_func_sigs_[func->name] = sig;
        if (!func->unique_c_name.empty()) file_func_sigs_[func->unique_c_name] = sig;
        if (!cur_package_name_.empty() && func->node && func->node->Type() == SyntaxTreeType::Function && func->unique_c_name != kInitFunctionName && !func->name.empty()) {
            pkg_func_names_.insert(func->name);
            file_func_sigs_[cur_package_name_ + "." + func->name] = sig;
        }
    }

    if (!check_only_) {
        unit_hold_ = std::make_shared<InterpUnit>();
        unit_hold_->state = s_;
        unit_hold_->file_name = pr.file_name;
        unit_ = unit_hold_.get();

        // 预先创建所有文件级函数原型并登记到 local_funcs / named_protos_，支持文件级函数前向值引用。
        for (const auto &func: all_funcs_) {
            if (func->parent != nullptr) continue;
            auto proto = std::make_unique<FuncProto>();
            proto->unit = unit_;
            proto->name = LuaCallFrameName(func->name, true, cur_package_name_);
            proto->param_count = static_cast<int>(func->params.size());
            proto->is_vararg = func->is_vararg;
            proto->max_stack = proto->param_count;
            func->proto = proto.get();
            unit_->protos.push_back(std::move(proto));

            const bool is_local_fn = func->node && func->node->Type() == SyntaxTreeType::LocalFunction;
            if (is_local_fn) {
                if (!func->name.empty()) {
                    unit_->local_funcs[func->name] = func->proto;
                }
            } else if (!func->unique_c_name.empty()) {
                named_protos_[func->unique_c_name] = func->proto;
                if (!func->name.empty() && func->name != func->unique_c_name) {
                    named_protos_[func->name] = func->proto;
                }
            }
        }
    }

    if (pr.chunk && pr.chunk->Type() == SyntaxTreeType::Block) {
        const auto blk = std::dynamic_pointer_cast<SyntaxTreeBlock>(pr.chunk);
        for (const auto &stmt: blk->Stmts()) {
            if (stmt->Type() != SyntaxTreeType::LocalVar) continue;
            const auto lv = std::dynamic_pointer_cast<SyntaxTreeLocalVar>(stmt);
            const auto nl = std::dynamic_pointer_cast<SyntaxTreeNamelist>(lv->Namelist());
            if (!nl) continue;
            static const std::vector<SyntaxTreeInterfacePtr> empty_exps;
            const auto explist = lv->Explist();
            const auto &exps = explist ? std::dynamic_pointer_cast<SyntaxTreeExplist>(explist)->Exps() : empty_exps;
            for (size_t i = 0; i < nl->Names().size(); ++i) {
                const auto &name = nl->Names()[i];
                file_level_names_.insert(name);
                if (!check_only_) {
                    const bool placeholder = i < exps.size() && exps[i] && exps[i]->IsMovedInitPlaceholder();
                    // 重复的文件级 `_` 若先被占位 nil 覆盖，随后 init 里读取上一个 `_` 会变成非数值。
                    if (placeholder && name == "_" && unit_->globals.contains(name)) {
                        continue;
                    }
                    unit_->globals[name] = (i < exps.size()) ? LiteralFromExp(exps[i]) : interp_rt::Nil();
                }
            }
        }
    }

    for (const auto &func: all_funcs_) {
        if (func->parent == nullptr) {
            CompileFunction(func.get());
        }
    }
}

void InterpCodegen::RegisterAndInit() {
    if (!unit_hold_ || !unit_) {
        ThrowFakeluaException("interpreter: RegisterAndInit called before Build");
    }

    const auto handle = std::static_pointer_cast<JITHandle>(unit_hold_);
    s_->RetainJitHandle(handle);

    for (const auto &func: all_funcs_) {
        if (func->parent != nullptr || !func->proto) continue;
        const std::string &c_name = func->unique_c_name;
        const std::string &lua_name = (!func->name.empty()) ? func->name : c_name;
        void *addr = TagInterpProto(func->proto);
        const bool chunk_local_fn = func->node != nullptr && func->node->Type() == SyntaxTreeType::LocalFunction && !func->name.empty();
        const std::string reg_name = chunk_local_fn ? std::string(kChunkLocalFunctionPrefix) + lua_name : lua_name;
        s_->GetVM().RegisterFunction(VmFunction(reg_name, func->proto->param_count, JIT_INTERP, addr, handle, func->is_vararg));
        if (!cur_package_name_.empty() && c_name != kInitFunctionName && !func->name.empty()) {
            const std::string pkg = cur_package_name_ + "." + func->name;
            const std::string reg_pkg = chunk_local_fn ? std::string(kChunkLocalFunctionPrefix) + pkg : pkg;
            s_->GetVM().RegisterFunction(VmFunction(reg_pkg, func->proto->param_count, JIT_INTERP, addr, handle, func->is_vararg));
        }
        if (c_name == kInitFunctionName) {
            unit_->init_proto = func->proto;
        }
    }

    auto sync_vm_version = [&]() {
        const uint64_t vm_ver = *s_->GetVM().VersionPtr();
        unit_->vm_version = vm_ver;
        for (auto &p: unit_->protos) {
            p->self_tail_vm_version = vm_ver;
        }
    };
    sync_vm_version();

    if (unit_->init_proto) {
        // ConstAllocScope：init 期间 NewTable 创建即带 CONST_FLAG（与 JIT SET_TABLE 对齐）。
        State::ConstAllocScope const_alloc(s_);
        InterpreterExecute(s_, unit_->init_proto, nullptr, 0, nullptr);
        sync_vm_version();
    }
}

void InterpCodegen::Generate(const ParseResult &pr, const AnalysisResult &ar, const CompileConfig &cfg) {
    if (!cfg.disable_jit[JIT_INTERP]) {
        Build(pr, ar);
        RegisterAndInit();
    }
}

}// namespace fakelua
