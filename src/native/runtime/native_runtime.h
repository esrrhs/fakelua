#pragma once

#include <string>
#include <string_view>

namespace fakelua {

class State;

namespace runtime {

// 注册自举宿主运行期原语（flua_rt.*）：供纯 Lua 自举编译器在隔离的子 State 中
// 加载内存 TCC JIT、内存 GCC JIT 或纯 Lua 字节码并驱动 init/update/fini 生命周期。
// 所有编译前端（词法/语法/语义/C 生成/字节码生成）均由纯 Lua 完成，此桥接层不调用 C++ 编译器前端。
void RegisterSelfhostRuntimeApi(State *s);

// 将自举字节码后端（bc_gen.lua）产出的 FLBC0001 二进制流加载进指定 State 并运行 init。
void LoadBytecodeIntoState(State *s, std::string_view blob, const std::string &file_name);

}// namespace runtime
}// namespace fakelua
