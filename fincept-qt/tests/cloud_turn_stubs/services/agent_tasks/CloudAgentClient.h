#pragma once
// TEST STUB for tst_cloud_turn_resume: the network client of one cloud turn. It records what
// goes out; the test plays the server through its signals.

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

namespace fincept::agent_tasks {

class CloudAgentClient : public QObject {
    Q_OBJECT
  public:
    inline static QStringList sent; ///< the text of every message that went out
    inline static QPointer<CloudAgentClient> last;

    explicit CloudAgentClient(QObject* parent = nullptr) : QObject(parent) { last = this; }

    void start_turn(const QString&, const QString& message, const QString&, int) {
        sent << message;
        open_ = true;
    }
    void resume_turn(const QString&, const QString& answer, const QString&) {
        sent << answer;
        open_ = true;
    }
    void detach() { open_ = false; }
    bool is_open() const { return open_; }

  signals:
    void sse_event(const QString& name, const QJsonObject& data);
    void closed(bool clean, int http_status, const QString& code, const QString& message);
    void response_started(int http_status);

  private:
    bool open_ = false;
};

} // namespace fincept::agent_tasks
