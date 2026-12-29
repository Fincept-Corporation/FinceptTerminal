#pragma once
// AiChatNote.h — the note an answer becomes ("NOTE" under an answer): the answer as it was written, and
// below it what was asked, who answered and when. Pure (Qt Core); covered by tests/tst_ai_chat_wire.cpp.

#include "screens/ai_chat/AiChatTypes.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace fincept::screens::aichat {

struct AnswerNote {
    QString title;
    QString content; ///< Markdown
    QStringList tickers;
    int words = 0;
};

namespace note_detail {

inline QString shorten(QString text, qsizetype most) {
    text = text.simplified();
    return text.size() <= most ? text : text.left(most - 1).trimmed() + QChar(0x2026);
}

/// The first heading, else the first line of text. Tables, code and rules are no titles.
inline QString title_of(const QString& markdown) {
    static const QRegularExpression marks(QStringLiteral("^(?:#{1,6}\\s+|>\\s*|[-*+]\\s+|\\d+[.)]\\s+)+"));
    static const QRegularExpression words(QStringLiteral("[\\p{L}\\p{N}]"));
    QString first;
    bool code = false;
    for (const QString& raw : markdown.split(QLatin1Char('\n'))) {
        QString line = raw.trimmed();
        if (line.startsWith(QLatin1String("```")) || line.startsWith(QLatin1String("~~~"))) {
            code = !code;
            continue;
        }
        if (code || line.startsWith(QLatin1Char('|')))
            continue;
        const bool heading = line.startsWith(QLatin1Char('#'));
        line.remove(marks);
        line.remove(QLatin1String("**")).remove(QLatin1String("__")).remove(QLatin1Char('`'));
        while (heading && line.endsWith(QLatin1Char('#')))
            line.chop(1);
        if (!words.match(line).hasMatch())
            continue;
        if (heading)
            return shorten(line, 80);
        if (first.isEmpty())
            first = shorten(line, 80);
    }
    return first;
}

} // namespace note_detail

/// `question`: the message it answers, may be null. `who` (turn_speaker) answered it, and `when`, as the user
/// reads times.
inline AnswerNote note_of_answer(const Turn& answer, const Turn* question, const QString& chat_title,
                                 const QString& who, const QString& when) {
    AnswerNote note;
    const QString body = answer.text.trimmed();
    note.title = note_detail::title_of(body);
    if (note.title.isEmpty() && question)
        note.title = note_detail::shorten(question->text, 80);
    if (note.title.isEmpty())
        note.title = QCoreApplication::translate("AiChatNote", "AI Chat answer");

    QStringList below;
    if (answer.state == TurnState::Stopped)
        below << QCoreApplication::translate("AiChatNote", "The answer was stopped before its end.");
    if (question && !question->text.trimmed().isEmpty())
        below << QCoreApplication::translate("AiChatNote", "Asked: %1").arg(note_detail::shorten(question->text, 400));
    if (question) {
        QStringList with;
        for (const Attachment& a : question->attachments) {
            if (!a.name.isEmpty() && !with.contains(a.name))
                with << a.name;
            if (a.kind == Attachment::Kind::Symbol && !a.ref.isEmpty() && !note.tickers.contains(a.ref.toUpper()))
                note.tickers << a.ref.toUpper();
        }
        if (!with.isEmpty())
            below << QCoreApplication::translate("AiChatNote", "With: %1").arg(with.join(QStringLiteral(", ")));
    }
    // A model can be wrong, and the note will be read without the chat around it.
    below << QCoreApplication::translate("AiChatNote", "Saved from AI Chat “%1”. Answered by %2, %3.")
                 .arg(chat_title, who, when);
    note.content = body + QStringLiteral("\n\n---\n") + below.join(QStringLiteral("  \n"));
    static const QRegularExpression space(QStringLiteral("\\s+"));
    note.words = int(note.content.split(space, Qt::SkipEmptyParts).size());
    return note;
}

} // namespace fincept::screens::aichat
