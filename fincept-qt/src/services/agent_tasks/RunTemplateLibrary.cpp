// RunTemplateLibrary.cpp — built-in + user task templates and the preparation
// of a run request before it starts (WP6). See the header.

#include "services/agent_tasks/RunTemplateLibrary.h"

#include "core/logging/Logger.h"
#include "services/agent_tasks/ScheduleLogic.h"
#include "services/agent_tasks/TaskRunStore.h"
#include "services/llm/LlmService.h"
#include "services/llm/ModelCatalog.h"
#include "services/llm/OwnDataLoader.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QPointer>
#include <QThreadPool>
#include <QUuid>

#include <algorithm>

namespace fincept::agent_tasks {

namespace run_template_library_detail {

constexpr const char* kRtlTag = "RunTemplates";
constexpr qsizetype kRtlMaxTableChars = 24000; ///< of one portfolio or watchlist, about 200 rows

QString rtl_tr(const char* text, const char* disambiguation = nullptr, int n = -1) {
    return QCoreApplication::translate("fincept::agent_tasks::RunTemplateLibrary", text, disambiguation, n);
}

void rtl_post(QObject* ctx, std::function<void()> fn) {
    QPointer<QObject> guard(ctx);
    const bool has_ctx = ctx != nullptr;
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [guard, has_ctx, fn = std::move(fn)]() {
            if (has_ctx && !guard)
                return;
            fn();
        },
        Qt::QueuedConnection);
}

/// Append the table of a portfolio or watchlist to the task; `to_come`: how many more follow.
/// Without anything in it the task would be about nothing, so that is an error.
void rtl_add_own_data(RunTemplateLibrary::Prepared& p, const ai_chat::OwnData& data, int to_come) {
    const bool is_portfolio = data.kind == ai_chat::OwnData::Kind::Portfolio;
    const QString name = data.name.isEmpty() ? data.id : data.name;
    if (!data.ok()) {
        p.error = (is_portfolio ? rtl_tr("The holdings of “%1” could not be read: %2")
                                : rtl_tr("The watchlist “%1” could not be read: %2"))
                      .arg(name, data.error);
        return;
    }
    const qsizetype room = std::min(kRunPromptMaxChars - p.request.prompt.size(), attached_text_room(p.request.engine));
    const ai_chat::OwnDataTable table =
        data.table(std::clamp<qsizetype>(room / (1 + to_come) - 100, 1500, kRtlMaxTableChars));
    if (table.total == 0) {
        p.error = (is_portfolio ? rtl_tr("The portfolio “%1” has no holdings. Add some in the Portfolio screen first.")
                                : rtl_tr("The watchlist “%1” is empty. Add symbols in the Watchlist screen first."))
                      .arg(name);
        return;
    }
    p.request.prompt += QStringLiteral("\n\n") + table.text;
    p.notes << (is_portfolio ? rtl_tr("%n holding(s) of “%1” were added to the task.", nullptr, table.listed)
                             : rtl_tr("%n symbol(s) of “%1” were added to the task.", nullptr, table.listed))
                   .arg(name);
}

} // namespace run_template_library_detail

using namespace run_template_library_detail;

qsizetype attached_text_room(const QString& engine) {
    if (engine != QLatin1String(kEngineLocal))
        return kRunPromptMaxChars;
    const ResolvedLlmProfile p = ai_chat::LlmService::instance().resolve_profile(QStringLiteral("agent"));
    return ai_chat::ModelCatalog::attached_text_limit(p.provider, p.model_id);
}

struct RunTemplateLibrary::Impl {
    RunTemplateLibrary* q = nullptr;
    QThreadPool* worker = nullptr;
    bool loading = false;
    bool loaded = false;
    QVector<RunTemplate> user;
};

RunTemplateLibrary& RunTemplateLibrary::instance() {
    static RunTemplateLibrary s;
    return s;
}

RunTemplateLibrary::RunTemplateLibrary() : QObject(nullptr), d_(std::make_unique<Impl>()) {
    d_->q = this;
    d_->worker = new QThreadPool(this);
    d_->worker->setMaxThreadCount(1);
    if (auto* app = QCoreApplication::instance()) {
        if (thread() != app->thread())
            moveToThread(app->thread());
        connect(app, &QCoreApplication::aboutToQuit, this, [this]() { d_->worker->waitForDone(3000); });
    }
}

RunTemplateLibrary::~RunTemplateLibrary() = default;

void RunTemplateLibrary::ensure_loaded() {
    if (d_->loaded || d_->loading)
        return;
    d_->loading = true;
    QPointer<RunTemplateLibrary> self(this);
    d_->worker->start([self]() {
        auto r = TaskRunStore::instance().load_templates();
        QVector<RunTemplate> list;
        if (r.is_ok()) {
            for (const StoredRunTemplate& s : r.value()) {
                RunTemplate t = run_template_from_json(s.json);
                t.id = s.id;
                if (t.title.isEmpty())
                    t.title = s.title;
                t.created_at_ms = s.created_at_ms;
                t.updated_at_ms = s.updated_at_ms;
                t.user_defined = true;
                t.category = rtl_tr("My templates");
                list.append(t);
            }
        } else {
            LOG_WARN(kRtlTag, QStringLiteral("Loading user templates failed: %1").arg(QString::fromStdString(r.error())));
        }
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, list]() {
                if (!self)
                    return;
                self->d_->user = list;
                self->d_->loaded = true;
                self->d_->loading = false;
                emit self->templates_changed();
            },
            Qt::QueuedConnection);
    });
}

bool RunTemplateLibrary::is_loaded() const {
    return d_->loaded;
}

QVector<RunTemplate> RunTemplateLibrary::templates() const {
    QVector<RunTemplate> out = run_templates();
    out += user_templates();
    return out;
}

QVector<RunTemplate> RunTemplateLibrary::user_templates() const {
    QVector<RunTemplate> out = d_->user;
    std::sort(out.begin(), out.end(), [](const RunTemplate& a, const RunTemplate& b) {
        return QString::compare(a.title, b.title, Qt::CaseInsensitive) < 0;
    });
    return out;
}

std::optional<RunTemplate> RunTemplateLibrary::find(const QString& id) const {
    if (id.isEmpty())
        return std::nullopt;
    for (const RunTemplate& t : d_->user)
        if (t.id == id)
            return t;
    return find_run_template(id);
}

void RunTemplateLibrary::save_user_template(RunTemplate t, QObject* ctx, SaveCallback cb) {
    t.title = t.title.trimmed();
    if (t.title.isEmpty() || t.prompt.trimmed().isEmpty()) {
        if (cb)
            rtl_post(ctx, [cb]() { cb(false, {}, rtl_tr("A template needs a name and a task text.")); });
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool is_user = t.id.startsWith(QLatin1String("user:"));
    if (!is_user) {
        if (!t.id.isEmpty())
            t.based_on = t.id;
        t.id = QStringLiteral("user:") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        t.created_at_ms = now;
    }
    t.updated_at_ms = now;
    t.user_defined = true;
    t.category = rtl_tr("My templates");
    StoredRunTemplate row;
    row.id = t.id;
    row.title = t.title;
    row.json = run_template_to_json(t);
    row.created_at_ms = t.created_at_ms > 0 ? t.created_at_ms : now;
    row.updated_at_ms = now;
    QPointer<RunTemplateLibrary> self(this);
    d_->worker->start([self, row, t, ctx, cb]() {
        auto r = TaskRunStore::instance().upsert_template(row);
        const bool ok = r.is_ok();
        const QString err = ok ? QString() : QString::fromStdString(r.error());
        rtl_post(ctx, [self, ok, err, t, cb]() {
            if (self && ok) {
                auto& list = self->d_->user;
                auto it = std::find_if(list.begin(), list.end(), [&t](const RunTemplate& x) { return x.id == t.id; });
                if (it != list.end())
                    *it = t;
                else
                    list.append(t);
                emit self->templates_changed();
            }
            if (cb)
                cb(ok, ok ? t.id : QString(), ok ? QString() : rtl_tr("The template could not be saved: %1").arg(err));
        });
    });
}

void RunTemplateLibrary::delete_user_template(const QString& id, QObject* ctx, ResultCallback cb) {
    if (!id.startsWith(QLatin1String("user:"))) {
        if (cb)
            rtl_post(ctx, [cb]() { cb(false, rtl_tr("Built-in templates cannot be deleted.")); });
        return;
    }
    QPointer<RunTemplateLibrary> self(this);
    d_->worker->start([self, id, ctx, cb]() {
        auto r = TaskRunStore::instance().delete_template(id);
        const bool ok = r.is_ok();
        const QString err = ok ? QString() : QString::fromStdString(r.error());
        rtl_post(ctx, [self, ok, err, id, cb]() {
            if (self && ok) {
                self->d_->user.erase(std::remove_if(self->d_->user.begin(), self->d_->user.end(),
                                                    [&id](const RunTemplate& t) { return t.id == id; }),
                                     self->d_->user.end());
                emit self->templates_changed();
            }
            if (cb)
                cb(ok, ok ? QString() : rtl_tr("The template could not be deleted: %1").arg(err));
        });
    });
}

// ── Preparing a run ──────────────────────────────────────────────────────────

void RunTemplateLibrary::prepare_request(const RunRequest& request, const QString& refill_template_id, QObject* ctx,
                                         PrepareCallback cb) {
    Prepared p;
    p.request = request;
    const QJsonObject context = schedule_logic::expand_relative_dates(request.context, QDate::currentDate());
    if (const auto t = find(refill_template_id)) {
        const RunRequest filled = request_from_template(*t, context);
        p.request.prompt = filled.prompt;
        if (request.title.trimmed().isEmpty() || request.title == t->title)
            p.request.title = filled.title;
        p.request.template_id = t->id;
    } else {
        p.request.prompt = fill_run_template(request.prompt, context);
    }
    p.request.context = context;

    const QString portfolio_id = context.value(QStringLiteral("portfolio_id")).toVariant().toString();
    const QString portfolio_name = context.value(QStringLiteral("portfolio_name")).toString();
    const QString watchlist_id = context.value(QStringLiteral("watchlist_id")).toVariant().toString();
    const QString watchlist_name = context.value(QStringLiteral("watchlist_name")).toString();
    if (portfolio_id.isEmpty() && watchlist_id.isEmpty()) {
        p.ok = true;
        rtl_post(ctx, [cb, p]() {
            if (cb)
                cb(p);
        });
        return;
    }
    // The agent cannot read the terminal's own portfolios and watchlists: their tables go into the
    // task text, one after the other.
    QObject* const life = ctx ? ctx : this;
    const auto task = std::make_shared<Prepared>(p);
    const auto finish = [task, ctx, cb]() {
        QString& prompt = task->request.prompt;
        if (prompt.size() > kRunPromptMaxChars)
            prompt = prompt.left(kRunPromptMaxChars - 80) + QStringLiteral("\n") +
                     rtl_tr("(the rest was cut to fit the task limit)");
        task->ok = task->error.isEmpty();
        rtl_post(ctx, [cb, task]() {
            if (cb)
                cb(*task);
        });
    };
    const auto add_watchlist = [task, finish, life, watchlist_id, watchlist_name]() {
        if (watchlist_id.isEmpty() || !task->error.isEmpty()) {
            finish();
            return;
        }
        ai_chat::load_own_data(ai_chat::OwnData::Kind::Watchlist, watchlist_id, watchlist_name, life,
                               [task, finish](const ai_chat::OwnData& data) {
                                   rtl_add_own_data(*task, data, /*to_come=*/0);
                                   finish();
                               });
    };
    if (portfolio_id.isEmpty()) {
        add_watchlist();
        return;
    }
    ai_chat::load_own_data(ai_chat::OwnData::Kind::Portfolio, portfolio_id, portfolio_name, life,
                           [task, add_watchlist, more = watchlist_id.isEmpty() ? 0 : 1](const ai_chat::OwnData& data) {
                               rtl_add_own_data(*task, data, more);
                               add_watchlist();
                           });
}

} // namespace fincept::agent_tasks
