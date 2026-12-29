// AiChatWire.cpp — a user turn as text: what goes to the model and is stored with the chat, and
// back again for display. See "Attachments / the user envelope" in AiChatTypes.h.
//
// Qt Core only; covered by tests/tst_ai_chat_wire.cpp.

#include "screens/ai_chat/AiChatTypes.h"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>

namespace fincept::screens::aichat {

namespace {

namespace llm = fincept::ai_chat;

const QString kWireSeparator = llm::attached_end();

/// "portfolio \"Growth\"" for the kinds that are the user's own data; empty for the others.
QString wire_data_label(const Attachment& a) {
    if (a.kind == Attachment::Kind::Portfolio)
        return QStringLiteral("portfolio \"") + a.name.simplified() + QLatin1Char('"');
    if (a.kind == Attachment::Kind::Watchlist)
        return QStringLiteral("watchlist \"") + a.name.simplified() + QLatin1Char('"');
    if (a.kind == Attachment::Kind::Screen)
        return QStringLiteral("screen \"") + a.name.simplified() + QLatin1Char('"');
    return {};
}

Attachment::Kind wire_data_kind(const QString& word) {
    return word == QLatin1String("portfolio")   ? Attachment::Kind::Portfolio
           : word == QLatin1String("watchlist") ? Attachment::Kind::Watchlist
                                                : Attachment::Kind::Screen;
}

/// One attached text taken off the front of `s`, as build_user_wire() writes it.
bool take_block(QString& s, Attachment& a) {
    static const QRegularExpression head(
        QStringLiteral("^\\[Attached (file|data): ([^\\n]*), (\\d+) characters\\]\\n\\n"));
    const QRegularExpressionMatch m = head.match(s);
    if (!m.hasMatch())
        return false;
    const qsizetype begin = m.capturedEnd();
    const qsizetype length = m.captured(3).toLongLong();
    if (s.size() < begin + length || s.mid(begin + length, kWireSeparator.size()) != kWireSeparator)
        return false;
    QString what = m.captured(2);
    a = Attachment();
    if (m.captured(1) == QLatin1String("data")) {
        static const QRegularExpression label(QStringLiteral("^(portfolio|watchlist|screen) \"(.*)\"$"));
        const QRegularExpressionMatch lm = label.match(what);
        if (!lm.hasMatch())
            return false;
        a.kind = wire_data_kind(lm.captured(1));
        what = lm.captured(2);
    } else if (what.endsWith(QLatin1String(" (only its beginning)"))) {
        a.truncated = true;
        what.chop(21);
    }
    a.name = what;
    a.content = s.mid(begin, length);
    a.bytes = length;
    s = s.mid(begin + length + kWireSeparator.size());
    return true;
}

/// A file as messages stored it before the header said its length: its end has to be guessed.
bool take_old_file(QString& s, Attachment& a) {
    static const QString hdr = QStringLiteral("[Attached file: ");
    if (!s.startsWith(hdr))
        return false;
    const qsizetype end_hdr = s.indexOf(QStringLiteral("]\n\n"));
    if (end_hdr < 0)
        return false;
    const QString head = s.mid(hdr.size(), end_hdr - hdr.size());
    a = Attachment();
    const qsizetype trunc = head.indexOf(QStringLiteral(" — truncated to the first "));
    a.name = trunc > 0 ? head.left(trunc) : head;
    a.truncated = trunc > 0;
    const QString rest = s.mid(end_hdr + 3);
    // The next file's header after a separator; otherwise the LAST separator ends the final
    // file (its content may contain "---" lines itself).
    qsizetype cut = rest.indexOf(kWireSeparator + hdr);
    if (cut < 0)
        cut = rest.lastIndexOf(kWireSeparator);
    a.bytes = cut < 0 ? rest.size() : cut; // characters sent
    a.content = rest.left(a.bytes);
    s = cut < 0 ? QString() : rest.mid(cut + kWireSeparator.size());
    return true;
}

} // namespace

llm::ChatMedia media_of(const Attachment& a) {
    llm::ChatMedia m;
    m.kind = a.kind == Attachment::Kind::Pdf ? llm::ChatMedia::Kind::Pdf : llm::ChatMedia::Kind::Picture;
    m.file = a.stored;
    m.name = a.name;
    m.pages = a.pages;
    m.as_text = a.as_text;
    return m;
}

Attachment attachment_of(const llm::ChatMedia& m) {
    Attachment a;
    a.kind = m.kind == llm::ChatMedia::Kind::Pdf ? Attachment::Kind::Pdf : Attachment::Kind::Image;
    a.name = m.name;
    a.ref = a.stored = m.file;
    a.pages = m.pages;
    a.as_text = m.as_text;
    return a;
}

QString context_lines(const QVector<Attachment>& context) {
    QStringList lines;
    for (const auto& a : context) {
        switch (a.kind) {
            case Attachment::Kind::Symbol: {
                const QString sym = a.ref.isEmpty() ? a.name : a.ref;
                if (sym.isEmpty())
                    break;
                const QString cls = a.detail.isEmpty() ? QStringLiteral("equity") : a.detail;
                // Prompt text (kept in the history), not UI — deliberately not tr().
                lines << QStringLiteral("[Context: ") + sym + QStringLiteral(" (") + cls + QStringLiteral(")]");
                break;
            }
            case Attachment::Kind::Portfolio:
            case Attachment::Kind::Watchlist:
            case Attachment::Kind::Screen:
                lines << QStringLiteral("[Context: ") + wire_data_label(a) + QStringLiteral(" (id ") + a.ref +
                             QStringLiteral(")]");
                break;
            case Attachment::Kind::File:
            case Attachment::Kind::Image:
            case Attachment::Kind::Pdf:
                break;
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString block_heads(const QVector<Attachment>& attachments) {
    QStringList lines;
    for (const Attachment& a : attachments) {
        if (const QString data = wire_data_label(a); !data.isEmpty()) {
            if (!a.content.isEmpty())
                lines << llm::attached_head(QStringLiteral("data: ") + data, a.content.size());
        } else if (a.kind == Attachment::Kind::File) {
            // Its text is read when the message is sent, so its length is not known yet.
            const bool cut = a.truncated || a.bytes > kAttachMaxChars;
            lines << QStringLiteral("[Attached ") + llm::attached_file_label(a.name, cut) + QStringLiteral(" …]");
        } else if (a.is_media() && !a.stored.isEmpty() && a.problem.isEmpty()) {
            lines << (a.text_chars > 0 ? llm::attached_head(llm::attached_file_label(a.name, a.truncated), a.text_chars)
                                       : llm::media_label(media_of(a)));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString build_user_wire(const QVector<Attachment>& context, const QVector<FilePayload>& files, const QString& typed,
                        const QVector<llm::ChatMedia>& media) {
    QString text;
    for (const Attachment& a : context) {
        const QString data = wire_data_label(a);
        if (!data.isEmpty() && !a.content.isEmpty())
            text += llm::attached_head(QStringLiteral("data: ") + data, a.content.size()) + QStringLiteral("\n\n") +
                    a.content + kWireSeparator;
    }
    // A silently clipped file reads as the whole file, so the model is told when it is one.
    for (const FilePayload& f : files)
        text += llm::attached_file_block(f.name, f.content, f.truncated);
    text += typed;
    const QString ctx = context_lines(context);
    if (!ctx.isEmpty())
        text = ctx + QStringLiteral("\n\n") + text;
    QString lines;
    for (const llm::ChatMedia& m : media)
        lines += llm::media_line(m);
    return lines + text;
}

UserEnvelope parse_user_wire(const QString& stored) {
    UserEnvelope env;
    const llm::SplitMessage with_media = llm::split_media(stored);
    QString s = with_media.text;
    // Context lines ("[Context: …]"), one per line, then a blank line.
    while (s.startsWith(QLatin1String("[Context: "))) {
        const qsizetype nl = s.indexOf(QLatin1Char('\n'));
        const QString line = nl < 0 ? s : s.left(nl);
        if (!line.endsWith(QLatin1Char(']')))
            break;
        const QString inner = line.mid(10, line.size() - 11);
        Attachment a;
        static const QRegularExpression ref_rx(QStringLiteral("^(portfolio|watchlist|screen) \"(.*)\" \\(id (.*)\\)$"));
        const auto rm = ref_rx.match(inner);
        if (rm.hasMatch()) {
            a.kind = wire_data_kind(rm.captured(1));
            a.name = rm.captured(2);
            a.ref = rm.captured(3);
        } else {
            a.kind = Attachment::Kind::Symbol;
            const qsizetype paren = inner.lastIndexOf(QStringLiteral(" ("));
            a.ref = paren > 0 ? inner.left(paren) : inner;
            a.name = a.ref;
            a.detail = paren > 0 ? inner.mid(paren + 2).chopped(inner.endsWith(QLatin1Char(')')) ? 1 : 0) : QString();
        }
        env.chips.append(a);
        s = nl < 0 ? QString() : s.mid(nl + 1);
        while (s.startsWith(QLatin1Char('\n')))
            s.remove(0, 1);
    }
    // Attached texts: header, blank line, content, separator.
    Attachment a;
    while (take_block(s, a) || take_old_file(s, a)) {
        // A portfolio's table belongs to the chip of its context line (they are in the same order).
        const auto named = std::find_if(env.chips.begin(), env.chips.end(), [&a](const Attachment& c) {
            return c.kind == a.kind && c.kind != Attachment::Kind::File && c.name == a.name && c.content.isEmpty();
        });
        if (named != env.chips.end()) {
            named->content = a.content;
            named->bytes = a.bytes;
        } else {
            env.chips.append(a);
        }
    }
    for (const llm::ChatMedia& m : with_media.media)
        env.chips.append(attachment_of(m));
    env.typed = s;
    return env;
}

} // namespace fincept::screens::aichat
