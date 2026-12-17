#include "crypto/crypto_openssl_ctx.h"

#if OPENSSL_VERSION_MAJOR >= 3

#include <openssl/err.h>
#include <openssl/evp.h>

namespace fakelua::crypto {

UnavailableProviderGuard::UnavailableProviderGuard() {
    owned_ = OSSL_LIB_CTX_new();
    if (owned_ == nullptr) {
        return;
    }
    if (EVP_set_default_properties(owned_, "provider=fakelua_unavailable") != 1) {
        OSSL_LIB_CTX_free(owned_);
        owned_ = nullptr;
        return;
    }
    previous_ = OSSL_LIB_CTX_set0_default(owned_);
    ok_ = true;
}

UnavailableProviderGuard::~UnavailableProviderGuard() {
    if (!ok_) {
        return;
    }
    OSSL_LIB_CTX_set0_default(previous_);
    OSSL_LIB_CTX_free(owned_);
    owned_ = nullptr;
    previous_ = nullptr;
    ERR_clear_error();
}

}// namespace fakelua::crypto

#endif
