// Stage 2 自举不动点测试（仅静态构建）：
//   1. 种子 flua（本测试进程）运行 selfhost/compiler.lua，编译其自身源码 → C1 + glue
//   2. C1 + glue 链接成 compiler_v1 可执行文件
//   3. compiler_v1 再编译同一源码 → C2
//   4. C1 与 C2 逐字节一致（不动点），且 C2 链出的 exe 行为正确
#if !defined(_WIN32) && !FAKELUA_BUILD_SHARED

#include "fakelua.h"
#include "gtest/gtest.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <vector>

namespace {

using namespace fakelua;

std::filesystem::path ExeDir() {
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = '\0';
    return std::filesystem::path(buf).parent_path();
}

std::string ReadFile(const std::filesystem::path &p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

bool WriteFile(const std::filesystem::path &p, const std::string &text) {
    std::ofstream ofs(p, std::ios::binary);
    ofs << text;
    return static_cast<bool>(ofs);
}

std::string Q(const std::string &s) {
    std::string out = "'";
    for (char c: s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

int RunShell(const std::string &cmd) {
    const int rc = std::system(cmd.c_str());
    if (rc == -1) return -1;
    if (WIFEXITED(rc)) return WEXITSTATUS(rc);
    return -1;
}

struct Deps {
    std::vector<std::string> include_dirs;
    std::vector<std::string> defines;
    std::vector<std::string> libraries;
    std::vector<std::string> libflags;
};

Deps LoadDeps(const std::filesystem::path &path) {
    Deps d;
    std::ifstream ifs(path);
    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (value.empty()) continue;
        if (key == "INCLUDE_DIR") d.include_dirs.push_back(value);
        else if (key == "DEFINE") d.defines.push_back(value);
        else if (key == "LIBRARY") d.libraries.push_back(value);
        else if (key == "LIBFLAG") d.libflags.push_back(value);
    }
    return d;
}

bool BuildExe(const std::filesystem::path &cfile, const std::filesystem::path &gluecpp,
              const std::filesystem::path &outexe, const Deps &deps, const std::filesystem::path &work) {
    const char *env_cc = std::getenv("FAKELUA_CC");
    const char *env_cxx = std::getenv("FAKELUA_CXX");
    const std::string cc = env_cc && *env_cc ? env_cc : "gcc";
    const std::string cxx = env_cxx && *env_cxx ? env_cxx : "g++";
    const auto prog_o = work / "prog.o";
    const auto glue_o = work / "glue.o";
    if (RunShell(cc + " -O1 -DFAKELUA_JIT_TYPE=1 -c " + Q(cfile.string()) + " -o " + Q(prog_o.string())) != 0) return false;
    {
        std::string cmd = cxx + " -O1 -std=c++23";
        for (const auto &d: deps.defines) cmd += " -D" + d;
        for (const auto &d: deps.include_dirs) cmd += " -I" + Q(d);
        cmd += " -c " + Q(gluecpp.string()) + " -o " + Q(glue_o.string());
        if (RunShell(cmd) != 0) return false;
    }
    {
        std::string cmd = cxx + " -O1 -pthread " + Q(glue_o.string()) + " " + Q(prog_o.string()) + " -Wl,--start-group";
        for (const auto &lib: deps.libraries) cmd += " " + Q(lib);
        cmd += " -Wl,--end-group";
        for (const auto &f: deps.libflags) cmd += " " + f;
        cmd += " -o " + Q(outexe.string());
        if (RunShell(cmd) != 0) return false;
    }
    return true;
}

} // namespace

TEST(selfhost_compiler, byte_identical_fixed_point) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path compiler_lua = root / "selfhost" / "compiler.lua";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    ASSERT_TRUE(std::filesystem::exists(compiler_lua)) << compiler_lua;
    ASSERT_TRUE(std::filesystem::exists(runtime_hdr)) << runtime_hdr;

    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty()) << "fakelua_aot_deps.txt missing next to unit_tests (static build required)";

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_test";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    const auto c1 = work / "c1.c";
    const auto glue1 = work / "glue1.cpp";
    const auto c2 = work / "c2.c";
    const auto glue2 = work / "glue2.cpp";

    FakeluaStateGuard guard;
    State *s = guard.GetState();
    RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
    CompileConfig cfg;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    CompileFile(s, compiler_lua.string(), cfg);

    const auto run_compiler = [&](const std::string &exe_or_empty, const std::string &in_c, const std::string &out_c, const std::string &out_glue) -> int {
        std::string env = "SELFHOST_IN=" + Q(compiler_lua.string()) + " SELFHOST_OUT=" + Q(out_c) +
                          " SELFHOST_RUNTIME_HDR=" + Q(runtime_hdr.string()) + " SELFHOST_GLUE_OUT=" + Q(out_glue) + " ";
        if (exe_or_empty.empty()) {
            ::setenv("SELFHOST_IN", compiler_lua.c_str(), 1);
            ::setenv("SELFHOST_OUT", out_c.c_str(), 1);
            ::setenv("SELFHOST_RUNTIME_HDR", runtime_hdr.c_str(), 1);
            ::setenv("SELFHOST_GLUE_OUT", out_glue.c_str(), 1);
            int ret = 0;
            Call(s, JIT_TCC, "main.init", ret);
            return ret;
        }
        return RunShell(env + Q(exe_or_empty));
    };

    ASSERT_EQ(run_compiler("", "", c1.string(), glue1.string()), 0);
    ASSERT_TRUE(std::filesystem::exists(c1)) << "C1 not generated";
    ASSERT_TRUE(std::filesystem::exists(glue1)) << "glue1 not generated";
    const std::string c1_text = ReadFile(c1);

    const auto exe1 = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c1, glue1, exe1, deps, work)) << "linking compiler_v1 failed";

    ASSERT_EQ(run_compiler(exe1.string(), "", c2.string(), glue2.string()), 0) << "compiler_v1 failed to compile itself";
    ASSERT_TRUE(std::filesystem::exists(c2));
    const std::string c2_text = ReadFile(c2);

    ASSERT_EQ(c1_text.size(), c2_text.size()) << "fixed point size mismatch";
    if (c1_text != c2_text) {
        size_t i = 0;
        while (i < c1_text.size() && c1_text[i] == c2_text[i]) ++i;
        FAIL() << "generated C differs at byte " << i << "\nC1: ..." << c1_text.substr(i > 80 ? i - 80 : 0, 200)
               << "\nC2: ..." << c2_text.substr(i > 80 ? i - 80 : 0, 200);
    }
    EXPECT_EQ(ReadFile(glue1), ReadFile(glue2)) << "glue output differs";

    // 行为验证：exe1 编译一个样例程序（argv + set_exit），链接后运行核对输出与退出码
    const auto sample = work / "sample.lua";
    ASSERT_TRUE(WriteFile(sample, R"(package "main"
function init()
  local total = 0
  for i = 1, 4 do
    total = total + i
  end
  local a = flua.args()
  print("TOTAL", total, "argc", #a, a[1])
  flua.set_exit(7)
  return 0
end
function fini()
  print("FINI")
  return 0
end
)"));
    const auto sample_c = work / "sample.c";
    const auto sample_glue = work / "sample_glue.cpp";
    {
        std::string env = "SELFHOST_IN=" + Q(sample.string()) + " SELFHOST_OUT=" + Q(sample_c.string()) +
                          " SELFHOST_RUNTIME_HDR=" + Q(runtime_hdr.string()) + " SELFHOST_GLUE_OUT=" + Q(sample_glue.string()) + " ";
        ASSERT_EQ(RunShell(env + Q(exe1.string())), 0) << "compiler_v1 failed on sample";
    }
    const auto sample_exe = work / "sample_exe";
    ASSERT_TRUE(BuildExe(sample_c, sample_glue, sample_exe, deps, work)) << "linking sample failed";
    const auto out_file = work / "sample_out.txt";
    const int code = RunShell(Q(sample_exe.string()) + " hello > " + Q(out_file.string()) + " 2>&1");
    EXPECT_EQ(code, 7);
    const std::string out = ReadFile(out_file);
    EXPECT_NE(out.find("TOTAL\t10\targc\t1\thello"), std::string::npos) << out;
    EXPECT_NE(out.find("FINI"), std::string::npos) << out;
}

#endif
