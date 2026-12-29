#include "services/llm/LlmCostLedger.h"

#include "core/logging/Logger.h"
#include "python/PythonRunner.h"
#include "storage/repositories/SettingsRepository.h"

#include <QFile>

namespace fincept::ai_chat {

namespace {
constexpr const char* kLlmCostTag = "LlmCost";
constexpr const char* kLlmCostKey = "llm/cost_book";
constexpr const char* kLlmCostCategory = "llm";
} // namespace

const ModelPrices& model_prices() {
    static const ModelPrices prices = []() {
        QFile file(python::PythonRunner::instance().scripts_dir() +
                   QStringLiteral("/agents/finagent_core/model_prices.json"));
        ModelPrices p;
        if (file.open(QIODevice::ReadOnly))
            p = ModelPrices::from_json(file.readAll());
        if (p.is_empty())
            LOG_WARN(kLlmCostTag, "The price list of the models could not be read: costs are shown as not known");
        return p;
    }();
    return prices;
}

LlmCostLedger& LlmCostLedger::instance() {
    static LlmCostLedger ledger;
    return ledger;
}

bool LlmCostLedger::load() {
    if (loaded_)
        return true;
    const auto stored = SettingsRepository::instance().get(QString::fromLatin1(kLlmCostKey));
    if (stored.is_err()) {
        LOG_WARN(kLlmCostTag, logf("The stored costs could not be read", {{"error", stored.error()}}));
        return false;
    }
    loaded_ = true;
    if (stored.value().isEmpty())
        return true;
    if (auto book = CostBook::from_json(stored.value().toUtf8())) {
        book->merge(book_); // what was counted while the database could not be read
        book_ = *book;
    } else {
        LOG_ERROR(kLlmCostTag, "The stored costs are damaged: counting starts again");
    }
    return true;
}

void LlmCostLedger::store() {
    if (!load())
        return; // kept in memory, written with the next answer
    const auto r = SettingsRepository::instance().set(
        QString::fromLatin1(kLlmCostKey), QString::fromUtf8(book_.to_json()), QString::fromLatin1(kLlmCostCategory));
    if (r.is_err())
        LOG_WARN(kLlmCostTag, logf("The costs could not be stored", {{"error", r.error()}}));
}

void LlmCostLedger::add(const QString& chat, const AnswerCost& cost) {
    const QDateTime now = QDateTime::currentDateTime();
    book_.add(chat, now.date(), cost, now);
    store();
    emit changed();
}

void LlmCostLedger::forget_chat(const QString& chat) {
    load();
    if (book_.chats.remove(chat))
        store();
}

CostSum LlmCostLedger::chat(const QString& id) {
    load();
    return book_.chats.value(id);
}

CostSum LlmCostLedger::today() {
    load();
    return book_.day(QDate::currentDate());
}

QDateTime LlmCostLedger::since() {
    load();
    return book_.since;
}

} // namespace fincept::ai_chat
