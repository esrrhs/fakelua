#pragma once

// from_chars 双路径收口：开了 Boost 时用 boost::charconv（与既有行为一致），
// minimal（无 Boost）时用 std::from_chars。两者结果类型都有 ec/ptr，
// 调用方只依赖这两个字段，切换不改变上层逻辑。
#if defined(FAKELUA_WITH_BOOST)
#include <boost/charconv.hpp>
namespace fakelua::flchar {
using boost::charconv::from_chars;
using from_chars_result = boost::charconv::from_chars_result;
}// namespace fakelua::flchar
#else
#include <charconv>
namespace fakelua::flchar {
using std::from_chars;
using from_chars_result = std::from_chars_result;
}// namespace fakelua::flchar
#endif
