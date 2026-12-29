#pragma once
// ArenaLlmClient — stateless native multi-provider completion client (spec §3.3).
// One complete() call = one decision request. Parallel-safe: each call owns its
// QNetworkReply. Request bodies and reply parsing are pure (ArenaReply.h).
#include "services/alpha_arena/ArenaReply.h"

#include <QNetworkAccessManager>
#include <QObject>

#include <functional>

namespace fincept::arena {

class IArenaLlmClient : public QObject {
    Q_OBJECT
  public:
    using QObject::QObject;
    virtual void complete(const ArenaLlmRequest& req, std::function<void(ArenaLlmResult)> cb) = 0;
};

class ArenaLlmClient : public IArenaLlmClient {
    Q_OBJECT
  public:
    explicit ArenaLlmClient(QObject* parent = nullptr);
    void complete(const ArenaLlmRequest& req, std::function<void(ArenaLlmResult)> cb) override;

  private:
    QNetworkAccessManager* nam_ = nullptr; // GUI-thread QNAM (like LlmService::models_nam_)
};

} // namespace fincept::arena
