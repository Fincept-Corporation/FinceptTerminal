#include "services/wallet/SwapCheck.h"

#include "services/wallet/Base58.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QMap>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fincept::wallet {

namespace {

struct SwcText {
    Q_DECLARE_TR_FUNCTIONS(SwapCheck)
};

constexpr double kSwcLamports = 1e9;
// What a swap costs beside its amount: the fee of the service that builds it (0.5 % of it), and at most
// the network fee and the deposits (0.002 SOL each) of three accounts it may have to open.
constexpr double kSwcFeeShare = 0.01;
constexpr double kSwcFixedSol = 0.007;

const QLatin1String kSwcSystemProgram("11111111111111111111111111111111");
const QLatin1String kSwcTokenProgram("TokenkegQfeZyiNwAJbNbGKPFXCWuBvf9Ss623VQ5DA");
const QLatin1String kSwcToken2022Program("TokenzQdBNbLqP5VEhdkAS6EPFLC1PHnBqCXEpPxuEb");
const QLatin1String kSwcWrappedSol("So11111111111111111111111111111111111111112");

/// The programs a swap on pump.fun or PumpSwap calls itself, beside the two token programs and the system's.
bool swc_known_program(const QString& program) {
    static const QStringList kKnown = {
        QStringLiteral("6EF8rrecthR5Dkzon8Nwu78hRvfCKubJ14M5uBEwF6P"),  // pump.fun
        QStringLiteral("pAMMBay6oceH9fJKBRHGP5D4bD4sWpmSwMn52FMfXEA"),  // PumpSwap
        QStringLiteral("ATokenGPvbdGVxr1b2hvZbsiqW5xWH25efTNsLJA8knL"), // opens token accounts
        QStringLiteral("ComputeBudget111111111111111111111111111111"),  // sets the priority fee
    };
    return kKnown.contains(program);
}

struct SwcInstruction {
    int program = 0; ///< index of its account
    QByteArray data;
};

/// The parts of a transaction message the check needs.
struct SwcMessage {
    int signatures = 0;
    QStringList keys; ///< the accounts named in the message itself, base58
    QVector<SwcInstruction> instructions;
};

/// Reads the bytes of a transaction in order; anything out of range makes it invalid for good.
class SwcReader {
  public:
    explicit SwcReader(const QByteArray& bytes) : bytes_(bytes) {}

    int byte() {
        const QByteArray b = take(1);
        return b.isEmpty() ? 0 : static_cast<unsigned char>(b[0]);
    }
    /// Solana's "compact-u16": seven bits a byte, at most three bytes.
    int length() {
        int value = 0;
        for (int shift = 0; shift <= 14; shift += 7) {
            const int b = byte();
            value |= (b & 0x7f) << shift;
            if (!(b & 0x80))
                return value;
        }
        valid_ = false;
        return 0;
    }
    QByteArray take(int n) {
        if (!valid_ || n < 0 || n > bytes_.size() - at_) {
            valid_ = false;
            return {};
        }
        at_ += n;
        return bytes_.mid(at_ - n, n);
    }
    bool valid() const { return valid_; }

  private:
    QByteArray bytes_;
    qsizetype at_ = 0;
    bool valid_ = true;
};

std::optional<SwcMessage> swc_parse(const QString& tx_base64) {
    const auto decoded = QByteArray::fromBase64Encoding(tx_base64.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded)
        return std::nullopt;
    SwcReader in(*decoded);
    in.take(64 * in.length()); // the signatures, not there yet
    SwcMessage m;
    m.signatures = in.byte();
    if (m.signatures & 0x80) { // a versioned message
        if (m.signatures != 0x80)
            return std::nullopt;
        m.signatures = in.byte();
    }
    in.take(2);
    const int keys = in.length();
    for (int i = 0; i < keys && in.valid(); ++i)
        m.keys << base58_encode(in.take(32));
    in.take(32); // the recent blockhash
    const int instructions = in.length();
    for (int i = 0; i < instructions && in.valid(); ++i) {
        SwcInstruction one;
        one.program = in.byte();
        in.take(in.length()); // its accounts
        one.data = in.take(in.length());
        m.instructions.append(one);
    }
    if (!in.valid() || m.keys.isEmpty())
        return std::nullopt;
    return m;
}

bool swc_token_program(const QString& program) {
    return program == kSwcTokenProgram || program == kSwcToken2022Program;
}

/// Whether the data of a token instruction gives somebody a right over an account: Approve, SetAuthority,
/// ApproveChecked, alone or inside a Batch.
bool swc_gives_rights(const QByteArray& data) {
    constexpr int kBatch = 255;
    const int kind = data.isEmpty() ? -1 : static_cast<unsigned char>(data[0]);
    if (kind != kBatch)
        return kind == 4 || kind == 6 || kind == 13;
    SwcReader in(data.mid(1)); // per instruction: the number of its accounts, the length of its data, its data
    for (qsizetype left = data.size() - 1; left > 0 && in.valid();) {
        in.take(1);
        const int n = in.byte();
        const QByteArray one = in.take(n);
        if (!one.isEmpty() && static_cast<unsigned char>(one[0]) != kBatch && swc_gives_rights(one))
            return true;
        left -= 2 + n;
    }
    return false;
}

/// The same of an instruction that the node has put into words.
bool swc_gives_rights(const QJsonObject& parsed) {
    const QString kind = parsed.value(QLatin1String("type")).toString();
    if (kind.startsWith(QLatin1String("approve")) || kind == QLatin1String("setAuthority"))
        return true;
    if (kind == QLatin1String("batch"))
        for (const QJsonValue& v :
             parsed.value(QLatin1String("info")).toObject().value(QLatin1String("instructions")).toArray())
            if (swc_gives_rights(v.toObject()))
                return true;
    return false;
}

/// The wallet's tokens per mint; nothing when an entry does not say whose it is or how much.
std::optional<QMap<QString, double>> swc_tokens(const QJsonValue& balances, const QString& wallet) {
    if (!balances.isArray())
        return std::nullopt;
    QMap<QString, double> out;
    for (const QJsonValue& v : balances.toArray()) {
        const QJsonObject o = v.toObject();
        const QJsonObject amount = o.value(QLatin1String("uiTokenAmount")).toObject();
        const QJsonValue decimals = amount.value(QLatin1String("decimals"));
        const QString owner = o.value(QLatin1String("owner")).toString();
        bool number = false;
        const double units = amount.value(QLatin1String("amount")).toString().toDouble(&number);
        if (owner.isEmpty() || !number || !decimals.isDouble())
            return std::nullopt;
        if (owner == wallet)
            out[o.value(QLatin1String("mint")).toString()] += units / std::pow(10.0, decimals.toInt());
    }
    return out;
}

QString swc_number(double v) {
    return QString::number(v, 'f', 6);
}

/// What is wrong with the amounts, or nothing.
QString swc_wrong_amount(const SwapOrder& order, double sol_change, double token_change) {
    const double paid = order.buy ? -sol_change : -token_change;
    const double got = order.buy ? token_change : sol_change;
    if (order.buy) {
        const double most = order.amount * (1.0 + order.slippage_pct / 100.0 + kSwcFeeShare) + kSwcFixedSol;
        if (paid > most || paid < 0.5 * order.amount)
            return SwcText::tr("it takes %1 SOL, and you typed %2").arg(swc_number(paid), swc_number(order.amount));
    } else if (std::fabs(paid - order.amount) > std::max(1e-6 * order.amount, 2e-6)) {
        return SwcText::tr("it takes %1 of the token, and you typed %2")
            .arg(swc_number(paid), swc_number(order.amount));
    }
    if (got <= 0.0)
        return SwcText::tr("you would get nothing for it");
    if (got + (order.buy ? 0.0 : kSwcFixedSol) < 0.5 * order.expected)
        return SwcText::tr("you would get %1 for it, less than half of the %2 that the price on the screen gives")
            .arg(swc_number(got), swc_number(order.expected));
    return {};
}

} // namespace

SwapCheck check_swap(const QString& tx_base64, const QJsonObject& simulation, const SwapOrder& order) {
    SwapCheck out;
    const auto differs = [&out](const QString& reason) {
        out.verdict = SwapCheck::Verdict::Differs;
        out.reason = reason;
        return out;
    };
    const auto message = swc_parse(tx_base64);
    if (!message) {
        out.reason = SwcText::tr("the transaction has a format this terminal cannot read");
        return out;
    }
    if (message->signatures != 1 || message->keys.first() != order.wallet)
        return differs(SwcText::tr("it does not want your signature alone"));

    // All accounts, in the order in which the balances and the inner instructions count them.
    QStringList keys = message->keys;
    const QJsonObject loaded = simulation.value(QLatin1String("loadedAddresses")).toObject();
    for (const QLatin1String part : {QLatin1String("writable"), QLatin1String("readonly")})
        for (const QJsonValue& v : loaded.value(part).toArray())
            keys << v.toString();

    // ── Rights and programs ──
    QString not_seen; // the first thing that could not be looked into
    const QString rights = SwcText::tr("it gives somebody else a right over your tokens");
    for (const SwcInstruction& one : message->instructions) {
        const QString program = keys.value(one.program);
        if (swc_token_program(program)) {
            if (swc_gives_rights(one.data))
                return differs(rights);
        } else if (program == kSwcSystemProgram) {
            // To create an account (0, 3) and to send SOL (2) are the only things a swap needs of it.
            const int kind = one.data.isEmpty() ? -1 : static_cast<unsigned char>(one.data[0]);
            if (kind != 0 && kind != 2 && kind != 3 && not_seen.isEmpty())
                not_seen = SwcText::tr("it does more with your wallet than a swap needs");
        } else if (!swc_known_program(program) && not_seen.isEmpty()) {
            not_seen = SwcText::tr("it calls a program that this terminal does not know (%1)").arg(program);
        }
    }
    const QJsonValue inner = simulation.value(QLatin1String("innerInstructions"));
    for (const QJsonValue& group : inner.toArray()) {
        for (const QJsonValue& v : group.toObject().value(QLatin1String("instructions")).toArray()) {
            const QJsonObject one = v.toObject();
            // Some nodes name the program, others count it.
            const QString program = one.contains(QLatin1String("programId"))
                                        ? one.value(QLatin1String("programId")).toString()
                                        : keys.value(one.value(QLatin1String("programIdIndex")).toInt(-1));
            if (swc_token_program(program) &&
                (swc_gives_rights(one.value(QLatin1String("parsed")).toObject()) ||
                 swc_gives_rights(base58_decode(one.value(QLatin1String("data")).toString()))))
                return differs(rights);
        }
    }
    const QString owner =
        simulation.value(QLatin1String("accounts")).toArray().at(0).toObject().value(QLatin1String("owner")).toString();
    if (!owner.isEmpty() && owner != kSwcSystemProgram)
        return differs(SwcText::tr("it hands your wallet over to a program"));
    if ((owner.isEmpty() || !inner.isArray()) && not_seen.isEmpty())
        not_seen = SwcText::tr("this RPC server does not report what it does inside");

    // ── Money ──
    const QJsonArray sol_before = simulation.value(QLatin1String("preBalances")).toArray();
    const QJsonArray sol_after = simulation.value(QLatin1String("postBalances")).toArray();
    const auto before = swc_tokens(simulation.value(QLatin1String("preTokenBalances")), order.wallet);
    const auto after = swc_tokens(simulation.value(QLatin1String("postTokenBalances")), order.wallet);
    if (sol_before.size() == keys.size() && sol_after.size() == keys.size() && sol_before.at(0).isDouble() &&
        sol_after.at(0).isDouble() && before && after) {
        const auto change = [&before, &after](const QString& mint) { return after->value(mint) - before->value(mint); };
        out.amounts_known = true;
        out.sol_change =
            (sol_after.at(0).toDouble() - sol_before.at(0).toDouble()) / kSwcLamports + change(kSwcWrappedSol);
        out.token_change = change(order.token_mint);
        for (auto it = before->cbegin(); it != before->cend(); ++it)
            if (it.key() != kSwcWrappedSol && it.key() != order.token_mint && change(it.key()) < 0.0)
                return differs(SwcText::tr("it also takes %1 of another token of yours (%2)")
                                   .arg(swc_number(-change(it.key())), it.key()));
        const QString wrong = swc_wrong_amount(order, out.sol_change, out.token_change);
        if (!wrong.isEmpty())
            return differs(wrong);
    } else if (not_seen.isEmpty()) {
        not_seen = SwcText::tr("this RPC server does not report the balances after it");
    }

    out.reason = not_seen;
    out.verdict = not_seen.isEmpty() ? SwapCheck::Verdict::Matches : SwapCheck::Verdict::CannotTell;
    return out;
}

} // namespace fincept::wallet
