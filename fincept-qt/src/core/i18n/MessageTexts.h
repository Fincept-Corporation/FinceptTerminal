#pragma once
// message_text — a sentence written in English by a service, a broker or a Python script, in the user's
// language. The widgets that show such messages call it (EmptyState, BaseWidget::set_error, toasts, the order
// ticket, ...), so the code that writes them need not know about languages.
//
//   message_text("Could not read notes.db")  -> the translation of "Could not read %1", with notes.db in it
//
// A sentence that is not in the list comes back as it is. Texts made for the screen use tr() as always.
// Tests: tst_message_texts.

#include <QString>

namespace fincept::i18n {

QString message_text(const QString& english);

} // namespace fincept::i18n
