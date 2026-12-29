// src/screens/excel/XlsxXml.cpp
#include "screens/excel/XlsxXml.h"

#include <QStringDecoder>
#include <QXmlStreamReader>

#include <algorithm>
#include <cstring>

namespace fincept::screens::xlsx {

namespace {

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

int hex_digit(QChar c) {
    const ushort u = c.unicode();
    if (u >= '0' && u <= '9')
        return u - '0';
    if (u >= 'a' && u <= 'f')
        return u - 'a' + 10;
    if (u >= 'A' && u <= 'F')
        return u - 'A' + 10;
    return -1;
}

/// "_xHHHH_" at `i`: its code unit, else -1.
int office_escape_at(const QString& s, qsizetype i) {
    if (i + 7 > s.size() || s[i] != QLatin1Char('_') || s[i + 1] != QLatin1Char('x') || s[i + 6] != QLatin1Char('_'))
        return -1;
    int code = 0;
    for (int k = 2; k < 6; ++k) {
        const int h = hex_digit(s[i + k]);
        if (h < 0)
            return -1;
        code = code * 16 + h;
    }
    return code;
}

/// Character data as an XML reader sees it: a line break is one '\n'.
QString plain_run(QByteArrayView raw) {
    QString s = QString::fromUtf8(raw);
    if (s.contains(QLatin1Char('\r'))) {
        s.replace(QLatin1String("\r\n"), QLatin1String("\n"));
        s.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    }
    return s;
}

void append_decoded(QString& out, QByteArrayView raw) {
    qsizetype i = 0;
    qsizetype run = 0;
    while (i < raw.size()) {
        if (raw[i] != '&') {
            ++i;
            continue;
        }
        out += plain_run(raw.sliced(run, i - run));
        const qsizetype semi = raw.indexOf(';', i);
        if (semi < 0) { // not an entity: keep the text as it is
            run = i;
            i = raw.size();
            break;
        }
        const QByteArrayView name = raw.sliced(i + 1, semi - i - 1);
        if (name == "amp")
            out += QLatin1Char('&');
        else if (name == "lt")
            out += QLatin1Char('<');
        else if (name == "gt")
            out += QLatin1Char('>');
        else if (name == "quot")
            out += QLatin1Char('"');
        else if (name == "apos")
            out += QLatin1Char('\'');
        else if (name.startsWith('#')) {
            const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
            bool ok = false;
            const uint code = name.sliced(hex ? 2 : 1).toUInt(&ok, hex ? 16 : 10);
            if (ok && code > 0 && code <= 0x10FFFF)
                out += QString::fromUcs4(reinterpret_cast<const char32_t*>(&code), 1);
        }
        i = semi + 1;
        run = i;
    }
    out += plain_run(raw.sliced(run, raw.size() - run));
}

struct AttrSpan {
    qsizetype begin = -1; // of the white space in front
    qsizetype value = 0;
    qsizetype value_end = 0;
    qsizetype end = 0; // one past the closing quote
};

/// Locate an attribute inside a start tag's bytes. `whole_name` compares the
/// qualified name, otherwise the prefix is ignored.
AttrSpan find_attr(QByteArrayView tag, qsizetype from, const char* name, bool whole_name) {
    const qsizetype want = static_cast<qsizetype>(std::strlen(name));
    qsizetype i = from;
    while (i < tag.size()) {
        const qsizetype lead = i;
        while (i < tag.size() && is_space(tag[i]))
            ++i;
        if (i >= tag.size() || tag[i] == '>' || tag[i] == '/')
            break;
        const qsizetype n0 = i;
        qsizetype local = i;
        while (i < tag.size() && tag[i] != '=' && !is_space(tag[i]) && tag[i] != '>') {
            if (tag[i] == ':')
                local = i + 1;
            ++i;
        }
        const qsizetype n1 = i;
        while (i < tag.size() && is_space(tag[i]))
            ++i;
        if (i >= tag.size() || tag[i] != '=')
            break; // malformed
        ++i;
        while (i < tag.size() && is_space(tag[i]))
            ++i;
        if (i >= tag.size() || (tag[i] != '"' && tag[i] != '\''))
            break;
        const char quote = tag[i];
        const qsizetype v0 = i + 1;
        const qsizetype v1 = tag.indexOf(quote, v0);
        if (v1 < 0)
            break;
        i = v1 + 1;
        const qsizetype start = whole_name ? n0 : local;
        if (n1 - start == want && std::memcmp(tag.data() + start, name, static_cast<size_t>(want)) == 0)
            return {lead, v0, v1, i};
    }
    return {};
}

qsizetype end_of_tag_name(QByteArrayView tag) {
    qsizetype i = 1;
    while (i < tag.size() && !is_space(tag[i]) && tag[i] != '>' && tag[i] != '/')
        ++i;
    return i;
}

} // namespace

// ── Scanner ──────────────────────────────────────────────────────────────────

qsizetype XmlScan::after(const char* terminator, qsizetype from) const {
    const qsizetype at = xml_.indexOf(terminator, from);
    return at < 0 ? -1 : at + static_cast<qsizetype>(std::strlen(terminator));
}

bool XmlScan::next(XmlTag* tag) {
    const char* d = xml_.constData();
    const qsizetype n = xml_.size();
    while (pos_ < n) {
        const void* hit = std::memchr(d + pos_, '<', static_cast<size_t>(n - pos_));
        if (!hit) {
            pos_ = n;
            return false;
        }
        const qsizetype b = static_cast<const char*>(hit) - d;
        if (b + 1 >= n)
            return fail();
        if (d[b + 1] == '?') {
            const qsizetype e = after("?>", b + 2);
            if (e < 0)
                return fail();
            pos_ = e;
            continue;
        }
        if (d[b + 1] == '!') {
            qsizetype e = -1;
            if (n - b >= 4 && std::memcmp(d + b, "<!--", 4) == 0)
                e = after("-->", b + 4);
            else if (n - b >= 9 && std::memcmp(d + b, "<![CDATA[", 9) == 0)
                e = after("]]>", b + 9);
            if (e < 0)
                return fail(); // includes a DOCTYPE, which no Office part has
            pos_ = e;
            continue;
        }
        qsizetype i = b + 1;
        const bool closing = d[i] == '/';
        if (closing)
            ++i;
        const qsizetype name = i;
        qsizetype local = i;
        while (i < n && !is_space(d[i]) && d[i] != '>' && d[i] != '/') {
            if (d[i] == ':')
                local = i + 1;
            ++i;
        }
        const qsizetype name_end = i;
        if (name_end == local)
            return fail();
        char quote = 0;
        for (; i < n; ++i) {
            const char c = d[i];
            if (quote) {
                if (c == quote)
                    quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '>') {
                break;
            }
        }
        if (i >= n)
            return fail();
        tag->begin = b;
        tag->end = i + 1;
        tag->name = name;
        tag->local = local;
        tag->name_end = name_end;
        tag->closing = closing;
        tag->empty = !closing && d[i - 1] == '/';
        pos_ = i + 1;
        return true;
    }
    return false;
}

qsizetype XmlScan::skip(const XmlTag& open) {
    if (open.empty)
        return open.end;
    int depth = 1;
    XmlTag t;
    while (next(&t)) {
        if (t.closing) {
            if (--depth == 0)
                return t.begin;
        } else if (!t.empty) {
            ++depth;
        }
    }
    failed_ = true;
    return -1;
}

bool XmlScan::is(const XmlTag& tag, const char* local_name) const {
    const qsizetype len = tag.name_end - tag.local;
    return static_cast<qsizetype>(std::strlen(local_name)) == len &&
           std::memcmp(xml_.constData() + tag.local, local_name, static_cast<size_t>(len)) == 0;
}

QByteArrayView XmlScan::attr(const XmlTag& tag, const char* local_name) const {
    const QByteArrayView bytes(xml_.constData() + tag.begin, tag.end - tag.begin);
    const AttrSpan a = find_attr(bytes, tag.name_end - tag.begin, local_name, false);
    return a.begin < 0 ? QByteArrayView() : bytes.sliced(a.value, a.value_end - a.value);
}

QString XmlScan::attr_text(const XmlTag& tag, const char* local_name) const {
    QString out;
    append_decoded(out, attr(tag, local_name));
    return out;
}

QByteArray XmlScan::prefix(const XmlTag& tag) const {
    return xml_.mid(tag.name, tag.local - tag.name);
}

// ── Text ─────────────────────────────────────────────────────────────────────

QString xml_text(const QByteArray& xml, qsizetype from, qsizetype to) {
    QString out;
    const QByteArrayView all(xml);
    qsizetype i = from;
    while (i < to) {
        qsizetype lt = all.indexOf('<', i);
        if (lt < 0 || lt > to)
            lt = to;
        if (lt > i)
            append_decoded(out, all.sliced(i, lt - i));
        if (lt >= to)
            break;
        if (all.sliced(lt).startsWith("<![CDATA[")) {
            qsizetype e = all.indexOf("]]>", lt + 9);
            if (e < 0 || e > to)
                e = to;
            out += plain_run(all.sliced(lt + 9, e - lt - 9));
            i = std::min(e + 3, to);
        } else if (all.sliced(lt).startsWith("<!--")) {
            const qsizetype e = all.indexOf("-->", lt + 4);
            i = e < 0 ? to : std::min(e + 3, to);
        } else {
            const qsizetype e = all.indexOf('>', lt);
            i = e < 0 ? to : std::min(e + 1, to);
        }
    }
    return out;
}

QByteArray xml_escape(const QString& text) {
    QString out;
    out.reserve(text.size() + 16);
    for (const QChar c : text) {
        switch (c.unicode()) {
            case '&':
                out += QLatin1String("&amp;");
                break;
            case '<':
                out += QLatin1String("&lt;");
                break;
            case '>':
                out += QLatin1String("&gt;");
                break;
            case '"':
                out += QLatin1String("&quot;");
                break;
            default:
                out += c;
                break;
        }
    }
    return out.toUtf8();
}

QString decode_office_escapes(const QString& text) {
    if (!text.contains(QLatin1String("_x")))
        return text;
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size();) {
        const int code = office_escape_at(text, i);
        if (code >= 0) {
            out += QChar(static_cast<ushort>(code));
            i += 7;
        } else {
            out += text[i++];
        }
    }
    return out;
}

QString encode_office_escapes(const QString& text) {
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        const ushort u = c.unicode();
        bool escape = false;
        if (c.isHighSurrogate()) {
            if (i + 1 < text.size() && text[i + 1].isLowSurrogate()) {
                out += c;
                out += text[++i];
                continue;
            }
            escape = true;
        } else if (c.isLowSurrogate() || u == 0xFFFE || u == 0xFFFF) {
            escape = true;
        } else if (u < 0x20 && u != '\t' && u != '\n') {
            escape = true; // '\r' too: an XML reader would turn it into '\n'
        } else if (c == QLatin1Char('_') && office_escape_at(text, i) >= 0) {
            escape = true; // text that merely looks like an escape
        }
        if (escape)
            out += QLatin1String("_x") + QString::number(u, 16).toUpper().rightJustified(4, QLatin1Char('0')) +
                   QLatin1Char('_');
        else
            out += c;
    }
    return out;
}

// ── Editing tags ─────────────────────────────────────────────────────────────

QByteArray with_attr(const QByteArray& tag_bytes, const char* name, const QByteArray& value) {
    const AttrSpan a = find_attr(tag_bytes, end_of_tag_name(tag_bytes), name, true);
    QByteArray out = tag_bytes;
    if (a.begin >= 0) {
        out.replace(a.value, a.value_end - a.value, value);
        return out;
    }
    qsizetype at = out.size() - 1; // before '>' or '/>'
    if (at > 0 && out[at - 1] == '/')
        --at;
    out.insert(at, QByteArray(" ") + name + "=\"" + value + '"');
    return out;
}

QByteArray without_attr(const QByteArray& tag_bytes, const char* name) {
    const AttrSpan a = find_attr(tag_bytes, end_of_tag_name(tag_bytes), name, true);
    if (a.begin < 0)
        return tag_bytes;
    QByteArray out = tag_bytes;
    out.remove(a.begin, a.end - a.begin);
    return out;
}

bool xml_well_formed(const QByteArray& xml) {
    QXmlStreamReader reader(xml);
    while (!reader.atEnd())
        reader.readNext();
    return !reader.hasError();
}

QByteArray xml_as_utf8(const QByteArray& part, bool* was_utf8) {
    if (was_utf8)
        *was_utf8 = true;
    if (part.startsWith("\xEF\xBB\xBF"))
        return part.mid(3);
    const bool le = part.startsWith("\xFF\xFE");
    const bool be = part.startsWith("\xFE\xFF");
    if (le || be) {
        if (was_utf8)
            *was_utf8 = false;
        QStringDecoder decode(le ? QStringDecoder::Utf16LE : QStringDecoder::Utf16BE);
        const QString text = decode(part.mid(2));
        return decode.hasError() ? QByteArray() : text.toUtf8();
    }
    // The declaration, when there is one, is ASCII in every other encoding we accept.
    const qsizetype decl_end = part.startsWith("<?xml") ? part.indexOf("?>") : -1;
    if (decl_end > 0) {
        const QByteArray decl = part.left(decl_end).toLower();
        const qsizetype at = decl.indexOf("encoding");
        if (at > 0 && !decl.contains("utf-8") && !decl.contains("utf8") && !decl.contains("us-ascii"))
            return {};
    }
    return part;
}

} // namespace fincept::screens::xlsx
