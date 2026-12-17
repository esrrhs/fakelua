#pragma once

// 外部原生模块的动态加载：核心库不静态链接可选模块的第三方依赖，
// 各模块编为独立动态库（libfakelua_<组>.so/.dylib/.dll），State 构造时
// 按 StateConfig 的搜索目录 dlopen 并调用其注册入口。未启用动态外部模块
// 的构建模块表为空，本函数直接返回 true。

namespace fakelua {

class State;
struct StateConfig;

// 加载全部已启用的外部模块（遵守 config.external_modules 名单过滤）。
// 幂等：同一 State 内已加载的模块不重复注册。全部就绪（或未启用）返回 true。
bool LoadExternalModules(State *s, const StateConfig &config);

}// namespace fakelua
