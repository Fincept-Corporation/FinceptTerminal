#pragma once
// NewsRuleMatch.h — when a word or phrase the user typed is in a news text.
//
// Shared by the keyword monitors, the saved news alerts and the article panel, so
// what the News screen marks and what notifies are the same thing. Whole words, in
// every script:
//   * "AI" is in "AI-powered", "生成AI技術" and "(AI)", never in "said";
//   * a phrase needs its words in order; a typed space also takes a hyphen, and a
//     typed hyphen a space ("Coca Cola" = "Coca-Cola"), except beside a one-letter
//     word, so "A-share" is not the "a share" of "1.20 a share";
//   * alphabets whose words take endings (Cyrillic, Greek, the Indic scripts):
//     the typed form must start a word and an ending may follow ("Газпром" in
//     "Газпрома");
//   * Chinese, Japanese, Korean, Thai, Arabic, Hebrew and the like have no word
//     breaks or attach particles to the word: found anywhere;
//   * a number is a whole number: "Nifty 50" is not in "Nifty 50,000".
// Upper / lower case, full-width forms, typographic quotes and dashes, and
// invisible formatting characters never decide a match — with one exception: a
// keyword typed in capitals that is otherwise an everyday word ("ON", "IT", "US",
// "WHO") means the ticker or the abbreviation and is only found in capitals.
//
// Header-only, QtCore only: tests/tst_news_rules.cpp covers it without the news service.

#include <QChar>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <utility>

namespace fincept::services::news_rules {

namespace detail {

/// One spelling for text that reads the same, upper / lower case kept.
/// Never contains a line break.
inline QString unified(const QString& text) {
    QString s;
    s.reserve(text.size());
    bool ascii = true;
    for (const QChar c : text) {
        const char16_t u = c.unicode();
        if (u < 0x80) {
            s += c;
            continue;
        }
        ascii = false;
        if (c.category() == QChar::Other_Format)
            continue; // soft hyphen, zero-width and direction marks
        // Compatibility mapping would glue these to the word beside them ("Apple™" -> "AppleTM").
        const bool mark = u == 0x2122 || u == 0x2120 || (u >= 0x2460 && u <= 0x24FF) || (u >= 0x2776 && u <= 0x2793);
        if (mark)
            s += QLatin1Char(' ');
        else if (u == 0x00B4) // a free-standing accent typed as an apostrophe
            s += QLatin1Char('\'');
        else
            s += c;
    }
    if (!ascii)
        s = s.normalized(QString::NormalizationForm_KC); // full- and half-width forms, split accents

    QString out;
    out.reserve(s.size());
    bool gap = false;
    for (const QChar c : std::as_const(s)) {
        if (c.isSpace()) {
            gap = true;
            continue;
        }
        if (gap && !out.isEmpty())
            out += QLatin1Char(' ');
        gap = false;
        switch (c.unicode()) {
            case 0x2010: // hyphen (the non-breaking one arrives here too)
            case 0x2012: // figure dash
            case 0x2013: // en dash
            case 0x2212: // minus
                out += QLatin1Char('-');
                break;
            case 0x0060:
            case 0x02BC:
            case 0x2018:
            case 0x2019:
            case 0x201B:
                out += QLatin1Char('\'');
                break;
            default:
                out += c;
        }
    }
    return out;
}

inline QString folded(const QString& unified_text) {
    QString s = unified_text;
    // Turkish dotted and dotless i: folding cannot know the language, so all four letters count as one.
    s.replace(QChar(0x0130), QLatin1Char('i'));
    s.replace(QChar(0x0131), QLatin1Char('i'));
    // In capitals, and in Switzerland, the sharp s is written as two letters.
    s.replace(QChar(0x00DF), QStringLiteral("ss"));
    s.replace(QChar(0x1E9E), QStringLiteral("ss"));
    return s.toCaseFolded();
}

/// How a character takes part in words.
enum class CharKind {
    Break,     ///< not part of a word
    Word,      ///< alphabets written with spaces, digits, underscore
    Inflected, ///< spaced alphabets whose words take endings
    Unspaced,  ///< no usable word breaks around it
};

inline CharKind char_kind(char32_t c) {
    if (c == U'_')
        return CharKind::Word;
    if (!QChar::isLetterOrNumber(c) && !QChar::isMark(c))
        return CharKind::Break;
    if (c < 0x0370)
        return CharKind::Word;
    // The kana length mark and the ideographic marks have no script of their own.
    if (c == 0x30FC || (c >= 0x3005 && c <= 0x3007))
        return CharKind::Unspaced;
    switch (QChar::script(c)) {
        case QChar::Script_Han:
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana:
        case QChar::Script_Bopomofo:
        case QChar::Script_Hangul:
        case QChar::Script_Thai:
        case QChar::Script_Lao:
        case QChar::Script_Khmer:
        case QChar::Script_Myanmar:
        case QChar::Script_Tibetan:
        case QChar::Script_Arabic:
        case QChar::Script_Hebrew:
            return CharKind::Unspaced;
        case QChar::Script_Cyrillic:
        case QChar::Script_Greek:
        case QChar::Script_Armenian:
        case QChar::Script_Georgian:
        case QChar::Script_Devanagari:
        case QChar::Script_Bengali:
        case QChar::Script_Gurmukhi:
        case QChar::Script_Gujarati:
        case QChar::Script_Oriya:
        case QChar::Script_Tamil:
        case QChar::Script_Telugu:
        case QChar::Script_Kannada:
        case QChar::Script_Malayalam:
        case QChar::Script_Sinhala:
            return CharKind::Inflected;
        default:
            return CharKind::Word;
    }
}

/// Code point starting at `pos`; 0 past the end.
inline char32_t code_point_at(const QString& s, qsizetype pos) {
    if (pos < 0 || pos >= s.size())
        return 0;
    const QChar c = s.at(pos);
    if (c.isHighSurrogate() && pos + 1 < s.size() && s.at(pos + 1).isLowSurrogate())
        return QChar::surrogateToUcs4(c, s.at(pos + 1));
    return c.unicode();
}

/// Code point ending just before `pos`; 0 at the start.
inline char32_t code_point_before(const QString& s, qsizetype pos) {
    if (pos <= 0 || pos > s.size())
        return 0;
    const QChar c = s.at(pos - 1);
    if (c.isLowSurrogate() && pos >= 2 && s.at(pos - 2).isHighSurrogate())
        return QChar::surrogateToUcs4(s.at(pos - 2), c);
    return c.unicode();
}

inline bool is_digit_at(const QString& s, qsizetype pos) {
    return pos >= 0 && pos < s.size() && s.at(pos).isDigit();
}

inline bool is_number_separator_at(const QString& s, qsizetype pos) {
    return pos >= 0 && pos < s.size() && (s.at(pos) == QLatin1Char('.') || s.at(pos) == QLatin1Char(','));
}

/// Everyday words nobody watches as words; in capitals they are tickers (ON, ALL, SO, NOW)
/// or abbreviations (IT, US, WHO).
inline const QSet<QString>& everyday_words() {
    static const QSet<QString> words = {
        "a",   "all", "am",  "an",  "and", "any", "are", "as",  "at",  "be",   "by",   "can",  "do",   "for",
        "go",  "has", "he",  "her", "his", "how", "i",   "if",  "in",  "is",   "it",   "its",  "me",   "my",
        "new", "no",  "not", "now", "of",  "off", "on",  "one", "or",  "our",  "out",  "own",  "she",  "so",
        "the", "to",  "two", "up",  "us",  "was", "we",  "who", "you", "that", "they", "this", "well", "with",
    };
    return words;
}

inline bool typed_in_capitals(const QString& word) {
    for (const QChar c : word)
        if (c < QLatin1Char('A') || c > QLatin1Char('Z'))
            return false;
    return !word.isEmpty();
}

} // namespace detail

/// A news text prepared once, then searched for any number of phrases.
struct SearchText {
    QString folded; ///< upper / lower case removed
    QString cased;  ///< as written

    SearchText() = default;
    explicit SearchText(const QString& text) : cased(detail::unified(text)) { folded = detail::folded(cased); }

    /// Headline and summary; the line break between them keeps a phrase from matching across the two.
    static SearchText of_article(const QString& headline, const QString& summary) {
        SearchText t;
        t.cased = detail::unified(headline) + QLatin1Char('\n') + detail::unified(summary);
        t.folded = detail::folded(t.cased);
        return t;
    }
};

/// One word or phrase as the user typed it.
class Phrase {
  public:
    Phrase() = default;
    explicit Phrase(const QString& typed) {
        const QString plain = detail::unified(typed);
        capitals_only_ = detail::typed_in_capitals(plain) && detail::everyday_words().contains(plain.toLower());
        text_ = capitals_only_ ? plain : detail::folded(plain);
        // Where a space and a hyphen stand for each other.
        for (qsizetype i = 1; i + 1 < text_.size(); ++i) {
            const QChar c = text_.at(i);
            if (c == QLatin1Char(' ') || (c == QLatin1Char('-') && !beside_single_letter(i)))
                joins_.append(i);
        }
        head_ = joins_.isEmpty() ? text_ : text_.left(joins_.first());
    }

    bool is_empty() const { return text_.isEmpty(); }

    bool found_in(const SearchText& article) const {
        if (text_.isEmpty())
            return false;
        const QString& text = capitals_only_ ? article.cased : article.folded;
        for (qsizetype at = text.indexOf(head_); at >= 0; at = text.indexOf(head_, at + 1)) {
            if (rest_fits(text, at) && whole_word(text, at, at + text_.size()))
                return true;
        }
        return false;
    }

  private:
    static bool is_word(char32_t c) { return detail::char_kind(c) != detail::CharKind::Break; }

    /// The hyphen at `at` touches a one-letter word ("a-share", "t-mobile") or no word at all.
    bool beside_single_letter(qsizetype at) const {
        const char32_t left = detail::code_point_before(text_, at);
        const char32_t right = detail::code_point_at(text_, at + 1);
        if (!is_word(left) || !is_word(right))
            return true;
        const bool left_alone = QChar::isLetter(left) && !is_word(detail::code_point_before(text_, at - 1));
        const bool right_alone = QChar::isLetter(right) && !is_word(detail::code_point_at(text_, at + 2));
        return left_alone || right_alone;
    }

    bool rest_fits(const QString& text, qsizetype at) const {
        if (at + text_.size() > text.size())
            return false;
        qsizetype from = head_.size();
        for (qsizetype j = 0; j < joins_.size(); ++j) {
            const QChar c = text.at(at + from);
            if (c != QLatin1Char(' ') && c != QLatin1Char('-'))
                return false;
            ++from;
            const qsizetype to = j + 1 < joins_.size() ? joins_.at(j + 1) : text_.size();
            if (QStringView(text).mid(at + from, to - from) != QStringView(text_).mid(from, to - from))
                return false;
            from = to;
        }
        return true;
    }

    /// Nothing of the same word goes on before `begin` or after `end`.
    bool whole_word(const QString& text, qsizetype begin, qsizetype end) const {
        using detail::CharKind;
        const auto in_word = [](CharKind k) { return k == CharKind::Word || k == CharKind::Inflected; };
        const CharKind first = detail::char_kind(detail::code_point_at(text_, 0));
        const CharKind last = detail::char_kind(detail::code_point_before(text_, text_.size()));
        const CharKind before = detail::char_kind(detail::code_point_before(text, begin));
        const CharKind after = detail::char_kind(detail::code_point_at(text, end));
        if (first != CharKind::Unspaced && in_word(before))
            return false;
        if ((last == CharKind::Break || last == CharKind::Word) && in_word(after))
            return false;
        // "50" is not the 50 of "50,000" or of "1.50".
        if (detail::is_digit_at(text, begin) && detail::is_number_separator_at(text, begin - 1) &&
            detail::is_digit_at(text, begin - 2))
            return false;
        return !(detail::is_digit_at(text, end - 1) && detail::is_number_separator_at(text, end) &&
                 detail::is_digit_at(text, end + 1));
    }

    QString text_;             ///< prepared form, joins still as typed
    QString head_;             ///< text_ up to the first join: what is searched for
    QVector<qsizetype> joins_; ///< offsets where a space or a hyphen fits
    bool capitals_only_ = false;
};

/// Several words or phrases; one of them is enough. Blank entries are ignored.
class PhraseSet {
  public:
    PhraseSet() = default;
    explicit PhraseSet(const QStringList& typed) {
        for (const QString& t : typed) {
            Phrase p(t);
            if (!p.is_empty())
                phrases_.append(p);
        }
    }

    bool is_empty() const { return phrases_.isEmpty(); }

    bool any_in(const SearchText& article) const {
        for (const Phrase& p : phrases_)
            if (p.found_in(article))
                return true;
        return false;
    }

  private:
    QVector<Phrase> phrases_;
};

} // namespace fincept::services::news_rules
