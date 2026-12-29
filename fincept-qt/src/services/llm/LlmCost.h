#pragma once
// LlmCost.h — what the requests to a model cost: the tokens its provider reported, at the provider's
// list price. The prices are in scripts/agents/finagent_core/model_prices.json, which the budget of the
// agents reads too (model_facts.request_cost; both are tested with finagent_core/tests/
// request_cost_cases.json). A price that is not listed is not known: it is never guessed.
//
// Header-only (Qt Core); covered by tests/tst_llm_cost.cpp.

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>
#include <QRegularExpression>
#include <QString>
#include <QTimeZone>
#include <QUrl>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fincept::ai_chat {

// ── What a request used ─────────────────────────────────────────────────────

struct TokenUse {
    qint64 prompt = 0;        ///< every prompt token, cached ones included
    qint64 reply = 0;         ///< thinking included
    qint64 cache_read = 0;    ///< the part of `prompt` that came from the provider's prompt cache
    qint64 cache_write = 0;   ///< the part of `prompt` that was stored there
    double billed_usd = -1.0; ///< what the provider says it charged; < 0 = it does not say
    bool whole = true;        ///< false: given up before the provider told everything it used

    bool reported() const { return billed_usd >= 0 || prompt > 0 || reply > 0; }
};

/// The use a provider reports with a reply, in its own words.
inline TokenUse read_token_use(const QJsonObject& reply, const QString& provider) {
    const auto count = [](const QJsonValue& v) { return std::max<qint64>(0, v.toInteger()); };
    TokenUse use;
    if (reply.contains(QLatin1String("usageMetadata"))) { // Gemini generateContent
        const QJsonObject g = reply.value(QLatin1String("usageMetadata")).toObject();
        use.prompt = count(g.value(QLatin1String("promptTokenCount"))) +
                     count(g.value(QLatin1String("toolUsePromptTokenCount")));
        // Thinking is billed as output and reported beside the answer, not inside it.
        use.reply =
            count(g.value(QLatin1String("candidatesTokenCount"))) + count(g.value(QLatin1String("thoughtsTokenCount")));
        use.cache_read = std::min(count(g.value(QLatin1String("cachedContentTokenCount"))), use.prompt);
        return use;
    }
    const QJsonObject u = reply.value(QLatin1String("usage")).toObject();
    if (provider == QLatin1String("anthropic")) {
        // `input_tokens` leaves out what was written to or read from the prompt cache.
        use.cache_read = count(u.value(QLatin1String("cache_read_input_tokens")));
        use.cache_write = count(u.value(QLatin1String("cache_creation_input_tokens")));
        use.prompt = count(u.value(QLatin1String("input_tokens"))) + use.cache_read + use.cache_write;
        use.reply = count(u.value(QLatin1String("output_tokens")));
        return use;
    }
    use.prompt = count(u.value(QLatin1String("prompt_tokens")));
    use.reply = count(u.value(QLatin1String("completion_tokens")));
    // xAI leaves the thinking out of completion_tokens, but not out of the total or the bill.
    if (provider == QLatin1String("xai"))
        use.reply = std::max(use.reply, count(u.value(QLatin1String("total_tokens"))) - use.prompt);
    const QJsonObject details = u.value(QLatin1String("prompt_tokens_details")).toObject();
    const qint64 read = std::max(count(details.value(QLatin1String("cached_tokens"))),
                                 count(u.value(QLatin1String("prompt_cache_hit_tokens")))); // DeepSeek's name for it
    use.cache_read = std::min(read, use.prompt);
    use.cache_write = std::min(count(details.value(QLatin1String("cache_write_tokens"))), use.prompt - use.cache_read);
    if (provider == QLatin1String("openrouter") && u.value(QLatin1String("cost")).isDouble()) {
        use.billed_usd = std::max(0.0, u.value(QLatin1String("cost")).toDouble()); // one credit is one dollar
        // With the user's own provider key that is OpenRouter's fee, and the provider bills the rest.
        if (u.value(QLatin1String("is_byok")).toBool())
            use.billed_usd += std::max(0.0, u.value(QLatin1String("cost_details"))
                                                .toObject()
                                                .value(QLatin1String("upstream_inference_cost"))
                                                .toDouble());
    }
    return use;
}

// ── Price list ──────────────────────────────────────────────────────────────

class ModelPrices {
  public:
    /// The content of model_prices.json, which explains its fields. Anything else gives an empty list.
    static ModelPrices from_json(const QByteArray& json) {
        ModelPrices out;
        const QJsonObject root = QJsonDocument::fromJson(json).object();
        out.read_on_ = QDate::fromString(root.value(QLatin1String("read_on")).toString(), Qt::ISODate);
        const QJsonObject providers = root.value(QLatin1String("providers")).toObject();
        for (auto p = providers.begin(); p != providers.end(); ++p) {
            const QJsonObject entry = p.value().toObject();
            Provider provider;
            provider.host = entry.value(QLatin1String("host")).toString();
            if (const QJsonObject rule = entry.value(QLatin1String("off_peak")).toObject(); !rule.isEmpty()) {
                provider.off_peak_share = rule.value(QLatin1String("share")).toDouble(1.0);
                for (const QJsonValue& h : rule.value(QLatin1String("peak_utc_hours")).toArray())
                    provider.peak_hours.append({h.toArray().at(0).toInt(), h.toArray().at(1).toInt()});
                for (const QJsonValue& d : rule.value(QLatin1String("peak_weekdays")).toArray())
                    provider.peak_weekdays.append(d.toInt());
            }
            const QJsonObject models = entry.value(QLatin1String("models")).toObject();
            for (auto m = models.begin(); m != models.end(); ++m) {
                QVector<Tier> tiers;
                for (const QJsonValue& v : m.value().toArray()) {
                    const QJsonObject t = v.toObject();
                    Tier tier;
                    tier.up_to = t.value(QLatin1String("up_to")).toInteger(-1);
                    tier.prompt = t.value(QLatin1String("prompt")).toDouble();
                    tier.reply = t.value(QLatin1String("reply")).toDouble();
                    tier.cache_read = t.value(QLatin1String("cache_read")).toDouble(tier.prompt);
                    tier.cache_write = t.value(QLatin1String("cache_write")).toDouble(tier.prompt);
                    tiers.append(tier);
                }
                provider.models.insert(m.key(), tiers);
            }
            out.providers_.insert(p.key(), provider);
        }
        return out;
    }

    bool is_empty() const { return providers_.isEmpty(); }
    /// The day the prices were taken from the providers' pages.
    QDate read_on() const { return read_on_; }

    /// Models on this computer (or the user's own server): nobody bills a token.
    static bool is_local(const QString& provider) {
        // The agents' _LOCAL_PROVIDERS (finagent_core/model_facts.py) name the same servers.
        const QString p = provider.trimmed().toLower();
        return p == QLatin1String("ollama") || p == QLatin1String("lmstudio") || p == QLatin1String("vllm") ||
               p == QLatin1String("llama_cpp");
    }

    /// Dollars of one request; nothing when its price is not known. Only the provider's own API has the
    /// provider's price: a gateway may serve another model, at a price of its own.
    std::optional<double> cost(const QString& provider, const QString& model, const QString& base_url,
                               const TokenUse& use, const QDateTime& at) const {
        if (is_local(provider))
            return 0.0;
        const auto p = providers_.constFind(provider_key(provider));
        if (p == providers_.cend() || !is_official(p->host, base_url))
            return std::nullopt;
        const QString name = canonical_model(model);
        auto m = p->models.constFind(name);
        if (m == p->models.cend()) {
            // A dated snapshot costs what its model costs. Names are compared whole: gpt-4o-mini is no gpt-4o.
            static const QRegularExpression snapshot(QStringLiteral("-(?:latest|\\d{8}|\\d{4}-\\d{2}-\\d{2})$"));
            m = p->models.constFind(QString(name).remove(snapshot));
        }
        if (m == p->models.cend())
            return std::nullopt;
        const auto tier = std::find_if(m->cbegin(), m->cend(),
                                       [&use](const Tier& t) { return t.up_to < 0 || use.prompt <= t.up_to; });
        if (tier == m->cend())
            return std::nullopt;
        const qint64 read = std::clamp<qint64>(use.cache_read, 0, use.prompt);
        const qint64 written = std::clamp<qint64>(use.cache_write, 0, use.prompt - read);
        const double dollars = (double(use.prompt - read - written) * tier->prompt + double(read) * tier->cache_read +
                                double(written) * tier->cache_write + double(use.reply) * tier->reply) /
                               1e6;
        return p->off_peak(at.toUTC()) ? dollars * p->off_peak_share : dollars;
    }

    /// A model's own name: without a gateway's vendor prefix ("anthropic/claude-opus-5.6" →
    /// "claude-opus-5-6") or a cloud host's prefix and version
    /// ("us.anthropic.claude-sonnet-4-5-20250929-v1:0").
    static QString canonical_model(const QString& model) {
        QString m = model.trimmed().toLower().section(QLatin1Char('/'), -1);
        const qsizetype claude = m.indexOf(QLatin1String("claude-"));
        if (claude < 0)
            return m;
        static const QRegularExpression version(QStringLiteral("-v\\d+(?::\\d+)?$"));
        return m.mid(claude)
            .remove(version)
            .replace(QLatin1Char('.'), QLatin1Char('-'))
            .replace(QLatin1Char('@'), QLatin1Char('-'));
    }

  private:
    struct Tier {
        qint64 up_to = -1; ///< longest prompt the prices hold for; < 0 = any
        double prompt = 0, reply = 0, cache_read = 0, cache_write = 0;
    };
    struct Provider {
        QString host;
        QHash<QString, QVector<Tier>> models;
        double off_peak_share = 1.0;
        QVector<QPair<int, int>> peak_hours; ///< UTC, [from, to)
        QVector<int> peak_weekdays;          ///< Monday = 1

        bool off_peak(const QDateTime& utc) const {
            if (peak_hours.isEmpty())
                return false;
            if (!peak_weekdays.contains(utc.date().dayOfWeek()))
                return true;
            const int hour = utc.time().hour();
            return std::none_of(peak_hours.begin(), peak_hours.end(),
                                [hour](const QPair<int, int>& h) { return h.first <= hour && hour < h.second; });
        }
    };

    static QString provider_key(const QString& provider) {
        const QString p = provider.trimmed().toLower();
        return p == QLatin1String("gemini") ? QStringLiteral("google") : p;
    }
    static bool is_official(const QString& host, const QString& base_url) {
        const QString url = base_url.trimmed();
        if (url.isEmpty())
            return true;
        return QUrl(url.contains(QLatin1String("://")) ? url : QStringLiteral("https://") + url)
                   .host()
                   .compare(host, Qt::CaseInsensitive) == 0;
    }

    QHash<QString, Provider> providers_;
    QDate read_on_;
};

// ── Answers, chats, days ────────────────────────────────────────────────────

/// What one answer cost. It may have taken many requests: every round of a tool loop is one.
struct AnswerCost {
    double usd = -1.0;    ///< < 0 = not known
    bool partial = false; ///< a part of the requests has no known cost: `usd` is the least it was
};

inline AnswerCost answer_cost(const ModelPrices& prices, const QString& provider, const QString& model,
                              const QString& base_url, const QList<TokenUse>& requests, const QDateTime& at) {
    AnswerCost out;
    for (const TokenUse& use : requests) {
        const std::optional<double> usd = !use.reported()       ? std::nullopt
                                          : use.billed_usd >= 0 ? std::optional<double>(use.billed_usd)
                                                                : prices.cost(provider, model, base_url, use, at);
        if (usd)
            out.usd = std::max(out.usd, 0.0) + *usd;
        out.partial = out.partial || !usd || !use.whole;
    }
    out.partial = out.partial && out.usd >= 0;
    return out;
}

/// Answers added up.
struct CostSum {
    double usd = 0.0;
    int answers = 0;
    int partial = 0; ///< of the answers: a part of the cost is not known
    int unknown = 0; ///< of the answers: nothing of the cost is known

    bool known() const { return answers > unknown; } ///< `usd` stands for at least one answer
    bool whole() const { return partial == 0 && unknown == 0; }

    void add(const AnswerCost& c) {
        ++answers;
        if (c.usd < 0)
            ++unknown;
        else
            usd += c.usd;
        if (c.usd >= 0 && c.partial)
            ++partial;
    }
    void add(const CostSum& o) {
        usd += o.usd;
        answers += o.answers;
        partial += o.partial;
        unknown += o.unknown;
    }
};

/// The account book: what each chat and each day (of the user's calendar) cost since it was begun.
struct CostBook {
    static constexpr int kDaysKept = 400;

    QDateTime since; ///< UTC; answers before it were not counted
    QMap<QString, CostSum> days;
    QHash<QString, CostSum> chats;

    void add(const QString& chat, const QDate& day, const AnswerCost& cost, const QDateTime& now) {
        if (!since.isValid()) // whole seconds, like the times of the stored messages it is compared with
            since = QDateTime::fromSecsSinceEpoch(now.toSecsSinceEpoch(), QTimeZone::UTC);
        days[day.toString(Qt::ISODate)].add(cost);
        while (days.size() > kDaysKept)
            days.erase(days.begin()); // sorted by date: the oldest
        if (!chat.isEmpty())
            chats[chat].add(cost);
    }

    CostSum day(const QDate& d) const { return days.value(d.toString(Qt::ISODate)); }

    /// Adds what another book counted.
    void merge(const CostBook& o) {
        if (o.since.isValid() && (!since.isValid() || o.since < since))
            since = o.since;
        for (auto it = o.days.cbegin(); it != o.days.cend(); ++it)
            days[it.key()].add(it.value());
        for (auto it = o.chats.cbegin(); it != o.chats.cend(); ++it)
            chats[it.key()].add(it.value());
    }

    QByteArray to_json() const {
        const auto row = [](const CostSum& s) { return QJsonArray{s.usd, s.answers, s.partial, s.unknown}; };
        QJsonObject d, c;
        for (auto it = days.cbegin(); it != days.cend(); ++it)
            d.insert(it.key(), row(it.value()));
        for (auto it = chats.cbegin(); it != chats.cend(); ++it)
            c.insert(it.key(), row(it.value()));
        return QJsonDocument(QJsonObject{{QStringLiteral("since"), since.toUTC().toString(Qt::ISODate)},
                                         {QStringLiteral("days"), d},
                                         {QStringLiteral("chats"), c}})
            .toJson(QJsonDocument::Compact);
    }

    /// Nothing when `json` is not a book.
    static std::optional<CostBook> from_json(const QByteArray& json) {
        const QJsonObject o = QJsonDocument::fromJson(json).object();
        CostBook out;
        out.since = QDateTime::fromString(o.value(QLatin1String("since")).toString(), Qt::ISODate).toUTC();
        if (!out.since.isValid())
            return std::nullopt;
        const auto sum = [](const QJsonValue& v) {
            const QJsonArray a = v.toArray();
            CostSum s;
            s.usd = std::max(0.0, a.at(0).toDouble());
            s.answers = std::max(0, a.at(1).toInt());
            s.partial = std::max(0, a.at(2).toInt());
            s.unknown = std::clamp(a.at(3).toInt(), 0, s.answers);
            return s;
        };
        const QJsonObject d = o.value(QLatin1String("days")).toObject();
        for (auto it = d.begin(); it != d.end(); ++it)
            out.days.insert(it.key(), sum(it.value()));
        const QJsonObject c = o.value(QLatin1String("chats")).toObject();
        for (auto it = c.begin(); it != c.end(); ++it)
            out.chats.insert(it.key(), sum(it.value()));
        return out;
    }
};

} // namespace fincept::ai_chat
