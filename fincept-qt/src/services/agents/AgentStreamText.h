// src/services/agents/AgentStreamText.h
//
// The text of a streaming agent run as it arrives on the runtime's stdout.
// scripts/agents/finagent_core/stream_text.py writes one chunk per line
// ("TOKEN: <text>"), a backslash as two and a newline as backslash-n; these
// functions are the reverse. Header-only (Qt Core): tests/tst_agent_stream_text.cpp
// reads the same table of cases as the Python tests.
#pragma once

#include <QByteArray>
#include <QChar>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace fincept::services {

/// One stdout line without its line end. Only the line end goes: trimming would
/// also drop the space a token ends with and glue it to the next word.
inline QString agent_stream_line(QByteArray raw) {
    if (raw.endsWith('\n'))
        raw.chop(1);
    if (raw.endsWith('\r'))
        raw.chop(1);
    return QString::fromUtf8(raw);
}

/// The text a chunk line carries after `prefix` ("TOKEN:") and the one space the
/// writer puts behind it. Decoded in one pass from left to right: two replace()
/// calls cannot tell a written-out line break from the "\n" inside "C:\\new".
inline QString agent_stream_text(const QString& line, QLatin1StringView prefix) {
    qsizetype i = prefix.size();
    if (i < line.size() && line.at(i) == QLatin1Char(' '))
        ++i;
    QString text;
    text.reserve(line.size());
    for (; i < line.size(); ++i) {
        const QChar next = i + 1 < line.size() ? line.at(i + 1) : QChar();
        if (line.at(i) == QLatin1Char('\\') && (next == QLatin1Char('\\') || next == QLatin1Char('n'))) {
            text += next == QLatin1Char('n') ? QChar(QLatin1Char('\n')) : next;
            ++i;
        } else {
            text += line.at(i);
        }
    }
    return text;
}

/// What a run had to do without, from its final JSON (main.py `limitations`).
inline QStringList agent_result_limitations(const QJsonObject& result) {
    QStringList out;
    for (const auto& v : result.value(QLatin1StringView("limitations")).toArray())
        out.append(v.toString());
    return out;
}

} // namespace fincept::services
