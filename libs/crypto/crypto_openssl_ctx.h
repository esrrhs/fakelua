#pragma once

// Thread-local OpenSSL 3 libctx helpers that must live in the same linkage unit
// as crypto AES/digest (the crypto plugin / static module). unit_tests may also
// link OpenSSL for direct API calls; with FAKELUA_DYNAMIC_EXTERNAL_MODULES and
// statically linked OpenSSL those are two separate copies, so OSSL_LIB_CTX_*
// called from the test binary cannot affect crypto::AesEncryptEcb etc.

#include <openssl/opensslv.h>

#if OPENSSL_VERSION_MAJOR >= 3

#include <openssl/crypto.h>

namespace fakelua::crypto {

// Force the thread-default libctx to demand a nonexistent provider so algorithm
// fetches fail. Restores the previous default on destruction.
class UnavailableProviderGuard {
public:
    UnavailableProviderGuard();
    ~UnavailableProviderGuard();

    UnavailableProviderGuard(const UnavailableProviderGuard &) = delete;
    UnavailableProviderGuard &operator=(const UnavailableProviderGuard &) = delete;

    [[nodiscard]] bool ok() const {
        return ok_;
    }

private:
    OSSL_LIB_CTX *owned_ = nullptr;
    OSSL_LIB_CTX *previous_ = nullptr;
    bool ok_ = false;
};

}// namespace fakelua::crypto

#endif
