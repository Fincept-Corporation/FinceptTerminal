#include "services/economics/CountryGroups.h"

#include <QHash>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace fincept::services::country_groups {

namespace {

/// Lower-case words without accents and punctuation: "Türkiye (Rep. of)" -> turkiye, rep, of.
QStringList cgrp_words(const QString& text) {
    QString plain;
    plain.reserve(text.size());
    for (const QChar c : text.normalized(QString::NormalizationForm_KD)) {
        if (c.category() == QChar::Mark_NonSpacing)
            continue; // the accent of the letter before
        plain.append(c.isLetterOrNumber() ? c.toLower() : QLatin1Char(' '));
    }
    return plain.split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

/// One of these makes it a group, whatever else the name says.
bool cgrp_marks_group(const QString& word) {
    static const QSet<QString> kMarks = [] {
        const QString all = QStringLiteral(
            "world weoworld income union euro eurozone countries economies members non excl excluding aggregates "
            "classified unclassified unspecified international dividend fragile situations hipc ida ibrd ldc ldcs "
            "lldc lldcs sids community league association agreement cooperation traders fires oecd opec asean brics "
            "bric mena ecowas caricom sadc comesa mercosur nafta usmca apec cis gcc eaeu efta saarc cemac waemu");
        const QStringList words = all.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        return QSet<QString>(words.cbegin(), words.cend());
    }();
    if (kMarks.contains(word))
        return true;
    // "EU", "EU27", "EA20", "EEA30", "G7", "G20"
    qsizetype letters = 0;
    while (letters < word.size() && word.at(letters).isLetter())
        ++letters;
    const bool number = std::all_of(word.cbegin() + letters, word.cend(), [](QChar c) { return c.isDigit(); });
    const QString head = word.left(letters);
    if (!number)
        return false;
    if (letters == word.size())
        return head == QLatin1String("eu");
    return head == QLatin1String("eu") || head == QLatin1String("ea") || head == QLatin1String("eea") ||
           head == QLatin1String("g");
}

/// Words of continents, directions and stages of development. A name of nothing else is a region:
/// "Latin America and the Caribbean", "South-Eastern Asia", "Developing Asia", "Pacific island small states".
bool cgrp_names_region(const QStringList& words) {
    static const QSet<QString> kRegion = [] {
        const QString all = QStringLiteral(
            "africa african america american americas asia asian europe european oceania pacific caribbean arab latin "
            "baltic baltics maghreb melanesia polynesia micronesian saharan sub north northern south southern east "
            "eastern west western central middle near far northeast northeastern southeast southeastern northwest "
            "southwest outlying hemisphere region regions area areas state states island islands small other rest "
            "developing "
            "developed emerging advanced least major newly industrialized and of the in total all average mean");
        const QStringList list = all.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        return QSet<QString>(list.cbegin(), list.cend());
    }();
    return !words.isEmpty() &&
           std::all_of(words.cbegin(), words.cend(), [](const QString& w) { return kRegion.contains(w); });
}

/// Without what stands in brackets at the end: the source ("Middle East (EI)") or a longer form.
QString cgrp_without_brackets(const QString& name) {
    const QString t = name.trimmed();
    const qsizetype open = t.lastIndexOf(QLatin1Char('('));
    return open > 0 && t.endsWith(QLatin1Char(')')) ? t.left(open).trimmed() : t;
}

} // namespace

bool is_country_group(const QString& name) {
    const QStringList words = cgrp_words(name);
    if (std::any_of(words.cbegin(), words.cend(), cgrp_marks_group))
        return true;
    const QStringList bare = cgrp_words(cgrp_without_brackets(name));
    if (bare == QStringList{QStringLiteral("south"), QStringLiteral("africa")})
        return false;
    if (cgrp_names_region(bare))
        return true;
    // A region with a few countries added: "Middle East, North Africa, Afghanistan & Pakistan".
    const QString text = words.join(QLatin1Char(' '));
    for (const char* region : {"middle east", "sub saharan africa", "latin america", "independent states"}) {
        if (text.contains(QLatin1String(region)))
            return true;
    }
    return false;
}

bool is_world(const QString& name) {
    const QStringList words = cgrp_words(cgrp_without_brackets(name));
    static const QSet<QString> kWhole = {QStringLiteral("world"),       QStringLiteral("weoworld"),
                                         QStringLiteral("world total"), QStringLiteral("total"),
                                         QStringLiteral("all"),         QStringLiteral("all countries"),
                                         QStringLiteral("global")};
    return kWhole.contains(words.join(QLatin1Char(' ')));
}

QString imf_group_name(const QString& code) {
    static const QHash<QString, QString> kNames = {
        {QStringLiteral("WEOWORLD"), QStringLiteral("World")},
        {QStringLiteral("ADVEC"), QStringLiteral("Advanced economies")},
        {QStringLiteral("OEMDC"), QStringLiteral("Emerging and developing economies")},
        {QStringLiteral("MAE"), QStringLiteral("G7")},
        {QStringLiteral("OAE"), QStringLiteral("Other advanced economies")},
        {QStringLiteral("EURO"), QStringLiteral("Euro area")},
        {QStringLiteral("EU"), QStringLiteral("European Union")},
        {QStringLiteral("AS5"), QStringLiteral("ASEAN-5")},
        {QStringLiteral("DA"), QStringLiteral("Emerging and developing Asia")},
        {QStringLiteral("EDE"), QStringLiteral("Emerging and developing Europe")},
        {QStringLiteral("SSA"), QStringLiteral("Sub-Saharan Africa")},
    };
    return kNames.value(code.trimmed());
}

bool is_country(const QString& text, const QString& iso2, const QString& iso3, const QString& english_name) {
    const QString t = text.trimmed();
    if (t.isEmpty() || iso2.isEmpty())
        return false;
    if (t.compare(iso2, Qt::CaseInsensitive) == 0 || t.compare(iso3, Qt::CaseInsensitive) == 0)
        return true;
    const QString name = cgrp_words(t).join(QLatin1Char(' '));
    if (!english_name.isEmpty() && name == cgrp_words(english_name).join(QLatin1Char(' ')))
        return true;
    // Other spellings in use, where they differ by more than an accent or a comma.
    static const QHash<QString, QStringList> kSpellings = {
        {QStringLiteral("US"), {QStringLiteral("united states"), QStringLiteral("united states of america")}},
        {QStringLiteral("GB"),
         {QStringLiteral("uk"), QStringLiteral("united kingdom"), QStringLiteral("great britain"),
          QStringLiteral("united kingdom of great britain and northern ireland")}},
        {QStringLiteral("KR"),
         {QStringLiteral("korea"), QStringLiteral("south korea"), QStringLiteral("korea rep"),
          QStringLiteral("republic of korea"), QStringLiteral("korea republic of"),
          QStringLiteral("korea the republic of")}},
        {QStringLiteral("CN"),
         {QStringLiteral("china"), QStringLiteral("china mainland"), QStringLiteral("china p r mainland"),
          QStringLiteral("people s republic of china"), QStringLiteral("china people s republic of")}},
        {QStringLiteral("HK"),
         {QStringLiteral("hong kong"), QStringLiteral("hong kong sar"), QStringLiteral("hong kong china"),
          QStringLiteral("hong kong sar china"), QStringLiteral("china hong kong sar")}},
        {QStringLiteral("TW"),
         {QStringLiteral("taiwan"), QStringLiteral("taiwan china"), QStringLiteral("taipei china"),
          QStringLiteral("chinese taipei"), QStringLiteral("taiwan province of china")}},
        {QStringLiteral("VN"), {QStringLiteral("vietnam"), QStringLiteral("viet nam")}},
        {QStringLiteral("TR"), {QStringLiteral("turkey"), QStringLiteral("turkiye")}},
        {QStringLiteral("RU"), {QStringLiteral("russia"), QStringLiteral("russian federation")}},
        {QStringLiteral("NL"),
         {QStringLiteral("netherlands"), QStringLiteral("the netherlands"),
          QStringLiteral("netherlands kingdom of the"), QStringLiteral("kingdom of the netherlands")}},
    };
    return kSpellings.value(iso2.toUpper()).contains(name);
}

} // namespace fincept::services::country_groups
