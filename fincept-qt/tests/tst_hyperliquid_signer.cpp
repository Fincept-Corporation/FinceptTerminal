// Unit tests for HyperliquidSigner (OpenSSL 3+ EVP_PKEY secp256k1 signing).
//
// Known vectors were computed independently in pure Python (Keccak-256,
// EIP-712 domain/digest, secp256k1 ECDSA with RFC 6979 deterministic nonce and
// EIP-2 low-s normalization). Every signature is also independently verified
// via EVP_PKEY_verify and public-key recovery (ecrecover).

#include "trading/exchanges/hyperliquid/HyperliquidSigner.h"
#include "trading/exchanges/hyperliquid/Keccak256.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QtTest>

#include <cstdint>
#include <memory>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/param_build.h>
#include <openssl/params.h>

using fincept::trading::hyperliquid::HyperliquidSigner;
using fincept::trading::hyperliquid::keccak256;

namespace {

struct BnDeleter {
    void operator()(BIGNUM* p) const { BN_free(p); }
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
using BnCtxPtr = std::unique_ptr<BN_CTX, BnCtxDeleter>;
using EcGroupPtr = std::unique_ptr<EC_GROUP, EcGroupDeleter>;
using EcPointPtr = std::unique_ptr<EC_POINT, EcPointDeleter>;
using EcdsaSigPtr = std::unique_ptr<ECDSA_SIG, EcdsaSigDeleter>;
using EvpPkeyPtr = std::unique_ptr<EVP_PKEY, EvpPkeyDeleter>;
using EvpPkeyCtxPtr = std::unique_ptr<EVP_PKEY_CTX, EvpPkeyCtxDeleter>;
using OsslParamBldPtr = std::unique_ptr<OSSL_PARAM_BLD, OsslParamBldDeleter>;
using OsslParamPtr = std::unique_ptr<OSSL_PARAM, OsslParamDeleter>;

QByteArray decode_hex(QString hex) {
    if (hex.startsWith(QStringLiteral("0x"))) {
        hex.remove(0, 2);
    }
    return QByteArray::fromHex(hex.toUtf8());
}

QByteArray compute_eip712_digest(const QByteArray& struct_hash, bool is_testnet) {
    const uint64_t chain_id = is_testnet ? 421614ULL : 42161ULL;
    const QByteArray type_hash = keccak256(
        QByteArrayLiteral("EIP712Domain(string name,string version,uint256 chainId,address verifyingContract)"));
    const QByteArray name_hash = keccak256(QByteArrayLiteral("HyperliquidSignTransaction"));
    const QByteArray version_hash = keccak256(QByteArrayLiteral("1"));

    QByteArray domain_buf;
    domain_buf.append(type_hash);
    domain_buf.append(name_hash);
    domain_buf.append(version_hash);
    QByteArray chain(32, 0);
    for (int i = 0; i < 8; ++i) {
        chain[31 - i] = static_cast<char>((chain_id >> (8 * i)) & 0xFF);
    }
    domain_buf.append(chain);
    QByteArray verifying(32, 0);
    verifying[31] = 0x01;
    domain_buf.append(verifying);

    QByteArray digest_buf;
    digest_buf.append(static_cast<char>(0x19));
    digest_buf.append(static_cast<char>(0x01));
    digest_buf.append(keccak256(domain_buf));
    digest_buf.append(struct_hash);
    return keccak256(digest_buf);
}

QString recover_address(const QByteArray& digest, const QByteArray& r_bytes, const QByteArray& s_bytes, uint8_t v,
                        unsigned char out_pub65[65]) {
    if ((v != 27 && v != 28) || digest.size() != 32 || r_bytes.size() != 32 || s_bytes.size() != 32) {
        return {};
    }
    const int recid = v - 27;

    EcGroupPtr group(EC_GROUP_new_by_curve_name(NID_secp256k1));
    BnCtxPtr ctx(BN_CTX_new());
    BnPtr order(BN_new());
    BnPtr r(BN_bin2bn(reinterpret_cast<const unsigned char*>(r_bytes.constData()), 32, nullptr));
    BnPtr s(BN_bin2bn(reinterpret_cast<const unsigned char*>(s_bytes.constData()), 32, nullptr));
    BnPtr e(BN_bin2bn(reinterpret_cast<const unsigned char*>(digest.constData()), 32, nullptr));
    BnPtr r_inv(BN_new());
    BnPtr u1(BN_new());
    BnPtr u2(BN_new());
    BnPtr zero(BN_new());
    if (!group || !ctx || !order || !r || !s || !e || !r_inv || !u1 || !u2 || !zero) {
        return {};
    }
    if (EC_GROUP_get_order(group.get(), order.get(), ctx.get()) != 1) {
        return {};
    }
    BN_zero(zero.get());

    EcPointPtr big_r(EC_POINT_new(group.get()));
    EcPointPtr q(EC_POINT_new(group.get()));
    if (!big_r || !q || EC_POINT_set_compressed_coordinates(group.get(), big_r.get(), r.get(), recid, ctx.get()) != 1 ||
        BN_mod(e.get(), e.get(), order.get(), ctx.get()) != 1 ||
        BN_mod_inverse(r_inv.get(), r.get(), order.get(), ctx.get()) == nullptr ||
        BN_mod_mul(u1.get(), e.get(), r_inv.get(), order.get(), ctx.get()) != 1 ||
        BN_mod_sub(u1.get(), zero.get(), u1.get(), order.get(), ctx.get()) != 1 ||
        BN_mod_mul(u2.get(), s.get(), r_inv.get(), order.get(), ctx.get()) != 1 ||
        EC_POINT_mul(group.get(), q.get(), u1.get(), big_r.get(), u2.get(), ctx.get()) != 1) {
        return {};
    }

    if (EC_POINT_point2oct(group.get(), q.get(), POINT_CONVERSION_UNCOMPRESSED, out_pub65, 65, ctx.get()) != 65) {
        return {};
    }
    const QByteArray addr = keccak256(QByteArray(reinterpret_cast<const char*>(out_pub65 + 1), 64)).right(20);
    return QStringLiteral("0x") + QString::fromUtf8(addr.toHex());
}

bool verify_evp_signature(const QByteArray& digest, const QByteArray& r_bytes, const QByteArray& s_bytes,
                          const unsigned char pub65[65]) {
    OsslParamBldPtr bld(OSSL_PARAM_BLD_new());
    if (!bld || OSSL_PARAM_BLD_push_utf8_string(bld.get(), OSSL_PKEY_PARAM_GROUP_NAME, SN_secp256k1, 0) != 1 ||
        OSSL_PARAM_BLD_push_octet_string(bld.get(), OSSL_PKEY_PARAM_PUB_KEY, pub65, 65) != 1) {
        return false;
    }
    OsslParamPtr params(OSSL_PARAM_BLD_to_param(bld.get()));
    EvpPkeyCtxPtr key_ctx(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr));
    EVP_PKEY* raw_pkey = nullptr;
    if (!params || !key_ctx || EVP_PKEY_fromdata_init(key_ctx.get()) != 1 ||
        EVP_PKEY_fromdata(key_ctx.get(), &raw_pkey, EVP_PKEY_PUBLIC_KEY, params.get()) != 1 || !raw_pkey) {
        return false;
    }
    EvpPkeyPtr pkey(raw_pkey);

    EcdsaSigPtr sig(ECDSA_SIG_new());
    BnPtr r(BN_bin2bn(reinterpret_cast<const unsigned char*>(r_bytes.constData()), 32, nullptr));
    BnPtr s(BN_bin2bn(reinterpret_cast<const unsigned char*>(s_bytes.constData()), 32, nullptr));
    if (!sig || !r || !s || ECDSA_SIG_set0(sig.get(), r.get(), s.get()) != 1) {
        return false;
    }
    (void)r.release();
    (void)s.release();

    const int der_len = i2d_ECDSA_SIG(sig.get(), nullptr);
    if (der_len <= 0) {
        return false;
    }
    QByteArray der(der_len, 0);
    unsigned char* p = reinterpret_cast<unsigned char*>(der.data());
    if (i2d_ECDSA_SIG(sig.get(), &p) != der_len) {
        return false;
    }

    EvpPkeyCtxPtr vctx(EVP_PKEY_CTX_new_from_pkey(nullptr, pkey.get(), nullptr));
    if (!vctx || EVP_PKEY_verify_init(vctx.get()) != 1) {
        return false;
    }
    return EVP_PKEY_verify(vctx.get(), reinterpret_cast<const unsigned char*>(der.constData()),
                           static_cast<size_t>(der.size()), reinterpret_cast<const unsigned char*>(digest.constData()),
                           static_cast<size_t>(digest.size())) == 1;
}

bool is_low_s(const QByteArray& r_bytes, const QByteArray& s_bytes) {
    EcGroupPtr group(EC_GROUP_new_by_curve_name(NID_secp256k1));
    BnCtxPtr ctx(BN_CTX_new());
    BnPtr order(BN_new());
    BnPtr half(BN_new());
    BnPtr r(BN_bin2bn(reinterpret_cast<const unsigned char*>(r_bytes.constData()), 32, nullptr));
    BnPtr s(BN_bin2bn(reinterpret_cast<const unsigned char*>(s_bytes.constData()), 32, nullptr));
    if (!group || !ctx || !order || !half || !r || !s || EC_GROUP_get_order(group.get(), order.get(), ctx.get()) != 1 ||
        BN_rshift1(half.get(), order.get()) != 1) {
        return false;
    }
    return !BN_is_zero(r.get()) && BN_cmp(r.get(), order.get()) < 0 && !BN_is_zero(s.get()) &&
           BN_cmp(s.get(), half.get()) <= 0;
}

QJsonObject sample_order_action() {
    QJsonObject order;
    order.insert(QStringLiteral("a"), 0);
    order.insert(QStringLiteral("b"), true);
    order.insert(QStringLiteral("p"), QStringLiteral("50000"));
    order.insert(QStringLiteral("r"), false);
    order.insert(QStringLiteral("s"), QStringLiteral("0.1"));

    QJsonObject action;
    action.insert(QStringLiteral("type"), QStringLiteral("order"));
    action.insert(QStringLiteral("grouping"), QStringLiteral("na"));
    action.insert(QStringLiteral("orders"), QJsonArray{order});
    return action;
}

} // namespace

class TestHyperliquidSigner : public QObject {
    Q_OBJECT

  private slots:
    void test_is_wired_stays_false() { QVERIFY(!HyperliquidSigner::is_wired()); }

    void test_keccak256_empty_vector() {
        const QByteArray expected =
            QByteArray::fromHex("c5d2460186f7233c927e7db2dcc703c0e500b653ca82273b7bfad8045d85a470");
        QCOMPARE(keccak256(QByteArray{}), expected);
    }

    void test_action_struct_hash_known_vector_and_key_order() {
        const QByteArray expected =
            QByteArray::fromHex("54f98c70d1836193dbb925695b6b9a46cd60a726c54a682ed71bddfbacede47d");
        const QJsonObject a = sample_order_action();
        QCOMPARE(HyperliquidSigner::action_struct_hash(a), expected);

        QJsonObject order_reordered;
        order_reordered.insert(QStringLiteral("s"), QStringLiteral("0.1"));
        order_reordered.insert(QStringLiteral("r"), false);
        order_reordered.insert(QStringLiteral("p"), QStringLiteral("50000"));
        order_reordered.insert(QStringLiteral("b"), true);
        order_reordered.insert(QStringLiteral("a"), 0);

        QJsonObject b;
        b.insert(QStringLiteral("orders"), QJsonArray{order_reordered});
        b.insert(QStringLiteral("type"), QStringLiteral("order"));
        b.insert(QStringLiteral("grouping"), QStringLiteral("na"));
        QCOMPARE(HyperliquidSigner::action_struct_hash(b), expected);
    }

    void test_known_signatures_data() {
        QTest::addColumn<QString>("priv_hex");
        QTest::addColumn<bool>("is_testnet");
        QTest::addColumn<QString>("expected_addr");
        QTest::addColumn<QString>("expected_sig");
        QTest::addColumn<int>("expected_v");

        QTest::newRow("key1_mainnet")
            << QStringLiteral("0x0000000000000000000000000000000000000000000000000000000000000001") << false
            << QStringLiteral("0x7e5f4552091a69125d5dfcb7b8c2659029395bdf")
            << QStringLiteral("0xf56bad8e3e176001be2f64d22f829e0bb13bb7680a0f9b5f32017581e5cb7d2f7106b306b506d7cce60f8a"
                              "10d45082b2931736e9e4514df8ee7abbb16e5467fd1c")
            << 28;
        QTest::newRow("key1_testnet")
            << QStringLiteral("0x0000000000000000000000000000000000000000000000000000000000000001") << true
            << QStringLiteral("0x7e5f4552091a69125d5dfcb7b8c2659029395bdf")
            << QStringLiteral("0xe535095ac725de6cec7e042ee06790d701256f2d106d40f6ba0111f12648d99e0924f1c1f6e5217b8abe9a"
                              "2e8e046478ed247721c6594cce665747c21e66b1c11c")
            << 28;
        QTest::newRow("key2_mainnet")
            << QStringLiteral("0x0000000000000000000000000000000000000000000000000000000000000002") << false
            << QStringLiteral("0x2b5ad5c4795c026514f8317c7a215e218dccd6cf")
            << QStringLiteral("0x810765aaab2aa2d052039118e6bff4863277efe20802912374c75e0b7f46524f45dc34d317c91bb568a242"
                              "84d2a209e44c201598f452c0cadc67ae978ac2d6d31b")
            << 27;
        QTest::newRow("key2_testnet")
            << QStringLiteral("0x0000000000000000000000000000000000000000000000000000000000000002") << true
            << QStringLiteral("0x2b5ad5c4795c026514f8317c7a215e218dccd6cf")
            << QStringLiteral("0x135a6dec8389fa97e4c9ac4cd5381eb3ec996391007dcae1ffd102477dee38260da84878bcd67c8d15a6cc"
                              "584c40219358db0e2bac7faa944b0334ec4f0e1aae1b")
            << 27;
        QTest::newRow("hardhat0_mainnet")
            << QStringLiteral("0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80") << false
            << QStringLiteral("0xf39fd6e51aad88f6f4ce6ab8827279cfffb92266")
            << QStringLiteral("0xc4fa8d2bc5e614a16349d112956ce6befd300a79b52107558fea94f38df59e9a6acd2ebe49c3c0d19fde39"
                              "5f2789c024b4553832468712cf8b87109fafec0a411b")
            << 27;
        QTest::newRow("hardhat0_testnet")
            << QStringLiteral("0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80") << true
            << QStringLiteral("0xf39fd6e51aad88f6f4ce6ab8827279cfffb92266")
            << QStringLiteral("0x7aae6d194c1a546ae5df0b9aecef9675be13763f08d6e47018dde6f4752fd7b8774f724c24572acd479c9b"
                              "6372ec734f7ebda99196a9c7a0e14f856c7db750791c")
            << 28;
    }

    void test_known_signatures() {
        QFETCH(QString, priv_hex);
        QFETCH(bool, is_testnet);
        QFETCH(QString, expected_addr);
        QFETCH(QString, expected_sig);
        QFETCH(int, expected_v);

        const QJsonObject action = sample_order_action();
        const auto res = HyperliquidSigner::sign_action(action, priv_hex, is_testnet);
        QVERIFY2(res.is_ok(), res.is_err() ? res.error().c_str() : "");

        const auto& signed_action = res.value();
        QCOMPARE(signed_action.action, action);
        QVERIFY(signed_action.nonce_ms > 0);
        QCOMPARE(signed_action.signer_address, expected_addr);
        QCOMPARE(signed_action.signature_hex.size(), 132);

        const QByteArray sig_bytes = decode_hex(signed_action.signature_hex);
        QCOMPARE(sig_bytes.size(), 65);
        const QByteArray r = sig_bytes.left(32);
        const QByteArray s = sig_bytes.mid(32, 32);
        const auto v = static_cast<uint8_t>(sig_bytes[64]);

        QVERIFY(is_low_s(r, s));
        QVERIFY(v == 27 || v == 28);

        const QByteArray digest = compute_eip712_digest(HyperliquidSigner::action_struct_hash(action), is_testnet);
        unsigned char pub65[65];
        QCOMPARE(recover_address(digest, r, s, v, pub65), expected_addr);
        QVERIFY(verify_evp_signature(digest, r, s, pub65));

#ifdef OSSL_SIGNATURE_PARAM_NONCE_TYPE
        QCOMPARE(signed_action.signature_hex, expected_sig);
        QCOMPARE(static_cast<int>(v), expected_v);

        const auto res2 = HyperliquidSigner::sign_action(action, priv_hex, is_testnet);
        QVERIFY(res2.is_ok());
        QCOMPARE(res2.value().signature_hex, expected_sig);
#else
        Q_UNUSED(expected_sig);
        Q_UNUSED(expected_v);
#endif
    }

    void test_unprefixed_private_key() {
        const QString priv = QStringLiteral("0000000000000000000000000000000000000000000000000000000000000001");
        const auto res = HyperliquidSigner::sign_action(sample_order_action(), priv, false);
        QVERIFY(res.is_ok());
        QCOMPARE(res.value().signer_address, QStringLiteral("0x7e5f4552091a69125d5dfcb7b8c2659029395bdf"));
    }

    void test_invalid_private_keys() {
        const QJsonObject action = sample_order_action();
        QVERIFY(HyperliquidSigner::sign_action(action, QStringLiteral("0x1234"), false).is_err());
        QVERIFY(HyperliquidSigner::sign_action(
                    action, QStringLiteral("0x0000000000000000000000000000000000000000000000000000000000000000"), false)
                    .is_err());
        // Curve order n (out of valid scalar range [1, n-1]).
        QVERIFY(HyperliquidSigner::sign_action(
                    action, QStringLiteral("0xfffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141"), false)
                    .is_err());
        QVERIFY(HyperliquidSigner::sign_action(
                    action, QStringLiteral("0xffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"), false)
                    .is_err());
    }
};

QTEST_GUILESS_MAIN(TestHyperliquidSigner)
#include "tst_hyperliquid_signer.moc"
