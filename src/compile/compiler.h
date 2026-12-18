#pragma once

#include "compile/compile_common.h"
#include "compile/my_flexer.h"
#include "fakelua.h"
#include <string>

namespace fakelua {

class State;

// 编译器类，负责驱动词法分析、语法解析、预处理和 JIT 编译
class Compiler {
public:
    // 构造函数
    explicit Compiler(State *s);


public:
    // 编译指定的 Lua 文件，返回解析阶段结果（含语法树）
    ParseResult CompileFile(const std::string &file, const CompileConfig &cfg);

    // 编译 Lua 源代码字符串，返回解析阶段结果（含语法树）
    ParseResult CompileString(const std::string &str, const CompileConfig &cfg);

    // 返回最近一次编译时记录的 C 代码（仅当 CompileConfig::record_c_code 为 true 时非空）
    [[nodiscard]] const std::string &GetLastRecordedCCode() const {
        return last_recorded_c_code_;
    }

    // 返回最近一次编译的完整 C 翻译单元（仅当 CompileConfig::aot_mode 为 true 时非空）
    [[nodiscard]] const std::string &GetLastGeneratedCCode() const {
        return last_generated_c_code_;
    }

private:
    // 核心编译流程实现，由 CompileFile 和 CompileString 调用
    ParseResult Compile(MyFlexer &f, const CompileConfig &cfg);

    // 当 FAKELUA_SELFHOST_COMPILER 设置且 !cfg.skip_jit 时，完全通过自举单 exe 编译并加载
    ParseResult CompileViaSelfhost(const std::string &compiler_path, const std::string &file_name, bool from_string, const std::string &source, const CompileConfig &cfg);

private:
    State *s_;// FakeLua 状态指针
    std::string last_recorded_c_code_;
    std::string last_generated_c_code_;
};

}// namespace fakelua
