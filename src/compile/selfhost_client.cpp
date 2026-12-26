#include "compile/selfhost_client.h"
#include "util/exception.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <format>
#include <sstream>

#if !defined(_WIN32)
#include <csignal>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fakelua {

const char *SelfhostCompilerClient::ConfiguredCompilerPath() {
    const char *env = std::getenv("FAKELUA_SELFHOST_COMPILER");
    return (env && *env) ? env : nullptr;
}

SelfhostCompilerClient &SelfhostCompilerClient::Instance() {
    static SelfhostCompilerClient instance;
    return instance;
}

SelfhostCompilerClient::~SelfhostCompilerClient() {
    Shutdown();
}

void SelfhostCompilerClient::Shutdown() {
#if !defined(_WIN32)
    std::lock_guard<std::mutex> lock(mu_);
    StopWorkerLocked();
#endif
}

#if !defined(_WIN32)

void SelfhostCompilerClient::StopWorkerLocked() {
    if (owner_pid_ != -1 && owner_pid_ != ::getpid()) {
        if (sock_fd_ >= 0) {
            ::close(sock_fd_);
            sock_fd_ = -1;
        }
        child_pid_ = -1;
        active_path_.clear();
        read_buf_.clear();
        read_pos_ = 0;
        return;
    }
    if (sock_fd_ >= 0) {
        const char quit_cmd[] = "QUIT\n";
        (void) SendAllLocked(quit_cmd, sizeof(quit_cmd) - 1);
        ::close(sock_fd_);
        sock_fd_ = -1;
    }
    if (child_pid_ > 0) {
        int status = 0;
        pid_t r = -1;
        do {
            r = ::waitpid(child_pid_, &status, 0);
        } while (r < 0 && errno == EINTR);
        child_pid_ = -1;
    }
    active_path_.clear();
    read_buf_.clear();
    read_pos_ = 0;
}

void SelfhostCompilerClient::EnsureWorkerLocked(const std::string &compiler_path) {
    const pid_t self_pid = ::getpid();
    if (owner_pid_ != -1 && owner_pid_ != self_pid) {
        // Inherited across fork(): close our copy of parent's socket without sending QUIT or waitpid.
        if (sock_fd_ >= 0) {
            ::close(sock_fd_);
            sock_fd_ = -1;
        }
        child_pid_ = -1;
        active_path_.clear();
        read_buf_.clear();
        read_pos_ = 0;
        owner_pid_ = self_pid;
    }
    if (sock_fd_ >= 0 && child_pid_ > 0 && active_path_ == compiler_path) {
        return;
    }
    StopWorkerLocked();

    int fds[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        ThrowFakeluaException(std::format("SelfhostCompilerClient: socketpair failed: {}", std::strerror(errno)));
    }
#if defined(SO_NOSIGPIPE)
    const int one = 1;
    (void) ::setsockopt(fds[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    (void) ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);

    sigset_t old_mask;
    sigset_t block_mask;
    sigemptyset(&block_mask);
    sigaddset(&block_mask, SIGCHLD);
    ::pthread_sigmask(SIG_BLOCK, &block_mask, &old_mask);

    const pid_t pid = ::fork();
    if (pid < 0) {
        const int err = errno;
        ::pthread_sigmask(SIG_SETMASK, &old_mask, nullptr);
        ::close(fds[0]);
        ::close(fds[1]);
        ThrowFakeluaException(std::format("SelfhostCompilerClient: fork failed: {}", std::strerror(err)));
    }

    if (pid == 0) {
        ::pthread_sigmask(SIG_SETMASK, &old_mask, nullptr);
        ::close(fds[0]);
        if (::dup2(fds[1], STDIN_FILENO) < 0 || ::dup2(fds[1], STDOUT_FILENO) < 0) {
            ::_exit(127);
        }
        if (fds[1] != STDIN_FILENO && fds[1] != STDOUT_FILENO) {
            ::close(fds[1]);
        }
        // 子进程不再递归触发自身，保持干净环境
        ::unsetenv("FAKELUA_SELFHOST_COMPILER");
        char *argv[] = {
            const_cast<char *>(compiler_path.c_str()),
            const_cast<char *>("--worker"),
            nullptr,
        };
        ::execv(compiler_path.c_str(), argv);
        ::_exit(127);
    }

    ::pthread_sigmask(SIG_SETMASK, &old_mask, nullptr);
    ::close(fds[1]);
    sock_fd_ = fds[0];
    owner_pid_ = self_pid;
    child_pid_ = pid;
    active_path_ = compiler_path;
    read_buf_.clear();
    read_pos_ = 0;
}

bool SelfhostCompilerClient::SendAllLocked(const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
#if defined(MSG_NOSIGNAL)
        const ssize_t n = ::send(sock_fd_, data + sent, len - sent, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(sock_fd_, data + sent, len - sent, 0);
#endif
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool SelfhostCompilerClient::RecvLineLocked(std::string &line) {
    line.clear();
    for (;;) {
        const size_t nl = read_buf_.find('\n', read_pos_);
        if (nl != std::string::npos) {
            line.assign(read_buf_.data() + read_pos_, nl - read_pos_);
            read_pos_ = nl + 1;
            if (read_pos_ == read_buf_.size()) {
                read_buf_.clear();
                read_pos_ = 0;
            }
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return true;
        }
        if (read_pos_ > 0) {
            read_buf_.erase(0, read_pos_);
            read_pos_ = 0;
        }
        char tmp[16384];
        const ssize_t n = ::recv(sock_fd_, tmp, sizeof(tmp), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        read_buf_.append(tmp, static_cast<size_t>(n));
    }
}

bool SelfhostCompilerClient::RecvExactLocked(std::string &out, size_t len) {
    out.clear();
    if (len == 0) return true;
    out.reserve(len);
    const size_t avail = read_buf_.size() - read_pos_;
    if (avail > 0) {
        const size_t take = avail < len ? avail : len;
        out.append(read_buf_.data() + read_pos_, take);
        read_pos_ += take;
        if (read_pos_ == read_buf_.size()) {
            read_buf_.clear();
            read_pos_ = 0;
        }
    }
    while (out.size() < len) {
        const size_t remain = len - out.size();
        const size_t prev = out.size();
        out.resize(prev + remain);
        const ssize_t n = ::recv(sock_fd_, out.data() + prev, remain, 0);
        if (n < 0) {
            out.resize(prev);
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) {
            out.resize(prev);
            return false;
        }
        out.resize(prev + static_cast<size_t>(n));
    }
    return true;
}

SelfhostCompilerClient::CompileOutput SelfhostCompilerClient::Compile(const std::string &compiler_path, const std::string &source_name, const std::string &source, const std::string &symbols_text, const CompileConfig &cfg) {
    const bool need_full_c = !cfg.disable_jit[JIT_TCC] || !cfg.disable_jit[JIT_GCC] || cfg.aot_mode
#if defined(FAKELUA_ENABLE_LLVM)
                             || !cfg.disable_jit[JIT_LLVM]
#endif
            ;
    const bool need_rec_c = !need_full_c && cfg.record_c_code;
    const bool need_bc = !cfg.disable_jit[JIT_INTERP];

    std::string flags;
    if (need_full_c) flags.push_back('C');
    if (need_rec_c) flags.push_back('R');
    if (need_bc) flags.push_back('B');
    if (flags.empty()) flags.push_back('V');

    const char *mode_str = (cfg.mode == CompileMode::Kernel) ? "kernel" : "default";
    const std::string header = std::format("COMPILE {} {} {} {} {}\n", flags, mode_str, source_name.size(), source.size(), symbols_text.size());

    std::lock_guard<std::mutex> lock(mu_);
    for (int attempt = 0; attempt < 2; ++attempt) {
        EnsureWorkerLocked(compiler_path);
        const bool sent_ok = SendAllLocked(header.data(), header.size()) &&
                             SendAllLocked(source_name.data(), source_name.size()) &&
                             SendAllLocked(source.data(), source.size()) &&
                             SendAllLocked(symbols_text.data(), symbols_text.size());
        std::string resp_line;
        bool got_proto = false;
        while (sent_ok && RecvLineLocked(resp_line)) {
            if (resp_line.starts_with("__FLW_OK__ ") || resp_line.starts_with("__FLW_ERR__ ")) {
                got_proto = true;
                break;
            }
        }
        if (!got_proto) {
            StopWorkerLocked();
            if (attempt == 0) continue;
            ThrowFakeluaException(std::format("SelfhostCompilerClient: worker IPC failed for {} ({})", source_name, compiler_path));
        }

        std::istringstream iss(resp_line);
        std::string tag;
        iss >> tag;
        if (tag == "__FLW_ERR__") {
            size_t err_len = 0;
            iss >> err_len;
            std::string err_msg;
            if (!RecvExactLocked(err_msg, err_len)) {
                StopWorkerLocked();
                ThrowFakeluaException(std::format("SelfhostCompilerClient: truncated ERR payload for {}", source_name));
            }
            // Strip child worker's "fakelua error: " prefix and stacktrace suffix.
            if (const size_t st_pos = err_msg.find("\nstacktrace:"); st_pos != std::string::npos) {
                err_msg.resize(st_pos);
            }
            constexpr std::string_view kPrefix = "fakelua error: ";
            while (err_msg.starts_with(kPrefix)) {
                err_msg.erase(0, kPrefix.size());
            }
            // Extract explicit compile location "<source_name>:<line>:<col>" so nested CompileFile
            // errors keep their own source location instead of being overwritten by the caller's frame.
            std::string loc;
            const std::string needle = " at " + source_name + ":";
            if (const size_t pos = err_msg.rfind(needle); pos != std::string::npos) {
                const size_t loc_start = pos + 4;
                size_t loc_end = loc_start;
                while (loc_end < err_msg.size() && err_msg[loc_end] != ' ' && err_msg[loc_end] != '\n' && err_msg[loc_end] != '\r') {
                    ++loc_end;
                }
                loc = err_msg.substr(loc_start, loc_end - loc_start);
                if (err_msg.find("syntax error") != std::string::npos) {
                    const size_t last_colon = loc.rfind(':');
                    if (last_colon != std::string::npos && last_colon > source_name.size()) {
                        loc[last_colon] = '.';
                    }
                }
            }
            if (!loc.empty()) {
                // what() 会再追加 " at " + loc；消息里已带同一位置时先剥掉，避免重复。
                const std::string suffix = " at " + loc;
                if (err_msg.size() >= suffix.size() && err_msg.compare(err_msg.size() - suffix.size(), suffix.size(), suffix) == 0) {
                    err_msg.resize(err_msg.size() - suffix.size());
                }
                ThrowFakeluaExceptionAt(err_msg, loc, {});
            }
            ThrowFakeluaException(err_msg);
        }
        if (tag == "__FLW_OK__") {
            size_t c_len = 0;
            size_t bc_len = 0;
            iss >> c_len >> bc_len;
            CompileOutput out;
            if (!RecvExactLocked(out.c_code, c_len) || !RecvExactLocked(out.bc_blob, bc_len)) {
                StopWorkerLocked();
                ThrowFakeluaException(std::format("SelfhostCompilerClient: truncated OK payload for {}", source_name));
            }
            return out;
        }
        StopWorkerLocked();
        ThrowFakeluaException(std::format("SelfhostCompilerClient: unexpected worker response '{}' for {}", resp_line, source_name));
    }
    ThrowFakeluaException(std::format("SelfhostCompilerClient: unreachable failure for {}", source_name));
}

#else

SelfhostCompilerClient::CompileOutput SelfhostCompilerClient::Compile(const std::string &compiler_path, const std::string &source_name, const std::string &, const std::string &, const CompileConfig &) {
    ThrowFakeluaException(std::format("SelfhostCompilerClient: FAKELUA_SELFHOST_COMPILER ({}) is not supported on Windows ({})", compiler_path, source_name));
}

#endif

}// namespace fakelua
