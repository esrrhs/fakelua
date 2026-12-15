#include "native/runtime/native_runtime.h"

#include "native/native_common.h"
#ifdef FAKELUA_WITH_HTTP
#include "native/http/native_http.h"
#endif
#ifdef FAKELUA_WITH_MYSQL
#include "native/mysql/native_mysql.h"
#endif
#ifdef FAKELUA_WITH_NET
#include "native/net/native_net.h"
#endif
#ifdef FAKELUA_WITH_REDIS
#include "native/redis/native_redis.h"
#endif
#ifdef FAKELUA_WITH_TIMER
#include "native/timer/native_timer.h"
#endif
#include "var/var.h"

namespace fakelua::runtime {

// runtime.tick() — 驱动本 State 上所有需要周期性推进的 native 模块。各模块自己知道手里
// 有哪些对象（都有一份 per-State 列表），这里只负责按固定顺序把它们串起来，和
// FakeluaDeleteState 里分发 OnStateDeleted 是同一个路子。
// 顺序：定时器 → net → http → mysql → redis。定时器放最前，让本轮到期的回调能赶上后面的 IO 派发。
// 模块被编译关闭时对应 TickAll 不存在，跳过该段（runtime.tick 仍注册）。
static CVar RuntimeTick(State *s, CVar * /*args*/, int /*n*/) {
#ifdef FAKELUA_WITH_TIMER
    timer::TickAll(s);
#endif
#ifdef FAKELUA_WITH_NET
    net::TickAll(s);
#endif
#ifdef FAKELUA_WITH_HTTP
    http::TickAll(s);
#endif
#ifdef FAKELUA_WITH_MYSQL
    mysql::TickAll(s);
#endif
#ifdef FAKELUA_WITH_REDIS
    redis::TickAll(s);
#endif
    return inter::NativeToFakeluaNil(s);
}

void RegisterRuntimeLibraryApi(State *s) {
    if (!s) return;

    RegisterNativeFunction(s, "runtime.tick", 0, false, RuntimeTick);
}

}// namespace fakelua::runtime
