#include "services/wallet/Ed25519Verifier.h"

#include "core/logging/Logger.h"
#include "services/wallet/Base58.h"

#include <QByteArray>

extern "C" {
#include "ed25519.h"
}

#include <cstring>

namespace fincept::wallet {

QByteArray Ed25519Verifier::decode_base58(const QString& s) noexcept {
    return base58_decode(s);
}

QString Ed25519Verifier::encode_base58(const QByteArray& bytes) {
    return base58_encode(bytes);
}

bool Ed25519Verifier::verify(const QString& pubkey_b58, const QByteArray& message,
                             const QString& signature_b58) noexcept {
    const QByteArray pubkey = decode_base58(pubkey_b58);
    if (pubkey.size() != 32) {
        LOG_WARN("WalletVerify", "Invalid pubkey length: " + QString::number(pubkey.size()));
        return false;
    }
    const QByteArray signature = decode_base58(signature_b58);
    if (signature.size() != 64) {
        LOG_WARN("WalletVerify", "Invalid signature length: " + QString::number(signature.size()));
        return false;
    }
    if (message.isEmpty()) {
        return false;
    }

    const int ok = ::ed25519_verify(reinterpret_cast<const unsigned char*>(signature.constData()),
                                    reinterpret_cast<const unsigned char*>(message.constData()),
                                    static_cast<size_t>(message.size()),
                                    reinterpret_cast<const unsigned char*>(pubkey.constData()));
    return ok == 1;
}

} // namespace fincept::wallet
