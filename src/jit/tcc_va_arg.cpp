// SPDX-License-Identifier: MIT
// Host-side TinyCC helpers so TCC JIT can use -nostdlib without opening
// CONFIG_TCCDIR/libtcc1.a (which embeds the build path).
// __va_arg mirrors TinyCC lib/va_list.c; clz* cover tccdefs.h __BUILTIN_EXTERN.

#include <cstdlib>
#include <cstring>

#if defined(__x86_64__) && !defined(_WIN32)
// Windows x64 uses char* va_list. SysV AMD64 (Linux/macOS x86_64) needs __va_arg.

extern "C" void *__va_arg(void *ap, int arg_type, int size, int align);

namespace {

enum VaArgType { kGenReg = 0, kFloatReg = 1, kStack = 2 };

// Must match TinyCC's __builtin_va_list layout in tccdefs.h.
struct VaList {
    unsigned int gp_offset;
    unsigned int fp_offset;
    union {
        unsigned int overflow_offset;
        char *overflow_arg_area;
    };
    char *reg_save_area;
};

}// namespace

extern "C" void *__va_arg(void *ap_raw, int arg_type, int size, int align) {
    auto *ap = static_cast<VaList *>(ap_raw);
    size = (size + 7) & ~7;
    align = (align + 7) & ~7;
    switch (static_cast<VaArgType>(arg_type)) {
        case kGenReg:
            if (ap->gp_offset + static_cast<unsigned>(size) <= 48u) {
                ap->gp_offset += static_cast<unsigned>(size);
                return ap->reg_save_area + ap->gp_offset - size;
            }
            break;
        case kFloatReg:
            if (ap->fp_offset < 128u + 48u) {
                ap->fp_offset += 16;
                if (size == 8) {
                    return ap->reg_save_area + ap->fp_offset - 16;
                }
                if (ap->fp_offset < 128u + 48u) {
                    std::memcpy(ap->reg_save_area + ap->fp_offset - 8, ap->reg_save_area + ap->fp_offset, 8);
                    ap->fp_offset += 16;
                    return ap->reg_save_area + ap->fp_offset - 32;
                }
            }
            break;
        case kStack:
            break;
        default:
            std::abort();
    }
    ap->overflow_arg_area += size;
    ap->overflow_arg_area =
            reinterpret_cast<char *>((reinterpret_cast<long long>(ap->overflow_arg_area + align - 1)) & -static_cast<long long>(align));
    return ap->overflow_arg_area - size;
}

#endif

// TinyCC declares these as externals (tccdefs.h __BUILTIN_EXTERN). Do not name
// the host functions __builtin_clz* — that would shadow the compiler intrinsic.
extern "C" int fakelua_tcc_builtin_clzll(unsigned long long x) {
    if (x == 0) {
        return 64;
    }
    return __builtin_clzll(x);
}

extern "C" int fakelua_tcc_builtin_clzl(unsigned long x) {
    if (x == 0) {
        return static_cast<int>(sizeof(long) * 8);
    }
    return __builtin_clzl(x);
}

extern "C" int fakelua_tcc_builtin_clz(unsigned int x) {
    if (x == 0) {
        return 32;
    }
    return __builtin_clz(x);
}
