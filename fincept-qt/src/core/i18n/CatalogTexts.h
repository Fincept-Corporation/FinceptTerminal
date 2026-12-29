#pragma once
// catalog_text — the texts of the component and connector catalogues in the user's language.

#include <QString>

namespace fincept::i18n {

/// `english`: a title, description, category, region or hint as the catalogue file has it. Returned as it is
/// when there is no translation. Keep ids and filters on the English text.
QString catalog_text(const QString& english);

} // namespace fincept::i18n
