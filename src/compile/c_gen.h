#pragma once

#include "compile/compile_common.h"
#include "fakelua.h"
#include <array>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fakelua {

class State;

// CGen —— 编译单元级别的 C 代码编排与函数体/表达式代码生成器。
class CGen {
public:
    explicit CGen(State *s);

    // 核心代码生成入口
    GenResult Generate(const ParseResult &pr, const InferResult &ir, const AnalysisResult &ar, const CompileConfig &cfg);

private:
    // 当前写入的输出 section
    enum class Section { Includes, StringDecls, Headers, Globals, Decls, Impls, Bindings, Body, Count };

    // RAII guard：临时切换 section，析构时自动恢复，天然异常安全
    struct SectionGuard {
        CGen &gen;
        Section prev;

        SectionGuard(CGen &g, Section s) : gen(g), prev(g.cur_section_) {
            gen.cur_section_ = s;
        }

        ~SectionGuard() {
            gen.cur_section_ = prev;
        }
    };

    // RAII 快照：在试探性编译（TryCompileNative* / TryCompileSpec*）失败或抛 SpecMiss 时，
    // 完整回滚当前输出段、函数头临时声明、缩进层级与临时计数器，防止半截语句泄漏。
    struct CodegenSnapshot {
        CGen &gen;
        Section sec;
        std::string out_str;
        std::string temp_decls_str;
        int cur_tab;
        int tmp_counter;
        bool committed = false;

        explicit CodegenSnapshot(CGen &g)
            : gen(g), sec(g.cur_section_), out_str(g.sections_[static_cast<size_t>(g.cur_section_)].str()), temp_decls_str(g.func_temp_decls_.str()), cur_tab(g.cur_tab_),
              tmp_counter(g.tmp_var_counter_) {
        }

        void Commit() {
            committed = true;
        }

        void Restore() {
            auto &ss = gen.sections_[static_cast<size_t>(sec)];
            ss.str(out_str);
            ss.clear();
            ss.seekp(0, std::ios::end);
            gen.func_temp_decls_.str(temp_decls_str);
            gen.func_temp_decls_.clear();
            gen.func_temp_decls_.seekp(0, std::ios::end);
            gen.cur_tab_ = cur_tab;
            gen.tmp_var_counter_ = tmp_counter;
        }

        ~CodegenSnapshot() {
            if (!committed) {
                Restore();
            }
        }
    };
    // 核心构建主流程：根据 AST 和编译配置构建出最终的 C 语言源码字符串
    GenResult Build(const ParseResult &pr, const CompileConfig &cfg);
    // 为一个 spec 类型发射 typedef + 特化 get/set 函数到 Headers section。
    // 前置到 GenerateHeader 调用，读取 ir.spec_type_metadata（TypeInferencer 预计算）。
    void EmitSpecTypeBoilerplate(const std::string &spec_type, const struct SpecTypeMetadata &meta);
    // 生成文件头部样板代码（包含的头文件、基本类型定义等）
    void GenerateHeader();
    // 生成全局静态常量和全局变量相关的初始化代码
    void GenerateGlobal(const SyntaxTreeInterfacePtr &chunk);
    // 扫描 AST 并生成所有函数的原型前置声明
    void GenerateDecls(const SyntaxTreeInterfacePtr &chunk, GenResult &gr);
    // 生成所有函数具体的 C 语言代码实现
    void GenerateImpl(const SyntaxTreeInterfacePtr &chunk, GenResult &gr);
    // 加载时一次性绑定 State、堆槽及字符串驻留 ID。
    void GenerateBindings();
    // AOT 模式时输出函数清单（__fakelua_aot_manifest），供独立可执行文件的胶水代码注册函数。
    void GenerateAotManifest(const GenResult &gr);

    // 根据 AST 节点生成符合规范的 C 函数名称
    std::string CompileFuncName(const SyntaxTreeInterfacePtr &ptr);
    // 编译参数列表节点，返回 C 语言格式的参数类型和名称字符串列表
    std::vector<std::string> CompileParList(const SyntaxTreeInterfacePtr &parlist);
    // 编译具体的函数体并将其 C 代码输出至给定的流中
    void CompileFuncBody(const std::string &func_name, const SyntaxTreeInterfacePtr &func_block, int spec_bitmask, std::ostream &out);
    // 为特定函数生成分发入口（用于处理动态调用到特化强类型调用的转发）
    // c_name 是 C 符号（unique_c_name），lua_name 用于查 specialization_return_types。
    // dyn_name 是动态去优化变体的 C 符号：数学参数非数值时分派到它而非抛错。
    void GenerateEntryDispatcher(const std::string &c_name, const std::string &lua_name, const std::vector<std::string> &func_params, const std::vector<int> &math_param_indices,
                                 const std::string &dyn_name);
    // 辅助工具：判断一个基本块（Block）的结尾是否显式包含 return 语句
    [[nodiscard]] static bool BlockEndsWithReturn(const SyntaxTreeInterfacePtr &block);
    // 获取特定特化签名下函数的返回类型
    [[nodiscard]] InferredType GetSpecReturnType(const std::string &func_name, int bitmask) const;

    // table 特化辅助：从 prefixexp 获取变量的 spec 类型名（空字符串表示无特化）
    [[nodiscard]] std::string GetSpecTypeForVar(const SyntaxTreeInterfacePtr &pe) const;
    // table 特化辅助：检查 key 是否为已知 spec 字段
    [[nodiscard]] bool IsSpecField(const std::string &spec_type, const std::string &key, TableKeyKind kind) const;
    // table 特化辅助：组合检查 spec_type 非空 + IsSpecField 命中
    [[nodiscard]] bool TryMatchSpecKey(const std::string &spec_type, const std::string &key_repr, TableKeyKind kind) const;
    [[nodiscard]] std::string GetSpecFieldCName(const std::string &spec_type, const std::string &key, TableKeyKind kind) const;
    [[nodiscard]] int GetSpecFieldIndex(const std::string &spec_type, const std::string &key, TableKeyKind kind) const;
    [[nodiscard]] InferredType GetSpecFieldType(const std::string &spec_type, const std::string &key, TableKeyKind kind) const;
    // table 特化辅助：生成字段描述符（用于 map key）
    [[nodiscard]] static std::string GetKeyDescriptor(const std::string &key, TableKeyKind kind);
    // 非表值的 colon 方法调用转发（s:match() ≡ string.match(s, ...)）。
    // 返回空串表示不匹配，调用方回退到 FlGetTableStrId。
    [[nodiscard]] static std::string TryBuildLibraryMethodCall(const std::string &method_name, const std::vector<std::string> &args);
    // ==========================================
    // 第二部分：语句编译
    // ==========================================
    // 递归编译整个语句块
    void CompileStmtBlock(const SyntaxTreeInterfacePtr &block);
    // 编译单条语句（分发到各类型语句的专有编译函数）
    void CompileStmt(const SyntaxTreeInterfacePtr &stmt);
    // 编译 return 语句
    void CompileStmtReturn(const SyntaxTreeInterfacePtr &stmt);
    // 编译 local 局部变量声明语句（例如 local a = 1）
    void CompileStmtLocalVar(const SyntaxTreeInterfacePtr &stmt);
    // 编译赋值语句（例如 a = 1）
    void CompileStmtAssign(const SyntaxTreeInterfacePtr &stmt);
    // 编译 while 循环语句
    void CompileStmtWhile(const SyntaxTreeInterfacePtr &stmt);
    // 编译 repeat-until 循环语句
    void CompileStmtRepeat(const SyntaxTreeInterfacePtr &stmt);
    // 编译 if-elseif-else 条件控制语句
    void CompileStmtIf(const SyntaxTreeInterfacePtr &stmt);
    // 编译 break 退出循环语句
    void CompileStmtBreak(const SyntaxTreeInterfacePtr &stmt);
    // 编译 continue 跳过当前迭代语句
    void CompileStmtContinue(const SyntaxTreeInterfacePtr &stmt);
    // 编译 for 数值循环语句（根据控制变量的类型分发至特化循环编译）
    void CompileStmtForLoop(const SyntaxTreeInterfacePtr &stmt);
    // 编译控制变量特化为数值的高效原生 for 循环
    void CompileTypedNumericForLoop(const std::shared_ptr<SyntaxTreeForLoop> &for_stmt, InferredType loop_type);
    // 编译变量类型可能动态变化的通用 for 循环
    void CompileDynamicForLoop(const std::shared_ptr<SyntaxTreeForLoop> &for_stmt);
    // 编译泛型 for-in 遍历循环（如 ipairs/pairs 循环）
    void CompileStmtForIn(const SyntaxTreeInterfacePtr &stmt);

    // for-in pairs/ipairs 快速路径识别结果
    enum class PairsIpairsKind { kNone, kPairs, kIpairs };

    // 若 explist 是 pairs(tbl) 或 ipairs(tbl) 的单调用，返回对应 kind 并通过
    // out_tbl_arg 输出 tbl 表达式节点；否则返回 kNone，out_tbl_arg 不写入。
    [[nodiscard]] PairsIpairsKind TryMatchPairsIpairs(const std::shared_ptr<SyntaxTreeExplist> &explist_ptr, const std::vector<std::string> &names, SyntaxTreeInterfacePtr &out_tbl_arg);

    void CompileStmtGoto(const SyntaxTreeInterfacePtr &stmt);
    void CompileStmtLabel(const SyntaxTreeInterfacePtr &stmt);

    // 编译条件布尔表达式（用于处理逻辑运算的短路特性与分支预测优化）
    std::string CompileCondBoolExpr(const SyntaxTreeInterfacePtr &exp, const std::string &tmp_prefix);

    // ==========================================
    // 第三部分：表达式编译
    // ==========================================
    // 核心表达式编译器入口，返回计算该表达式的 C 语言表达式源码
    [[nodiscard]] std::string CompileExp(const SyntaxTreeInterfacePtr &exp, bool preserve_multi = false);
    // 编译前缀表达式（如 `(exp)`、变量、表索引、或函数调用等）
    std::string CompilePrefixexp(const SyntaxTreeInterfacePtr &pe, bool preserve_multi = false);
    // 编译变量访问（包括局部变量、全局变量以及表属性字段的读取）
    std::string CompileVar(const SyntaxTreeInterfacePtr &v);
    // 编译普通的函数调用表达式并获取其返回值
    std::string CompileFunctioncall(const SyntaxTreeInterfacePtr &functioncall);
    // 编译表构造函数（即形如 `{ a = 1, b = 2 }` 的表创建字面量）

    // CompileFunctioncall 的七个子辅助函数
    std::string TryCompileBuiltinMathCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr);
    std::string TryCompileBuiltinTableCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr);
    std::string TryCompileBuiltinStringCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr);
    std::string TryCompileBuiltinLogCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr);
    std::string TryCompileBuiltinBasicCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr);
    std::string TryCompileSpecDirectCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr);
    std::string TryCompileSetTableCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreeArgs> &args_ptr, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr);
    void CompileCallArgs(const std::shared_ptr<SyntaxTreeArgs> &args_ptr, ArgsKind args_kind, std::vector<std::string> &compiled_args, bool &has_expansion, std::string &expansion_tmp,
                         int &expansion_start_idx);
    void ResolveCalleeName(const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr, std::string &func_name, const SyntaxTreeVar *&var_ptr);
    std::string BuildLocalFunctionCall(const std::string &func_name, const std::vector<std::string> &compiled_args, bool has_expansion, const std::string &expansion_tmp, int expansion_start_idx);
    std::string BuildMethodCall(const std::shared_ptr<SyntaxTreeFunctioncall> &fc, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr, const std::string &obj_tmp,
                                const std::vector<std::string> &compiled_args, bool has_expansion, const std::string &expansion_tmp);
    std::string BuildDynamicCall(const std::string &func_name, SyntaxTreeInterfacePtr pe_pre, const std::shared_ptr<SyntaxTreePrefixexp> &pe_pre_ptr, const std::shared_ptr<SyntaxTreeVar> &var,
                                 const std::vector<std::string> &compiled_args, bool has_expansion, const std::string &expansion_tmp, bool is_local_callee);
    // EmitSpecAccessorBody：按 key kind 发射 get/set 的 if-else/switch 条件逻辑
    void EmitSpecAccessorBody(const SpecTypeMetadata &meta, bool is_get);
    std::string CompileTableconstructor(const SyntaxTreeInterfacePtr &tc);
    // 编译二元运算符表达式（如 `a + b`、`a == b` 等）
    std::string CompileBinop(const SyntaxTreeInterfacePtr &exp, const SyntaxTreeInterfacePtr &op);
    // 编译一元操作符表达式（如 `-a`、`#a`、`~a` 等）
    std::string CompileUnop(const SyntaxTreeInterfacePtr &exp, const SyntaxTreeInterfacePtr &op);

    // ==========================================
    // 第四部分：类型推断与原生优化辅助
    // ==========================================
    // 编译并优化可能为数值的表达式，最大程度使用强类型运算
    std::string CompileNumericExp(const SyntaxTreeInterfacePtr &exp);
    // 尝试将指定表达式编译为高效的 C 原生运算符直接计算（如直接输出 `a + b`，规避动态重载）
    std::string TryCompileNativeExpr(const SyntaxTreeInterfacePtr &exp);
    // 尝试将表达式直接编译为原生的布尔值比较/运算。
    // require_pure=true 用于 while 循环条件：两侧操作数必须能编译为不输出任何语句的
    // 纯 C 表达式。#t、函数调用、整数整除/取模等会被 CompileNumericExp 编译成
    // 「语句 + 临时变量」，而这些语句落在生成的 while 之外、只求值一次，导致条件
    // 读取陈旧值（违反 Lua 每轮重新求值条件的语义）；此时返回空，由调用方回退到
    // while(1){ 重新 CompileExp 条件 } 的通用路径。
    std::string TryCompileNativeBoolExpr(const SyntaxTreeInterfacePtr &exp, bool require_pure = false);
    // 判定表达式能否被 CompileNumericExp 编译为不输出语句、可直接嵌入循环条件的纯 C
    // 表达式（每轮读取 C 变量/字面量即重新求值）。判定口径必须与 CompileNumericExp、
    // CompileRawNativeArithBinop、CompileRawNativeUnop 的语句发射点严格一致。
    [[nodiscard]] bool IsPureNativeNumericExp(const SyntaxTreeInterfacePtr &exp) const;
    // 纯 AST 查询：判断布尔条件能否编译为无副作用、不抛错的纯原生比较/取反表达式（不向 Out() 写任何内容）。
    [[nodiscard]] bool IsPureNativeBoolExp(const SyntaxTreeInterfacePtr &exp) const;
    // 尝试对强类型数学特化库调用（如 math.sin, math.cos）进行原生直接映射优化
    std::string TryCompileNativeSpecCallExpr(const SyntaxTreeInterfacePtr &functioncall_node);

    // 生成原生二元算术运算的代码（result_type 来自 TypeInferencer 快照）
    std::string CompileNativeArithBinop(const SyntaxTreeInterfacePtr &left, const SyntaxTreeInterfacePtr &right, BinOpKind op_kind, InferredType result_type);
    // 生成底层未包装的原生算术/位运算表达式源码
    std::string CompileRawNativeArithBinop(const SyntaxTreeInterfacePtr &left, const SyntaxTreeInterfacePtr &right, BinOpKind op_kind, InferredType result_type);
    // 生成底层未包装的原生一元运算表达式源码
    std::string CompileRawNativeUnop(const SyntaxTreeInterfacePtr &right, UnOpKind op_kind, InferredType result_type);
    // 生成原生二元比较运算的代码
    std::string CompileNativeCmpBinop(const SyntaxTreeInterfacePtr &left, const SyntaxTreeInterfacePtr &right, BinOpKind op_kind);
    // 生成原生一元运算的代码（result_type 来自 TypeInferencer 快照）
    std::string CompileNativeUnop(const SyntaxTreeInterfacePtr &right, UnOpKind op_kind, InferredType result_type);

    // 获取表达式的推断类型：优先使用 TypeInferencer 预计算的快照，
    // 对简单变量额外查询 CGen 本地作用域（特化参数与 CGen 声明的局部变量）。
    [[nodiscard]] InferredType GetType(const SyntaxTreeInterfacePtr &exp) const;
    // 尝试推断数学特化库调用的参数掩码（bitmask）
    [[nodiscard]] bool TryInferMathCallBitmask(const std::string &callee_name, const std::vector<SyntaxTreeInterfacePtr> &raw_args, int &bitmask) const;
    // 尝试推断数学库特化调用的参数掩码与特化返回类型
    [[nodiscard]] bool TryInferMathCallSpec(const std::string &callee_name, const std::vector<SyntaxTreeInterfacePtr> &raw_args, int &bitmask, InferredType &spec_ret) const;
    // 根据 AST 节点指针在当前快照中查找推断出的类型
    [[nodiscard]] InferredType LookupNodeType(SyntaxTreeInterface *node) const;

    // 检查变量是否为已知强类型的原生变量
    [[nodiscard]] bool IsTypedNativeVar(const std::string &name, const SyntaxTreeInterface *var_node) const {
        if (const auto it = var_to_def_map_.find(var_node); it != var_to_def_map_.end()) {
            const VarDef *def = it->second;
            if (def->is_captured) {
                return false;
            }
            if (def->defining_func == cur_func_info_ && def->def_node && def->def_node->Type() == SyntaxTreeType::ParList) {
                if (cur_spec_ctx_) {
                    if (const auto pit = cur_spec_ctx_->param_types.find(name); pit != cur_spec_ctx_->param_types.end()) {
                        return pit->second == T_INT || pit->second == T_FLOAT;
                    }
                }
                return false;
            }
        } else if (cur_spec_ctx_) {
            if (const auto pit = cur_spec_ctx_->param_types.find(name); pit != cur_spec_ctx_->param_types.end()) {
                return pit->second == T_INT || pit->second == T_FLOAT;
            }
        }
        if (const auto it = ir().var_define_nodes.find(var_node); it != ir().var_define_nodes.end()) {
            const auto def_type = LookupNodeType(const_cast<SyntaxTreeInterface *>(it->second));
            return def_type == T_INT || def_type == T_FLOAT;
        }
        return false;
    }

    // 获取原生强类型变量在作用域中的推断类型
    [[nodiscard]] InferredType GetNativeVarType(const std::string &name, const SyntaxTreeInterface *var_node) const {
        if (repeated_file_underscore_ && name == "_") {
            const auto dit = var_to_def_map_.find(var_node);
            if (dit == var_to_def_map_.end() || dit->second == nullptr || dit->second->defining_func == nullptr) {
                return T_DYNAMIC;
            }
        }
        if (const auto it = var_to_def_map_.find(var_node); it != var_to_def_map_.end()) {
            const VarDef *def = it->second;
            if (def->is_captured) {
                return T_DYNAMIC;
            }
            if (def->defining_func == cur_func_info_ && def->def_node && def->def_node->Type() == SyntaxTreeType::ParList) {
                if (cur_spec_ctx_) {
                    if (const auto pit = cur_spec_ctx_->param_types.find(name); pit != cur_spec_ctx_->param_types.end()) {
                        return pit->second;
                    }
                }
                return T_DYNAMIC;
            }
        } else if (cur_spec_ctx_) {
            if (const auto pit = cur_spec_ctx_->param_types.find(name); pit != cur_spec_ctx_->param_types.end()) {
                return pit->second;
            }
        }
        if (const auto it = ir().var_define_nodes.find(var_node); it != ir().var_define_nodes.end()) {
            return LookupNodeType(const_cast<SyntaxTreeInterface *>(it->second));
        }
        return T_DYNAMIC;
    }

    // 快捷访问推断器全局上下文结果
    [[nodiscard]] const InferResult &ir() const {
        return ir_->get();
    }

    // ==========================================
    // 第五部分：杂项辅助
    // ==========================================
    // 代码生成阶段抛出带有上下文树节点的异常错误
    [[noreturn]] void ThrowError(const std::string &msg, const SyntaxTreeInterfacePtr &ptr);
    // 试探性原生数值编译失败的静默信号（不打 ERROR 日志），供回退路径捕获
    [[noreturn]] void ThrowSpecMiss(const std::string &msg, const SyntaxTreeInterfacePtr &ptr);
    // 根据当前缩进深度生成 C 代码缩进空白字符
    [[nodiscard]] std::string GenTab() const;

    // 把生成的代码锚定回 Lua 源码位置：#line 让编译告警指向 Lua 文件与行，
    // FL_LOC_SET 写的状态位置槽则是运行期报错读的那一行。
    void EmitLuaLine(const SyntaxTreeInterface *node, bool emit_loc_set = true);
    // 先把返回值算进临时变量再弹 Lua 帧，避免 return 表达式里的调用在帧已经弹出后抛错。
    void EmitFramedReturn(const std::string &expr, const std::string &ctype);
    // 判定语句执行期是否可能抛出运行时错误（不可能抛错的纯原生赋值/声明/跳转可省去 FL_LOC_SET）
    [[nodiscard]] bool StmtCanThrow(const SyntaxTreeInterfacePtr &stmt);

    // 返回当前 active 代码段（section）的输出流引用
    std::ostream &Out() {
        return sections_[static_cast<size_t>(cur_section_)];
    }

    // 获取特定代码段（section）已输出的代码字符串内容
    [[nodiscard]] std::string GetSectionStr(Section sec) const {
        return sections_[static_cast<size_t>(sec)].str();
    }

private:
    std::string StringId(const std::string_view &value);
    std::vector<std::string> string_literals_;
    std::unordered_map<std::string, size_t> string_indices_;
    std::ostringstream global_initializers_;
    std::string code_file_name_;
    State *s_;                                                      // 全局虚拟机状态 State 引用
    std::string file_name_;                                         // 当前编译的源码文件名称
    std::optional<std::reference_wrapper<const InferResult>> ir_;   // 全局类型推断结果快照引用
    std::optional<std::reference_wrapper<const AnalysisResult>> ar_;// 语义与控制流分析结果引用

    int tmp_var_counter_ = 0;// 临时变量生成计数器

    std::unordered_map<std::string, JitFunctionInfo> local_func_names_;// 本地函数（非全局）的名称映射及作用域标识
    std::unordered_set<std::string> chunk_local_vm_names_;

    [[nodiscard]] const AnalysisResult &ar() const {
        return ar_->get();
    }

    Section cur_section_ = Section::Headers;// 当前输出对应的 CGen 逻辑代码段

    std::array<std::stringstream, static_cast<size_t>(Section::Count)> sections_;// C 代码分区输出流数组

    const struct SpecFuncContext *cur_spec_ctx_ = nullptr;// 当前特化版本的上下文（func_name/bitmask/snapshot）

    std::stringstream func_temp_decls_;                                      // 用于临时存放函数体内部临时 C 变量声明的代码流
    int cur_tab_ = 0;                                                        // 当前 C 代码生成器所处的缩进级别深度
    int repeat_depth_ = 0;                                                   // repeat-until 循环嵌套深度（0 表示不在 repeat 内）
    int repeat_label_counter_ = 0;                                           // repeat 循环标签计数器，保证每个 flua_until_ 标签唯一
    std::vector<int> repeat_label_stack_;                                    // 当前活跃的 repeat 标签 id 栈，栈顶即最近外层 repeat
    int for_cont_id_ = 0;                                                    // 动态 numeric for 的 continue 标签计数器
    std::vector<int> for_cont_stack_;                                        // 动态 numeric for 的 continue 标签栈（while(1)+后置步进）
    int label_uniq_ = 0;                                                     // Lua ::label:: 生成的 C 标签后缀，保证兄弟块同名不冲突
    std::vector<std::unordered_map<std::string, std::string>> label_c_stack_;// Lua 名 → 当前块唯一 C 标签

private:
    struct FuncInfo;

    struct VarDef {
        std::string name;
        std::string c_ident;
        const SyntaxTreeInterface *def_node = nullptr;// local stmt, parameter list, or loop stmt
        FuncInfo *defining_func = nullptr;
        bool is_captured = false;
    };

    struct Scope {
        FuncInfo *func = nullptr;
        std::unordered_map<std::string, VarDef *> vars;
    };

    struct FuncInfo {
        const SyntaxTreeInterface *node = nullptr;// Function, LocalFunction, or FunctionDef node
        SyntaxTreeInterfacePtr funcbody;
        FuncInfo *parent = nullptr;
        std::string name;
        std::string unique_c_name;
        std::vector<std::string> params;
        bool is_vararg = false;
        std::vector<VarDef *> captured_vars;// upvalues captured
        std::unordered_set<VarDef *> captured_set;
        // 本函数参数/局部的 Lua 名 → 去重后的 C 标识符（避开关键字和互相碰撞）
        std::unordered_map<std::string, std::string> c_ident_map;
        std::unordered_set<std::string> c_ident_used;
    };

    std::vector<std::unique_ptr<VarDef>> all_defs_;
    std::vector<std::unique_ptr<FuncInfo>> all_funcs_;
    std::unordered_map<const SyntaxTreeInterface *, FuncInfo *> func_map_;

    struct PairHash {
        template<class T1, class T2>
        std::size_t operator()(const std::pair<T1, T2> &p) const {
            auto h1 = std::hash<T1>{}(p.first);
            auto h2 = std::hash<T2>{}(p.second);
            return h1 ^ (h2 << 1);
        }
    };

    std::unordered_map<std::pair<const SyntaxTreeInterface *, std::string>, VarDef *, PairHash> stmt_var_to_def_;
    std::unordered_map<const SyntaxTreeInterface *, std::vector<VarDef *>> stmt_defs_;
    std::unordered_map<const SyntaxTreeInterface *, VarDef *> var_to_def_map_;

    FuncInfo *cur_func_info_ = nullptr;                 // The function currently being compiled
    const SyntaxTreeInterface *cur_stmt_node_ = nullptr;// 当前正在编译的语句节点，用于在调用返回后重新锚定 Lua 源码位置
    std::string cur_package_name_;                      // Current package name declared in chunk
    bool aot_mode_ = false;
    bool emit_line_directives_ = true;
    std::string aot_symbol_prefix_;

    // 文件级非数值 CVar 全局名：供 CompileVar 识别已声明绑定
    std::unordered_set<std::string> global_const_table_vars_;

    // 文件级 C 标识符（全局 static 变量 / 函数符号）去重
    std::unordered_map<std::string, std::string> file_c_ident_map_;
    std::unordered_set<std::string> file_c_ident_used_;
    // 文件级 `_` 出现多次时共用一个可写 CVar，避免重复声明，并让后一次绑定覆盖前一次。
    bool repeated_file_underscore_ = false;

    std::string CIdent(const std::string &lua_name);
    std::string FileCIdent(const std::string &lua_name);
    std::string AllocFuncVarCIdent(FuncInfo *func, const std::string &lua_name);
    std::string DefSlotCIdent(const SyntaxTreeInterface *stmt_ptr, size_t slot, const std::string &fallback_name);
    std::string VarCIdent(const SyntaxTreeVar *var_ptr);
    std::vector<std::string> CIdents(const std::vector<std::string> &names);
    // 形参按槽位取 C 标识符：同一参数表里重复的 `_` 各自有独立绑定，不能按名字合并。
    std::vector<std::string> ParamSlotCIdents(const FuncInfo *func, const std::vector<std::string> &names);
    void UniquifyFuncCNames();
    [[nodiscard]] bool IsFuncLocalName(const std::string &lua_name) const;
    // Lua 函数名 → 去重后的 C 符号（特化调用必须用这个，不能用 AST 名）。
    [[nodiscard]] std::string LookupFuncCName(const std::string &lua_name) const;

    void ResolveScopes(const SyntaxTreeInterfacePtr &node, std::vector<Scope> &scopes, std::vector<FuncInfo *> &func_stack, FuncInfo *cur_func);

    bool IsPackageHeaderStmt(const SyntaxTreeInterfacePtr &stmt) const;
    std::string CompileUpvaluePointer(VarDef *def);

    // 查询 name 在 stmt_ptr 对应语句节点上是否被标记为 captured
    [[nodiscard]] bool IsCapturedInStmt(const SyntaxTreeInterface *stmt_ptr, const std::string &name) const;
    [[nodiscard]] bool IsSlotCapturedInStmt(const SyntaxTreeInterface *stmt_ptr, size_t slot, const std::string &name) const;

    // 变量引用的是形参、局部变量或嵌套 local function。
    // 文件级 local function 不算：它的 C 变量只存在于 init，其它函数仍按文件级符号调用。
    [[nodiscard]] bool BindsLocalValue(const SyntaxTreeVar *var) const;

    // 发射 heap-boxed captured var 声明：
    //   CVar *__box_<c_ident> = (CVar *)FlFastAlloc(_S, sizeof(CVar), FL_IN_CONST_INIT);
    //   *__box_<c_ident> = <init_expr>;
    // init_expr 为空字符串时省略第二行（仅 alloc box）
    void EmitCapturedBoxDecl(const std::string &c_ident, const std::string &init_expr);

    // 查询 (func_name, bitmask) 对应的 SpecFuncContext（不存在时返回 nullptr）。
    [[nodiscard]] const struct SpecFuncContext *FindSpecFuncContext(const std::string &func_name, int bitmask) const;

    // 判定特化形参在函数体内是否因重赋值发生类型拓宽（需要用 __fl_param_<cname> 接收并用宽类型局部变量承接）。
    [[nodiscard]] static bool IsWidenedSpecParam(const struct SpecFuncContext *ctx, const std::string &lua_name, bool is_captured);

    // 向当前输出流发射特化函数的参数类型+名称列表。
    // 遍历 params，对命中 math_params 的参数输出原生类型，其余输出 CVar；
    // 若函数体内对该形参重赋值导致类型变宽，则形参使用保留前缀 __fl_param_<cname> 避开与局部变量名冲突。
    void EmitSpecParamList(const std::vector<std::string> &lua_params, const std::vector<std::string> &c_params, const std::vector<int> &math_params, int bitmask,
                           const struct SpecFuncContext *spec_ctx = nullptr, const SyntaxTreeInterface *parlist_ptr = nullptr);

    // 构建特化函数调用的实参表达式字符串。
    // math_params 对应参数加 ".data_.f" 或 ".data_.i" 后缀，其余原样传递。
    // 返回例如 "x, y.data_.f, z"
    [[nodiscard]] static std::string BuildSpecCallArgs(const std::vector<std::string> &params, const std::vector<int> &math_params, int bitmask);

    // 字面量 key 分类辅助
    struct LiteralKeyInfo {
        TableKeyKind kind;// kString / kInt / kFloat / kBool
        std::string repr; // 归一化后的字符串，用于 spec 命中判定；
                          // - kString: 原始字符串内容（不含引号）
                          // - kInt: 十进制整数字符串
                          // - kFloat: 浮点数字符串
                          // - kBool: "true" 或 "false"
        int64_t int_value = 0;
        double float_value = 0.0;
    };

    // 若 exp 是可静态分类的字面量 key，填充 out 并返回 true；否则返回 false。
    // 纯查询函数，不做任何 emit。
    [[nodiscard]] static bool ClassifyLiteralKey(const SyntaxTreeInterfacePtr &exp, LiteralKeyInfo &out);
    void CompileStmtLocalFunction(const SyntaxTreeInterfacePtr &stmt);
};

}// namespace fakelua
