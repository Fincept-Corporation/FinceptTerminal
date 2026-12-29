#pragma once
// NewsRuleEngine.h — which articles fire which of the user's news rules, and when.
//
// A rule is a keyword monitor or a saved search with its alert on. The engine is
// handed the complete article list after every fetch and answers with what is to be
// notified. It keeps the promises a news alert has to keep:
//   * every article is looked at once, when it first appears: a rule made later
//     only hears of later news;
//   * a backlog is history. Just after launch, or after a gap (sleep, no network),
//     only articles published in the last half hour count; once watching, an
//     article may be up to two hours old, because feeds deliver late;
//   * an article without a publication time never fires (its age is unknown);
//   * the same article, or the same headline from another feed, fires a rule once —
//     also across a restart (notified_json() / restore_notified());
//   * matches made in a rule's quiet hours wait, and are sent afterwards only while
//     they are still fresh.
//
// Header-only and free of the news service, so tests/tst_news_rules.cpp can run it
// against a clock of its own. `A` is the article type; it needs the NewsArticle
// fields id, headline, summary, category, region, lang, tickers, sort_ts,
// sentiment_scored, sentiment_score and undated.

#include "core/instrument/VenueSymbols.h"
#include "services/news/NewsRuleMatch.h"

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <iterator>
#include <utility>

namespace fincept::services::news_rules {

inline constexpr qint64 kCatchUpMaxAgeSec = 30 * 60;   ///< first look after launch or a gap
inline constexpr qint64 kWatchingMaxAgeSec = 2 * 3600; ///< while watching without a gap
inline constexpr qint64 kGapSec = 30 * 60;             ///< this long without a look is a gap
inline constexpr qint64 kFutureSkewSec = 10 * 60;      ///< later than this is a mislabelled feed
inline constexpr qint64 kRememberSec = 6 * 3600;       ///< how long a sent notification is remembered
inline constexpr qint64 kSpikeRepeatSec = 3600;        ///< least time between two spikes of one category
inline constexpr int kRememberMax = 1000;

// ── What a rule accepts ──────────────────────────────────────────────────────

/// A region filter value of the News screen against an article's feed region.
inline bool region_matches(const QString& filter, const QString& region) {
    if (filter.isEmpty() || filter == QLatin1String("ALL"))
        return true;
    QString r = region.toUpper();
    if (r == QLatin1String("ME")) // older user feeds
        r = QStringLiteral("MENA");
    if (filter == QLatin1String("EUROPE"))
        return r == QLatin1String("EU") || r == QLatin1String("UK");
    if (filter == QLatin1String("ASIA-PAC"))
        return r == QLatin1String("ASIA") || r == QLatin1String("CHINA") || r == QLatin1String("JAPAN") ||
               r == QLatin1String("KOREA") || r == QLatin1String("INDIA") || r == QLatin1String("SEA") ||
               r == QLatin1String("ANZ");
    return r == filter;
}

/// The article categories a coverage filter of the News screen shows; empty = all of them.
inline QStringList coverage_categories(const QString& coverage) {
    if (coverage == QLatin1String("FINANCE"))
        return {QStringLiteral("MARKETS"), QStringLiteral("EARNINGS"), QStringLiteral("ECONOMIC"),
                QStringLiteral("REGULATORY")};
    if (coverage == QLatin1String("CRYPTO"))
        return {QStringLiteral("CRYPTO"), QStringLiteral("TECH")};
    if (coverage == QLatin1String("MACRO"))
        return {QStringLiteral("ECONOMIC"), QStringLiteral("REGULATORY"), QStringLiteral("GEOPOLITICS"),
                QStringLiteral("ENERGY")};
    return {};
}

/// Whether two market-data symbols are the same company or coin as far as the symbols can
/// tell: equal, the same coin against another currency, or the same letters on another
/// exchange of the same country (RELIANCE.NS / RELIANCE.BO). The same letters in two
/// countries are two companies: MC is Moelis in New York, MC.PA is LVMH.
inline bool same_security(const QString& a, const QString& b) {
    if (a.compare(b, Qt::CaseInsensitive) == 0)
        return !a.isEmpty();
    using fincept::core::instrument::AssetClass;
    const auto pa = fincept::core::instrument::from_yahoo(a);
    const auto pb = fincept::core::instrument::from_yahoo(b);
    if (!pa.valid() || !pb.valid() || pa.cls != pb.cls || pa.base.isEmpty() || pa.base != pb.base)
        return false;
    if (pa.cls == AssetClass::Crypto)
        return true;
    // A numeric code is reused between boards: 000001 is an index in Shanghai and a bank in Shenzhen.
    const bool lettered = std::any_of(pa.base.cbegin(), pa.base.cend(), [](QChar c) { return c.isLetter(); });
    return pa.cls == AssetClass::Equity && lettered && !pa.country.isEmpty() && pa.country == pb.country;
}

struct Rule {
    enum class Kind { Monitor, SavedAlert };
    enum class Tone { Any, AtOrBelow, AtOrAbove };

    QString id;
    QString label;
    Kind kind = Kind::Monitor;

    PhraseSet phrases;      ///< any of them; empty = no word asked for
    QStringList securities; ///< symbols the rule's ticker stands for; empty = no ticker asked for
    QStringList categories; ///< empty = every category
    QString region;         ///< a region filter value; empty = everywhere
    QString language;       ///< lower case; empty = every language
    Tone tone_rule = Tone::Any;
    double tone = 0.0;
    double volume_z = 0.0;   ///< > 0: also fires on a category's volume spike of this z-score
    bool on_articles = true; ///< false: a volume alert and nothing else
    int quiet_from = -1;     ///< local hour; -1 = no quiet hours
    int quiet_to = -1;

    bool quiet_at(int local_hour) const {
        if (quiet_from < 0 || quiet_to < 0)
            return false;
        return quiet_from <= quiet_to ? (local_hour >= quiet_from && local_hour < quiet_to)
                                      : (local_hour >= quiet_from || local_hour < quiet_to);
    }

    bool covers_category(const QString& category) const {
        return categories.isEmpty() || categories.contains(category);
    }

    template <class A>
    bool accepts(const A& a, const SearchText& text) const {
        if (!on_articles || !covers_category(a.category) || !region_matches(region, a.region))
            return false;
        if (!language.isEmpty() && a.lang.toLower() != language)
            return false;
        if (!securities.isEmpty()) {
            const bool named = std::any_of(a.tickers.cbegin(), a.tickers.cend(), [this](const QString& tag) {
                return std::any_of(securities.cbegin(), securities.cend(),
                                   [&tag](const QString& s) { return same_security(s, tag); });
            });
            if (!named)
                return false;
        }
        if (!phrases.is_empty() && !phrases.any_in(text))
            return false;
        if (tone_rule == Tone::Any)
            return true;
        if (!a.sentiment_scored)
            return false; // never fire on a tone that was not measured
        return tone_rule == Tone::AtOrBelow ? a.sentiment_score <= tone : a.sentiment_score >= tone;
    }
};

/// The rule in a saved search's alert_json. `securities` holds the ticker as stored;
/// the caller adds what else it stands for. Fields an older version did not write
/// (coverage, region, language) narrow nothing.
inline Rule saved_alert_rule(const QString& id, const QString& name, const QJsonObject& alert) {
    Rule r;
    r.id = id;
    r.label = name;
    r.kind = Rule::Kind::SavedAlert;
    const QString symbol = alert.value(QLatin1String("symbol")).toString().trimmed().toUpper();
    if (!symbol.isEmpty())
        r.securities = {symbol};
    r.phrases = PhraseSet({alert.value(QLatin1String("keyword")).toString()});
    const QString category = alert.value(QLatin1String("category")).toString();
    if (!category.isEmpty())
        r.categories = {category};
    else
        r.categories = coverage_categories(alert.value(QLatin1String("coverage")).toString());
    r.region = alert.value(QLatin1String("region")).toString().toUpper();
    r.language = alert.value(QLatin1String("language")).toString().toLower();
    const QString tone_rule = alert.value(QLatin1String("tone_rule")).toString();
    if (!tone_rule.isEmpty()) {
        r.tone_rule = tone_rule == QLatin1String("below") ? Rule::Tone::AtOrBelow : Rule::Tone::AtOrAbove;
        r.tone = alert.value(QLatin1String("tone")).toDouble();
    }
    if (alert.contains(QLatin1String("volume_z"))) {
        r.volume_z = alert.value(QLatin1String("volume_z")).toDouble(3.0);
        // Nothing asked of the articles themselves: the spike is the alert.
        r.on_articles = !r.securities.isEmpty() || !r.phrases.is_empty() || r.tone_rule != Rule::Tone::Any;
    }
    if (alert.contains(QLatin1String("quiet_from"))) {
        r.quiet_from = alert.value(QLatin1String("quiet_from")).toInt();
        r.quiet_to = alert.value(QLatin1String("quiet_to")).toInt();
    }
    return r;
}

// ── When it fires ────────────────────────────────────────────────────────────

template <class A>
struct RuleHit {
    QString rule_id;
    QString label;
    Rule::Kind kind = Rule::Kind::Monitor;
    QVector<A> articles; ///< newest first, never empty
};

struct SpikeHit {
    QString rule_id;
    QString label;
    QString category;
    double z = 0.0;
};

template <class A>
class RuleEngine {
  public:
    void set_rules(QVector<Rule> rules) {
        rules_ = std::move(rules);
        QSet<QString> ids;
        for (const Rule& r : std::as_const(rules_))
            ids.insert(r.id);
        for (auto it = held_.begin(); it != held_.end();)
            it = ids.contains(it.key()) ? std::next(it) : held_.erase(it);
    }
    const QVector<Rule>& rules() const { return rules_; }
    bool wants_volume() const {
        return std::any_of(rules_.cbegin(), rules_.cend(), [](const Rule& r) { return r.volume_z > 0.0; });
    }

    /// An article that is not news to the user: stored by an earlier session, or already in the
    /// feed when the first rule was made.
    void mark_known(const QString& id, qint64 published) {
        if (!id.isEmpty())
            known_.insert(id, published);
    }

    /// Look at a complete article list without notifying (the user's switch is off).
    void pass_over(const QVector<A>& articles, qint64 now) { (void)take_new(articles, now); }

    /// Look at a complete article list; what is returned counts as notified.
    QVector<RuleHit<A>> look(const QVector<A>& articles, qint64 now, int local_hour) {
        const QVector<Match> fresh = take_new(articles, now);
        QVector<RuleHit<A>> out;
        for (const Rule& rule : std::as_const(rules_)) {
            QVector<Match> matches = held_.take(rule.id);
            matches.erase(
                std::remove_if(matches.begin(), matches.end(),
                               [now](const Match& m) { return now - m.article.sort_ts > kWatchingMaxAgeSec; }),
                matches.end());
            for (const Match& m : fresh)
                if (rule.accepts(m.article, m.text))
                    matches.append(m);
            if (matches.isEmpty())
                continue;
            if (rule.quiet_at(local_hour)) {
                held_.insert(rule.id, matches);
                continue;
            }
            RuleHit<A> hit;
            for (const Match& m : std::as_const(matches)) {
                const QString by_id = rule.id + QLatin1Char(':') + m.article.id;
                const QString by_headline = rule.id + QLatin1Char('|') + headline_key(m.text);
                const bool repeated = notified_.contains(by_id) || notified_.contains(by_headline);
                notified_.insert(by_id, now);
                notified_.insert(by_headline, now);
                if (!repeated)
                    hit.articles.append(m.article);
            }
            if (hit.articles.isEmpty())
                continue;
            std::stable_sort(hit.articles.begin(), hit.articles.end(),
                             [](const A& a, const A& b) { return a.sort_ts > b.sort_ts; });
            hit.rule_id = rule.id;
            hit.label = rule.label;
            hit.kind = rule.kind;
            out.append(std::move(hit));
        }
        return out;
    }

    /// Volume rules against the categories' z-scores of this moment. A spike fires once, and
    /// again only after the category has calmed down.
    QVector<SpikeHit> look_at_volume(const QVector<QPair<QString, double>>& z_scores, qint64 now, int local_hour) {
        QVector<SpikeHit> out;
        QSet<QString> spiking;
        for (const Rule& rule : std::as_const(rules_)) {
            if (rule.volume_z <= 0.0)
                continue;
            for (const auto& entry : z_scores) {
                if (!(entry.second >= rule.volume_z) || !rule.covers_category(entry.first))
                    continue;
                const QString key = rule.id + QStringLiteral(":vol:") + entry.first;
                const bool told = spiking_.contains(key);
                if (!told && rule.quiet_at(local_hour))
                    continue; // still told afterwards if it lasts
                spiking.insert(key);
                if (told || now - notified_.value(key, 0) < kSpikeRepeatSec)
                    continue;
                notified_.insert(key, now);
                out.append({rule.id, rule.label, entry.first, entry.second});
            }
        }
        spiking_ = spiking;
        return out;
    }

    /// What was notified in the last hours, for the next start.
    QByteArray notified_json() const {
        QJsonObject o;
        for (auto it = notified_.cbegin(); it != notified_.cend(); ++it)
            o.insert(it.key(), it.value());
        return QJsonDocument(o).toJson(QJsonDocument::Compact);
    }
    void restore_notified(const QByteArray& json, qint64 now) {
        const QJsonObject o = QJsonDocument::fromJson(json).object();
        for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
            const qint64 at = it.value().toInteger();
            if (at > 0 && at <= now && now - at <= kRememberSec)
                notified_.insert(it.key(), at);
        }
    }

  private:
    struct Match {
        A article;
        SearchText text;
    };

    static QString headline_key(const SearchText& text) {
        return text.folded.left(std::max<qsizetype>(0, text.folded.indexOf(QLatin1Char('\n')))).left(160);
    }

    /// The articles not looked at before that are fresh enough to be news.
    QVector<Match> take_new(const QVector<A>& articles, qint64 now) {
        QVector<Match> fresh;
        if (articles.isEmpty())
            return fresh; // every feed failed: not a look at the news
        forget_old(now);
        const bool catching_up = last_look_ == 0 || now - last_look_ > kGapSec;
        const qint64 max_age = catching_up ? kCatchUpMaxAgeSec : kWatchingMaxAgeSec;
        last_look_ = now;
        for (const A& a : articles) {
            const qint64 age = now - static_cast<qint64>(a.sort_ts);
            if (a.undated || a.id.isEmpty() || age > kWatchingMaxAgeSec || age < -kFutureSkewSec)
                continue;
            if (known_.contains(a.id))
                continue;
            known_.insert(a.id, a.sort_ts);
            if (age <= max_age)
                fresh.append({a, SearchText::of_article(a.headline, a.summary)});
        }
        return fresh;
    }

    void forget_old(qint64 now) {
        // Older articles are ruled out by their age, so their ids need not be kept.
        for (auto it = known_.begin(); it != known_.end();)
            it = now - it.value() > kWatchingMaxAgeSec + kGapSec ? known_.erase(it) : std::next(it);
        for (auto it = notified_.begin(); it != notified_.end();)
            it = now - it.value() > kRememberSec ? notified_.erase(it) : std::next(it);
        if (notified_.size() <= kRememberMax)
            return;
        QVector<qint64> times = notified_.values();
        std::sort(times.begin(), times.end());
        const qint64 keep_from = times.at(times.size() - kRememberMax);
        for (auto it = notified_.begin(); it != notified_.end();)
            it = it.value() < keep_from ? notified_.erase(it) : std::next(it);
    }

    QVector<Rule> rules_;
    QHash<QString, qint64> known_;        ///< article id -> publication time
    QHash<QString, qint64> notified_;     ///< rule + article / headline / category -> when
    QHash<QString, QVector<Match>> held_; ///< rule id -> matches waiting for its quiet hours to end
    QSet<QString> spiking_;               ///< rule + category above the threshold at the last look
    qint64 last_look_ = 0;
};

} // namespace fincept::services::news_rules
