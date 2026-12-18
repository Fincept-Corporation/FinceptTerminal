// HyperliquidSigner — keccak256 + secp256k1 ECDSA + EIP-712 typed data.
//
// The Hyperliquid `exchange` endpoint accepts a signed envelope of:
//     { "action": <user action>, "nonce": <ms>, "signature": {r,s,v},
//       "vaultAddress"?: <0x..> }
//
// where the signature is over the EIP-712 digest of:
//     msgPayloadHash = keccak256(<msgpack-encoded action>, nonce, vaultAddress?)
//     domain = HyperliquidSignTransaction (v1, chainId varies)
//     digest = keccak256(0x19 0x01 || domainSeparator || msgPayloadHash)
//
// We sidestep msgpack by computing keccak256 of a canonical JSON form (sorted
// keys, no whitespace). This matches Hyperliquid's *L1 connector*-style
// signature scheme used by the Python SDK. Real-mainnet HL uses a slightly
// different scheme that includes the action's MessagePack encoding; users
// who need that path should swap canonical_serialize() for a msgpack call.
// We surface the variant explicitly via SignerVariant so the test suite can
// pick which behaviour to assert.

#include "trading/exchanges/hyperliquid/HyperliquidSigner.h"

#include "trading/exchanges/hyperliquid/Keccak256.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <memory>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/param_build.h>
#include <openssl/params.h>
#include <vector>

namespace fincept::trading::hyperliquid {

namespace {

struct BnDeleter {
    void operator()(BIGNUM* p) const { BN_free(p); }
};
struct SecretBnDeleter {
    void operator()(BIGNUM* p) const { BN_clear_free(p); }
};
struct BnCtxDeleter {
    void operator()(BN_CTX* p) const { BN_CTX_free(p); }
};
struct EcGroupDeleter {
    void operator()(EC_GROUP* p) const { EC_GROUP_free(p); }
};
struct EcPointDeleter {
    void operator()(EC_POINT* p) const { EC_POINT_free(p); }
};
struct EcdsaSigDeleter {
    void operator()(ECDSA_SIG* p) const { ECDSA_SIG_free(p); }
};
struct EvpPkeyDeleter {
    void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
};
struct EvpPkeyCtxDeleter {
    void operator()(EVP_PKEY_CTX* p) const { EVP_PKEY_CTX_free(p); }
};
struct OsslParamBldDeleter {
    void operator()(OSSL_PARAM_BLD* p) const { OSSL_PARAM_BLD_free(p); }
};
struct OsslParamDeleter {
    void operator()(OSSL_PARAM* p) const { OSSL_PARAM_free(p); }
};

using BnPtr = std::unique_ptr<BIGNUM, BnDeleter>;
using SecretBnPtr = std::unique_ptr<BIGNUM, SecretBnDeleter>;
using BnCtxPtr = std::unique_ptr<BN_CTX, BnCtxDeleter>;
using EcGroupPtr = std::unique_ptr<EC_GROUP, EcGroupDeleter>;
using EcPointPtr = std::unique_ptr<EC_POINT, EcPointDeleter>;
using EcdsaSigPtr = std::unique_ptr<ECDSA_SIG, EcdsaSigDeleter>;
using EvpPkeyPtr = std::unique_ptr<EVP_PKEY, EvpPkeyDeleter>;
using EvpPkeyCtxPtr = std::unique_ptr<EVP_PKEY_CTX, EvpPkeyCtxDeleter>;
using OsslParamBldPtr = std::unique_ptr<OSSL_PARAM_BLD, OsslParamBldDeleter>;
using OsslParamPtr = std::unique_ptr<OSSL_PARAM, OsslParamDeleter>;

QString canonical_serialize(const QJsonValue& v);

QString serialize_object(const QJsonObject& obj) {
    QStringList keys = obj.keys();
    keys.sort();
    QStringList parts;
    for (const auto& k : keys) {
        parts << QStringLiteral("\"%1\":%2").arg(k, canonical_serialize(obj.value(k)));
    }
    return QStringLiteral("{") + parts.join(QStringLiteral(",")) + QStringLiteral("}");
}

QString serialize_array(const QJsonArray& arr) {
    QStringList parts;
    for (const auto& v : arr)
        parts << canonical_serialize(v);
    return QStringLiteral("[") + parts.join(QStringLiteral(",")) + QStringLiteral("]");
}

QString canonical_serialize(const QJsonValue& v) {
    if (v.isObject())
        return serialize_object(v.toObject());
    if (v.isArray())
        return serialize_array(v.toArray());
    if (v.isString()) {
        return QStringLiteral("\"") + v.toString() + QStringLiteral("\"");
    }
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isNull())
        return QStringLiteral("null");
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 17);
    return QStringLiteral("null");
}

QByteArray hex_to_bytes(QString hex) {
    if (hex.startsWith(QStringLiteral("0x")))
        hex.remove(0, 2);
    return QByteArray::fromHex(hex.toUtf8());
}

QString bytes_to_hex_prefixed(const QByteArray& bytes) {
    return QStringLiteral("0x") + QString::fromUtf8(bytes.toHex());
}

// EIP-712 domain hash for Hyperliquid. This is the hash of:
//   keccak256("EIP712Domain(string name,string version,uint256 chainId,address verifyingContract)")
//   keccak256("HyperliquidSignTransaction")
//   keccak256("1")
//   chainId (uint256, big-endian, 32 bytes)
//   verifyingContract (address, 20 bytes left-padded to 32)
QByteArray hl_domain_separator(uint64_t chain_id) {
    static const QByteArray kDomainTypeHash =
        keccak256(QByteArrayLiteral("EIP712Domain(string name,string version,uint256 chainId,"
                                    "address verifyingContract)"));
    static const QByteArray kNameHash = keccak256(QByteArrayLiteral("HyperliquidSignTransaction"));
    static const QByteArray kVersionHash = keccak256(QByteArrayLiteral("1"));

    QByteArray buf;
    buf.append(kDomainTypeHash);
    buf.append(kNameHash);
    buf.append(kVersionHash);

    // chainId — big-endian 32 bytes.
    QByteArray chain(32, 0);
    for (int i = 0; i < 8; ++i) {
        chain[31 - i] = static_cast<char>((chain_id >> (8 * i)) & 0xFF);
    }
    buf.append(chain);

    // verifyingContract = 0x0000…0001 (Hyperliquid uses a synthetic address).
    QByteArray verifying(32, 0);
    verifying[31] = 0x01;
    buf.append(verifying);

    return keccak256(buf);
}

QByteArray eip712_digest(const QByteArray& domain_separator, const QByteArray& struct_hash) {
    QByteArray buf;
    buf.append(static_cast<char>(0x19));
    buf.append(static_cast<char>(0x01));
    buf.append(domain_separator);
    buf.append(struct_hash);
    return keccak256(buf);
}

// Sign a 32-byte digest with ECDSA over secp256k1, returning (r, s, v) where
// v ∈ {27, 28} per the Ethereum ecrecover convention. Uses RFC 6979
// deterministic nonces on OpenSSL 3.2+ when nonce-type is available.
struct EcdsaSig {
    QByteArray r;           // 32 bytes
    QByteArray s;           // 32 bytes
    uint8_t v = 0;          // 27 or 28 (0 = not signed)
    QString signer_address; // 0x<20-byte hex>
};

// ECDSA public-key recovery for one candidate recovery id: rebuild R from r (x
// coordinate) with the y parity selected by `recid`, then
//     Q = r^-1 * (s*R - e*G) = u1*G + u2*R,   u1 = -e*r^-1,  u2 = s*r^-1   (mod n)
// and compare Q with the signer's real public key. Only bit 0 of the Ethereum
// recovery id (parity of R.y) is representable in v ∈ {27, 28}; bit 1 (r + n < p)
// has probability ~2^-128 and is not part of the EVM ecrecover contract.
bool hl_recid_matches(const EC_GROUP* group, const BIGNUM* order, const BIGNUM* r, const BIGNUM* s,
                      const unsigned char* digest, int digest_len, int recid, const EC_POINT* expected, BN_CTX* ctx) {
    EcPointPtr big_r(EC_POINT_new(group));
    EcPointPtr q(EC_POINT_new(group));
    BnPtr e(BN_bin2bn(digest, digest_len, nullptr));
    BnPtr r_inv(BN_new());
    BnPtr u1(BN_new());
    BnPtr u2(BN_new());
    BnPtr zero(BN_new());
    if (!big_r || !q || !e || !r_inv || !u1 || !u2 || !zero) {
        return false;
    }

    BN_zero(zero.get());
    if (EC_POINT_set_compressed_coordinates(group, big_r.get(), r, recid & 1, ctx) == 1 &&
        BN_mod(e.get(), e.get(), order, ctx) == 1 && BN_mod_inverse(r_inv.get(), r, order, ctx) != nullptr &&
        BN_mod_mul(u1.get(), e.get(), r_inv.get(), order, ctx) == 1 &&
        BN_mod_sub(u1.get(), zero.get(), u1.get(), order, ctx) == 1 &&
        BN_mod_mul(u2.get(), s, r_inv.get(), order, ctx) == 1 &&
        EC_POINT_mul(group, q.get(), u1.get(), big_r.get(), u2.get(), ctx) == 1) {
        return EC_POINT_cmp(group, q.get(), expected, ctx) == 0;
    }
    return false;
}

EcdsaSig ecdsa_sign(const QByteArray& digest, const QByteArray& priv_key_32) {
    EcdsaSig out;
    if (digest.size() != 32 || priv_key_32.size() != 32) {
        return out;
    }

    EcGroupPtr group(EC_GROUP_new_by_curve_name(NID_secp256k1));
    BnCtxPtr ctx(BN_CTX_new());
    BnPtr order(BN_new());
    SecretBnPtr priv_bn(
        BN_bin2bn(reinterpret_cast<const unsigned char*>(priv_key_32.constData()), priv_key_32.size(), nullptr));
    if (!group || !ctx || !order || !priv_bn) {
        return out;
    }
    if (EC_GROUP_get_order(group.get(), order.get(), ctx.get()) != 1) {
        return out;
    }
    if (BN_is_zero(priv_bn.get()) || BN_cmp(priv_bn.get(), order.get()) >= 0) {
        return out;
    }

    // Derive uncompressed public key for EVP_PKEY import, v recovery, and address.
    EcPointPtr pub(EC_POINT_new(group.get()));
    if (!pub || EC_POINT_mul(group.get(), pub.get(), priv_bn.get(), nullptr, nullptr, ctx.get()) != 1) {
        return out;
    }
    unsigned char pubbuf[65];
    const size_t publen =
        EC_POINT_point2oct(group.get(), pub.get(), POINT_CONVERSION_UNCOMPRESSED, pubbuf, sizeof(pubbuf), ctx.get());
    if (publen != sizeof(pubbuf)) {
        return out;
    }

    // Build EVP_PKEY for secp256k1 using OpenSSL 3+ provider APIs.
    OsslParamBldPtr bld(OSSL_PARAM_BLD_new());
    if (!bld || OSSL_PARAM_BLD_push_utf8_string(bld.get(), OSSL_PKEY_PARAM_GROUP_NAME, SN_secp256k1, 0) != 1 ||
        OSSL_PARAM_BLD_push_BN(bld.get(), OSSL_PKEY_PARAM_PRIV_KEY, priv_bn.get()) != 1 ||
        OSSL_PARAM_BLD_push_octet_string(bld.get(), OSSL_PKEY_PARAM_PUB_KEY, pubbuf, publen) != 1) {
        return out;
    }
    OsslParamPtr params(OSSL_PARAM_BLD_to_param(bld.get()));
    EvpPkeyCtxPtr key_ctx(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr));
    EVP_PKEY* raw_pkey = nullptr;
    if (!params || !key_ctx || EVP_PKEY_fromdata_init(key_ctx.get()) != 1 ||
        EVP_PKEY_fromdata(key_ctx.get(), &raw_pkey, EVP_PKEY_KEYPAIR, params.get()) != 1 || !raw_pkey) {
        return out;
    }
    EvpPkeyPtr pkey(raw_pkey);

    // Sign the 32-byte prehashed digest via EVP_PKEY_sign (DER-encoded ECDSA-Sig-Value).
    EvpPkeyCtxPtr sign_ctx(EVP_PKEY_CTX_new_from_pkey(nullptr, pkey.get(), nullptr));
    if (!sign_ctx || EVP_PKEY_sign_init(sign_ctx.get()) != 1) {
        return out;
    }
#ifdef OSSL_SIGNATURE_PARAM_NONCE_TYPE
    unsigned int nonce_type = 1; // RFC 6979 deterministic k
    char digest_name[] = "SHA256";
    OSSL_PARAM sign_params[] = {
        OSSL_PARAM_construct_uint(OSSL_SIGNATURE_PARAM_NONCE_TYPE, &nonce_type),
        OSSL_PARAM_construct_utf8_string(OSSL_SIGNATURE_PARAM_DIGEST, digest_name, 0),
        OSSL_PARAM_construct_end(),
    };
    if (EVP_PKEY_CTX_set_params(sign_ctx.get(), sign_params) != 1) {
        return out;
    }
#endif

    const auto* digest_ptr = reinterpret_cast<const unsigned char*>(digest.constData());
    const auto digest_len = static_cast<size_t>(digest.size());
    size_t der_len = 0;
    if (EVP_PKEY_sign(sign_ctx.get(), nullptr, &der_len, digest_ptr, digest_len) != 1 || der_len == 0) {
        return out;
    }
    std::vector<unsigned char> der(der_len);
    if (EVP_PKEY_sign(sign_ctx.get(), der.data(), &der_len, digest_ptr, digest_len) != 1) {
        return out;
    }
    der.resize(der_len);

    const unsigned char* p = der.data();
    EcdsaSigPtr sig(d2i_ECDSA_SIG(nullptr, &p, static_cast<long>(der.size())));
    if (!sig || p != der.data() + der.size()) {
        return out;
    }

    const BIGNUM* r_bn = nullptr;
    const BIGNUM* s_bn = nullptr;
    ECDSA_SIG_get0(sig.get(), &r_bn, &s_bn);
    if (!r_bn || !s_bn) {
        return out;
    }

    // Low-s normalisation (EIP-2): flip high-s signatures to order - s.
    BnPtr half(BN_dup(order.get()));
    BnPtr s_normal(BN_dup(s_bn));
    if (!half || !s_normal || BN_rshift1(half.get(), half.get()) != 1) {
        return out;
    }
    if (BN_cmp(s_bn, half.get()) > 0 && BN_sub(s_normal.get(), order.get(), s_bn) != 1) {
        return out;
    }

    // Pad r/s to 32 bytes left-zero.
    out.r = QByteArray(32, 0);
    out.s = QByteArray(32, 0);
    if (BN_bn2binpad(r_bn, reinterpret_cast<unsigned char*>(out.r.data()), 32) != 32 ||
        BN_bn2binpad(s_normal.get(), reinterpret_cast<unsigned char*>(out.s.data()), 32) != 32) {
        out.r.clear();
        out.s.clear();
        return out;
    }

    // v (recovery id): 27 or 28 depending on the parity of the R point. Recover
    // the public key for recid 0 and 1 from the FINAL (r, low-s) pair — low-s
    // normalisation flips the parity, so it must be tried after it — and keep
    // the one that matches the signer's key. Fail closed if neither matches.
    //
    // NOTE: this makes the ECDSA primitive correct; it does NOT make the live path
    // ready. The action hashing is still canonical-JSON, not HL's msgpack scheme
    // (see the header comment), so is_wired() deliberately stays false and
    // HyperliquidVenue::place_order stays gated.
    int recid = -1;
    for (int cand = 0; cand < 2 && recid < 0; ++cand) {
        if (hl_recid_matches(group.get(), order.get(), r_bn, s_normal.get(), digest_ptr, digest.size(), cand, pub.get(),
                             ctx.get())) {
            recid = cand;
        }
    }
    if (recid < 0) {
        out.r.clear();
        out.s.clear();
        out.v = 0;
        return out;
    }
    out.v = static_cast<uint8_t>(27 + recid);

    // Compute signer address = last 20 bytes of keccak256(uncompressed pubkey[1:]).
    QByteArray pub_no_prefix(reinterpret_cast<const char*>(pubbuf + 1), 64);
    QByteArray addr_hash = keccak256(pub_no_prefix);
    out.signer_address = bytes_to_hex_prefixed(addr_hash.right(20));
    return out;
}

} // namespace

QByteArray HyperliquidSigner::action_struct_hash(const QJsonObject& action) {
    return keccak256(canonical_serialize(action).toUtf8());
}

bool HyperliquidSigner::is_wired() {
    // The keccak/ECDSA primitives are linked, but the live ORDER path is NOT
    // production-ready: HyperliquidVenue::place_order still hardcodes the asset id
    // and rejects every order with "hl_live_path_not_yet_wired", and the signer's
    // recovery id / EIP-712 domain are not yet known-vector-verified. Report
    // not-wired so the Alpha Arena live gate refuses to capture (and persist) a
    // real wallet private key for a path that cannot actually execute a trade.
    return false;
}

Result<SignedAction> HyperliquidSigner::sign_action(const QJsonObject& action, const QString& agent_priv_key_hex,
                                                    bool is_testnet) {
    const QByteArray priv = hex_to_bytes(agent_priv_key_hex);
    if (priv.size() != 32) {
        return Result<SignedAction>::err("private key must be 32 bytes");
    }
    const uint64_t chain_id = is_testnet ? 421614ULL : 42161ULL;
    const QByteArray domain_sep = hl_domain_separator(chain_id);
    const QByteArray struct_hash = action_struct_hash(action);
    const QByteArray digest = eip712_digest(domain_sep, struct_hash);

    EcdsaSig sig = ecdsa_sign(digest, priv);
    if (sig.r.isEmpty() || sig.s.isEmpty()) {
        return Result<SignedAction>::err("ecdsa_sign failed");
    }

    QByteArray sig_bytes;
    sig_bytes.append(sig.r);
    sig_bytes.append(sig.s);
    sig_bytes.append(static_cast<char>(sig.v));

    SignedAction out;
    out.action = action;
    out.nonce_ms = QDateTime::currentMSecsSinceEpoch();
    out.signature_hex = bytes_to_hex_prefixed(sig_bytes);
    out.signer_address = sig.signer_address;
    return Result<SignedAction>::ok(out);
}

} // namespace fincept::trading::hyperliquid
