#pragma once

#include "fakelua.h"
#include <mutex>
#include <string>

#if !defined(_WIN32)
#include <sys/types.h>
#endif

namespace fakelua {

// 通过持久 --worker 子进程调用自举编译器单 exe（FAKELUA_SELFHOST_COMPILER），
// 避免在 unit_tests 批量编译中反复 fork/exec。
class SelfhostCompilerClient {
public:
    struct CompileOutput {
        std::string c_code;
        std::string bc_blob;
    };

    // 读取 FAKELUA_SELFHOST_COMPILER 环境变量；未设置或为空返回 nullptr。
    static const char *ConfiguredCompilerPath();

    static SelfhostCompilerClient &Instance();

    CompileOutput Compile(const std::string &compiler_path, const std::string &source_name, const std::string &source, const std::string &symbols_text, const CompileConfig &cfg);

    void Shutdown();

private:
    SelfhostCompilerClient() = default;
    ~SelfhostCompilerClient();

    SelfhostCompilerClient(const SelfhostCompilerClient &) = delete;
    SelfhostCompilerClient &operator=(const SelfhostCompilerClient &) = delete;

#if !defined(_WIN32)
    void EnsureWorkerLocked(const std::string &compiler_path);
    void StopWorkerLocked();
    bool SendAllLocked(const char *data, size_t len);
    bool RecvLineLocked(std::string &line);
    bool RecvExactLocked(std::string &out, size_t len);

    std::mutex mu_;
    std::string active_path_;
    pid_t owner_pid_ = -1;
    pid_t child_pid_ = -1;
    int sock_fd_ = -1;
    std::string read_buf_;
    size_t read_pos_ = 0;
#else
    std::mutex mu_;
#endif
};

}// namespace fakelua
