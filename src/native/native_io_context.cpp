#include "native/native_io_context.h"

#if defined(FAKELUA_WITH_LIBEVENT)

#include "state/state.h"

#ifdef _WIN32
#include <winsock2.h>
#endif

namespace fakelua::native {
    namespace {

        // 动态模式下 event_base_ 由 net 插件创建、核心桩的析构无事可做，
        // 故由插件在模块状态里放一个持有者，State 销毁时随模块状态析构释放。
        // 静态模式下核心 IoContext::~IoContext 已释放，此持有者只在
        // InitPluginIoContext 建过 base 时被创建、且届时 base_ 已被本持有者
        // 接管为空（见 InitPluginIoContext），不会重复释放。
        struct IoContextCleanup {
            IoContext *io = nullptr;
            ~IoContextCleanup() {
                if (!io) return;
                if (io->GetDnsRaw()) {
                    evdns_base_free(static_cast<evdns_base *>(io->GetDnsRaw()), 0);
                }
                if (io->GetBaseRaw()) {
                    event_base_free(static_cast<event_base *>(io->GetBaseRaw()));
                }
                io->SetDns(nullptr);
                io->SetBase(nullptr);
                io = nullptr;
            }
        };

    } // namespace

    IoContext::IoContext() {
#ifdef _WIN32
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
        base_ = event_base_new();
    }

    IoContext::~IoContext() {
        if (dns_) {
            evdns_base_free(static_cast<evdns_base *>(dns_), 0);
            dns_ = nullptr;
        }
        if (base_) {
            event_base_free(static_cast<event_base *>(base_));
            base_ = nullptr;
        }
    }

    void InitPluginIoContext(State *s) {
        if (!s) return;
        IoContext &io = s->GetIoContext();
        IoContextCleanup &holder = s->GetModuleState<IoContextCleanup>();
        if (holder.io) return; // 本 State 已初始化（多次注册入口只建一次）
        holder.io = &io;
#ifdef _WIN32
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
        io.SetBase(event_base_new());
    }

} // namespace fakelua::native

#else

namespace fakelua::native {

// 无 libevent 的构建（minimal / 动态模式的核心桩）：没有事件循环可泵（调用方模块都不会被编译进来），
// Poll 恒返回 0；构造/析构无事可做。真实 event_base 由 net 插件经
// SetBase 交进来，释放走插件的模块状态持有者（见 libevent 分支）。
//
// 可见性必须 hidden：Debug (-O0) 下头文件里的 inline Poll/Get 不会真正内联，
// 会走符号表。若核心桩以默认可见的强符号导出 Poll，会盖住 net 插件里
// 同名的弱符号实现，导致 runtime.tick 空转、http/net 全部超时失败。
#if defined(__GNUC__) || defined(__clang__)
#define FAKELUA_IOCTX_STUB_VIS __attribute__((visibility("hidden")))
#else
#define FAKELUA_IOCTX_STUB_VIS
#endif

FAKELUA_IOCTX_STUB_VIS IoContext::IoContext() = default;
FAKELUA_IOCTX_STUB_VIS IoContext::~IoContext() = default;

FAKELUA_IOCTX_STUB_VIS std::size_t IoContext::Poll() {
    return 0;
}

} // namespace fakelua::native

#endif
