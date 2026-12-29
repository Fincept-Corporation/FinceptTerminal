#pragma once
// PdfText.h — the text of a PDF, read by scripts/agents/pdf_text.py.
//
// The parsing is pure and tested (tests/tst_chat_media.cpp); read_pdf_text() is in
// ChatMediaStore.cpp.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

class QObject;

namespace fincept::ai_chat {

struct PdfText {
    int pages = 0;       ///< 0 = not known
    QString text;        ///< of all pages, each under its number; empty for scanned pages
    bool locked = false; ///< encrypted, although it opens
    bool needs_password = false;
    QString error; ///< why it could not be read, for the user
};

/// From what the script printed.
inline PdfText parse_pdf_text(const QByteArray& json) {
    PdfText out;
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    out.error = o.value(QLatin1String("error")).toString();
    out.needs_password = o.value(QLatin1String("needs_password")).toBool();
    if (!out.error.isEmpty() || !o.value(QLatin1String("pages")).isArray())
        return out;
    const QJsonArray pages = o.value(QLatin1String("pages")).toArray();
    out.pages = static_cast<int>(pages.size());
    out.locked = o.value(QLatin1String("encrypted")).toBool();
    QStringList parts;
    for (int i = 0; i < pages.size(); ++i) {
        const QString text = pages.at(i).toString();
        if (!text.isEmpty()) // the number lets a model say where it found something
            parts << QStringLiteral("[Page %1]\n").arg(i + 1) + text;
    }
    out.text = parts.join(QStringLiteral("\n\n"));
    return out;
}

/// Read a PDF's text. `done` is called once, later on the GUI thread, and never after `ctx` is
/// gone. GUI thread.
void read_pdf_text(const QByteArray& pdf, QObject* ctx, std::function<void(const PdfText& result)> done);

} // namespace fincept::ai_chat
