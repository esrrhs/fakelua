#pragma once

#include "fakelua.h"
#include <string>

namespace fakelua {

inline constexpr const char *kCRuntimeCovPath = "src/compile/c_runtime_cov.h";

#include "c_runtime_embed.inc"

struct CRuntimeAssemblyOptions {
    JITType jit_type = JIT_GCC;
    bool freestanding = false;
    bool emit_line_directives = true;
    // Platform overrides (default to current host target).
#if defined(_WIN32)
    bool target_llp64 = true;
#else
    bool target_llp64 = false;
#endif
#if defined(__APPLE__)
    bool target_apple = true;
#else
    bool target_apple = false;
#endif
};

inline bool CRuntimeUsesTrackFrame(const CRuntimeAssemblyOptions &opts) {
    if (opts.jit_type == JIT_TCC) return true;
    if (opts.jit_type == JIT_LLVM && opts.target_apple) return true;
    if (static_cast<int>(opts.jit_type) == 3) return true; // JIT_WASM
    return false;
}

inline bool CRuntimeRecordsStmtLine(const CRuntimeAssemblyOptions &opts) {
    if (opts.jit_type == JIT_LLVM && opts.target_apple) return false;
    return CRuntimeUsesTrackFrame(opts);
}

inline std::string AssembleCTranslationUnit(const std::string &c_body, const CRuntimeAssemblyOptions &opts) {
    std::string out;
    out.reserve(c_body.size() + 262144);
    if (opts.freestanding) {
        out += opts.target_llp64 ? kCRuntimeStdFreestandingLlp64 : kCRuntimeStdFreestandingLp64;
        out += "\n";
        out += kCRuntimeStdFreestanding;
    } else {
        out += kCRuntimeStdHosted;
    }
    out += "\nenum { kFlJitType = ";
    out += std::to_string(static_cast<int>(opts.jit_type));
    out += ", kFlTrackFrame = ";
    out += CRuntimeUsesTrackFrame(opts) ? "1" : "0";
    out += ", kFlLuaRecordStmtLine = ";
    out += CRuntimeRecordsStmtLine(opts) ? "1" : "0";
    out += " };\n";
    out += CRuntimeUsesTrackFrame(opts) ? kCRuntimeFrameTrack : kCRuntimeFrameEh;
    out += "\n";
    out += (opts.jit_type == JIT_TCC) ? kCRuntimeStrTcc : kCRuntimeStrC;
    out += "\n";
    if (opts.emit_line_directives) {
        out += "#line 1 \"";
        out += kCRuntimeCovPath;
        out += "\"";
        out += kCRuntimeHeader;
        out += "#line 1 \"<fakelua-generated>\"\n";
    } else {
        out += (kCRuntimeHeader[0] == '\n') ? (kCRuntimeHeader + 1) : kCRuntimeHeader;
        out += "\n";
    }
    out += c_body;
    return out;
}

}// namespace fakelua
