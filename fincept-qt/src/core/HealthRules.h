#pragma once
// HealthRules — what is worth telling the user about the terminal's data, and what can be done about it.
// Pure: HealthMonitor collects the facts, this decides. Tested by tests/tst_health_rules.cpp.

#include <QCoreApplication>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>

namespace fincept {

struct HealthIssue {
    enum class Level {
        Note,    ///< worth knowing for somebody who looks
        Problem, ///< shown in the bottom bar
    };
    /// What helps. HealthMonitor itself never changes anything.
    enum class Fix {
        None,
        RepairPython,
        OpenSettings, ///< `target` = section, `focus` = what in it
        OpenScreen,   ///< `target` = screen id
    };
    QString id;
    Level level = Level::Problem;
    QString what;   ///< "MARKET DATA"
    QString state;  ///< "LIMITED"
    QString title;  ///< a sentence, without a full stop
    QString detail; ///< what it means and what happens next
    Fix fix = Fix::None;
    QString fix_label;
    QString target;
    QString focus;
};

struct HealthFacts {
    QString offline; ///< "No internet connection since 10:42"; empty = online

    QString market_problem; ///< why prices cannot be refreshed; empty = they can
    bool market_limited = false;
    qint64 market_since_ms = 0;
    int prices = 0;            ///< in use
    int old_prices = 0;        ///< of these
    int elsewhere_prices = 0;  ///< of these, from a stand-in
    QString oldest_price;      ///< time of the oldest old one, as text
    bool has_stand_in = false; ///< a broker or a provider with a key could be asked

    struct RefusedKey {
        QString provider;
        QString credential;
        QString said;
    };
    QVector<RefusedKey> refused_keys;

    bool python_damaged = false;
    bool python_repairing = false;
    QString python_problem;

    struct Broker {
        QString name;
        bool expired = false; ///< else: an error
        QString error;
    };
    QVector<Broker> brokers;

    QString backup_problem;
    qint64 now_ms = 0;
};

class HealthRules {
    Q_DECLARE_TR_FUNCTIONS(fincept::HealthRules)
  public:
    /// One failed request is not worth a word.
    static constexpr qint64 kLastsMs = 60'000;

    /// The most important first.
    static QVector<HealthIssue> issues(const HealthFacts& facts);
};

inline QVector<HealthIssue> HealthRules::issues(const HealthFacts& f) {
    using Fix = HealthIssue::Fix;
    using Level = HealthIssue::Level;
    QVector<HealthIssue> out;

    if (!f.offline.isEmpty())
        out.append({QStringLiteral("offline"), Level::Problem, tr("INTERNET"), tr("OFFLINE"), f.offline,
                    tr("What is on screen is what arrived last. The terminal keeps trying and refreshes everything as "
                       "soon as the connection is back. If only the terminal is offline, it may need a proxy."),
                    Fix::OpenSettings, tr("CONNECTION"), QStringLiteral("data_sources"), QStringLiteral("proxyPanel")});

    if (f.python_repairing)
        out.append({QStringLiteral("python"),
                    Level::Note,
                    tr("PYTHON"),
                    tr("IN REPAIR"),
                    tr("The Python environment is being repaired"),
                    tr("Prices, charts and analytics come back by themselves when it is done."),
                    Fix::None,
                    {},
                    {},
                    {}});
    else if (f.python_damaged)
        out.append({QStringLiteral("python"),
                    Level::Problem,
                    tr("PYTHON"),
                    tr("DAMAGED"),
                    tr("The Python environment is damaged"),
                    f.python_problem + QLatin1Char('\n') +
                        tr("Prices, charts and analytics need it. A repair renews what is damaged and leaves the rest "
                           "alone."),
                    Fix::RepairPython,
                    tr("REPAIR"),
                    {},
                    {}});

    // Without a connection or without Python there is nothing else to say about prices.
    const bool explained = !f.offline.isEmpty() || f.python_damaged || f.python_repairing;
    if (!explained && !f.market_problem.isEmpty() && f.now_ms - f.market_since_ms >= kLastsMs) {
        QStringList detail{f.market_problem + QLatin1Char('.')};
        if (f.old_prices > 0)
            detail << tr("%1 of %2 prices in use are old, the oldest from %3.")
                          .arg(QString::number(f.old_prices), QString::number(f.prices), f.oldest_price);
        if (f.elsewhere_prices > 0)
            detail << tr("%1 come from another source meanwhile.").arg(f.elsewhere_prices);
        HealthIssue i{QStringLiteral("market"),
                      f.old_prices > 0 ? Level::Problem : Level::Note,
                      tr("MARKET DATA"),
                      f.market_limited ? tr("LIMITED") : tr("NO ANSWER"),
                      f.market_limited ? tr("Yahoo Finance limits the terminal") : tr("Prices cannot be refreshed"),
                      {},
                      Fix::None,
                      {},
                      {},
                      {}};
        if (!f.has_stand_in) {
            detail << tr("With a key from a data provider, or a connected broker, the terminal could ask there.");
            i.fix = Fix::OpenSettings;
            i.fix_label = tr("ADD A SOURCE");
            i.target = QStringLiteral("data_sources");
            i.focus = QStringLiteral("marketSources");
        }
        i.detail = detail.join(QLatin1Char(' '));
        out.append(i);
    } else if (!explained && f.old_prices > 0) {
        out.append({QStringLiteral("prices"),
                    Level::Note,
                    tr("PRICES"),
                    tr("OLD"),
                    tr("%1 of %2 prices in use are old").arg(QString::number(f.old_prices), QString::number(f.prices)),
                    tr("Nobody had a newer one, the oldest is from %1. The others are current.").arg(f.oldest_price),
                    Fix::None,
                    {},
                    {},
                    {}});
    }

    for (const auto& k : f.refused_keys)
        out.append({QStringLiteral("key:") + k.credential, Level::Problem, k.provider.toUpper(), tr("KEY REFUSED"),
                    tr("%1 refuses your key").arg(k.provider),
                    (k.said.isEmpty() ? QString() : k.said + QLatin1Char('\n')) +
                        tr("It is not asked again until the key is changed."),
                    Fix::OpenSettings, tr("CHANGE KEY"), QStringLiteral("credentials"), k.credential});

    for (const auto& b : f.brokers)
        out.append(
            {QStringLiteral("broker:") + b.name,
             b.expired ? Level::Note : Level::Problem,
             b.name,
             b.expired ? tr("SIGNED OUT") : tr("ERROR"),
             b.expired ? tr("%1 wants you to sign in again").arg(b.name) : tr("%1 cannot be reached").arg(b.name),
             b.error.isEmpty() ? tr("Its prices, positions and orders are not updated.") : b.error,
             Fix::OpenScreen,
             tr("OPEN"),
             QStringLiteral("equity_trading"),
             {}});

    if (!f.backup_problem.isEmpty())
        out.append({QStringLiteral("backup"), Level::Note, tr("BACKUP"), tr("NOT MADE"),
                    tr("The daily backup could not be made"), f.backup_problem, Fix::OpenSettings, tr("OPEN"),
                    QStringLiteral("storage"), QStringLiteral("backupsPanel")});

    std::stable_sort(out.begin(), out.end(), [](const HealthIssue& a, const HealthIssue& b) {
        return a.level == Level::Problem && b.level == Level::Note;
    });
    return out;
}

} // namespace fincept
