#pragma once

// C runtime injected into every generated JIT translation unit.
// Edit src/compile/c_runtime_cov.h. CMake generates c_runtime_embed.inc from
// that file; the embed is the only copy of the body inside the C++ binary.
// CGen writes `#line 1 "src/compile/c_runtime_cov.h"` immediately before
// kCRuntimeHeader. The generated string starts with '\n', so logical line 1
// is the first line of c_runtime_cov.h.

namespace fakelua {

inline constexpr const char *kCRuntimeCovPath = "src/compile/c_runtime_cov.h";

#include "c_runtime_embed.inc"

}// namespace fakelua
