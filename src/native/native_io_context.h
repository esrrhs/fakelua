#pragma once

// native_io_context.h — 每个 State 一份 libevent event_base。
// 粒度定在 State：State 是单线程实体，runtime.tick() 里 EVLOOP_NONBLOCK 驱动。
// 不要另开线程跑 event_base_dispatch / loop(0)。
//
// 动态外部模块模式下本类的实现分两份：核心库里是无 libevent 的桩（成员布局
// 与插件侧完全一致，base_/dns_ 恒为空指针），net 插件里是真实实现
// （InitPluginIoContext 建 base、Poll 内联泵事件）。布局一致性是硬约束：
// 两份 TU 对同一成员的偏移计算必须相同，故成员不得再按宏条件增减。
// 核心桩的 Poll/构造/析构必须 hidden：Debug 下 inline 不展开时若桩以强符号
// 导出，会盖住插件弱符号，event loop 空转。

#if defined(FAKELUA_WITH_LIBEVENT)
#include <event2/dns.h>
#include <event2/event.h>
#endif

#include <cstddef>
#include <memory>
#include <utility>

namespace fakelua {
class State;
} // namespace fakelua

namespace fakelua::native {

#ifdef _WIN32
inline constexpr bool kWindowsNative = true;
#else
inline constexpr bool kWindowsNative = false;
#endif

class IoContext {
public:
    IoContext();
    ~IoContext();

    IoContext(const IoContext &) = delete;
    IoContext &operator=(const IoContext &) = delete;

#if defined(FAKELUA_WITH_LIBEVENT)
    event_base *Get() {
        return static_cast<event_base *>(base_);
    }

    evdns_base *Dns() {
        if (!dns_ && base_) dns_ = evdns_base_new(static_cast<event_base *>(base_), 1);
        return static_cast<evdns_base *>(dns_);
    }

    // 真实泵事件：与旧 native_io_context.cpp 实现一致（分发中或无 base 时空转）。
    std::size_t Poll() {
        if (dispatch_depth_ > 0 || !base_) return 0;
        int rc = event_base_loop(static_cast<event_base *>(base_), EVLOOP_NONBLOCK);
        return rc == 0 ? 1 : 0;
    }
#else
    // 无 libevent 的构建（minimal / 动态模式的核心桩）：State 仍持有 IoContext，
    // 但没有任何模块会驱动它，Get/Dns 返回 nullptr，Poll 是空转；DispatchScope 语义不变。
    void *Get() {
        return nullptr;
    }

    void *Dns() {
        return nullptr;
    }

    std::size_t Poll();
#endif

    // 插件初始化时把 event_base_* 指针交给核心桩对象（布局跨 TU 一致，见文件头注释）。
    void SetBase(void *base) {
        base_ = base;
    }
    void SetDns(void *dns) {
        dns_ = dns;
    }
    [[nodiscard]] void *GetBaseRaw() const {
        return base_;
    }
    [[nodiscard]] void *GetDnsRaw() const {
        return dns_;
    }

    // C++→Lua 回调嵌套深度。DispatchScope 在各派发入口 +1，析构时 -1。
    // 纯计数器，不依赖平台：Linux / macOS / Windows 行为一致。
    // 当前包住回调的位置：
    //   net    TcpServer / TcpClient / UdpSocket::DrainEventsWith
    //   mysql  MysqlConnection::DispatchConnect / DispatchCallbackWithResult
    //   http   CallNamed
    //   redis  CallNamed，以及连接/命令结果派发
    // net 的 send 看到 InDispatch() 为真时改为入队，由本轮 tick 在 scope 结束后泵出。
    bool InDispatch() const {
        return dispatch_depth_ > 0;
    }

    class DispatchScope {
    public:
        explicit DispatchScope(IoContext &owner) : owner_(owner) {
            ++owner_.dispatch_depth_;
        }

        ~DispatchScope() {
            --owner_.dispatch_depth_;
        }

        DispatchScope(const DispatchScope &) = delete;
        DispatchScope &operator=(const DispatchScope &) = delete;

    private:
        IoContext &owner_;
    };

private:
    // 无条件成员（见文件头注释）：核心桩与插件实现看到的布局必须逐字节一致。
    void *base_ = nullptr;
    void *dns_ = nullptr;
    int dispatch_depth_ = 0;
};

// net 插件注册时调用一次：为该 State 建 event_base_ 并登记清理持有者。
// 只在 libevent 实现 TU（静态模式的核心 / 动态模式的 net 插件）里定义；
// 无 libevent 的构建没有此符号，调用方必须按 FAKELUA_WITH_LIBEVENT 守卫。
void InitPluginIoContext(State *s);

class LifeToken {
public:
    class Watch {
    public:
        explicit Watch(std::shared_ptr<const bool> flag) : flag_(std::move(flag)) {
        }

        [[nodiscard]] bool Alive() const {
            return flag_ && *flag_;
        }

    private:
        std::shared_ptr<const bool> flag_;
    };

    LifeToken() : flag_(std::make_shared<bool>(true)) {
    }

    ~LifeToken() {
        *flag_ = false;
    }

    LifeToken(const LifeToken &) = delete;
    LifeToken &operator=(const LifeToken &) = delete;

    [[nodiscard]] Watch GetWatch() const {
        return Watch(flag_);
    }

private:
    std::shared_ptr<bool> flag_;
};

}// namespace fakelua::native
