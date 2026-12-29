#pragma once
// TEST STUB for tst_cloud_turn_resume: the chat service as CloudTurnDriver uses it. The
// "server's" conversation is a list the test edits.

#include "screens/chat_mode/ChatModeTypes.h"

#include <QString>
#include <QVector>

#include <functional>

namespace fincept::chat_mode {

class ChatModeService {
  public:
    static ChatModeService& instance() {
        static ChatModeService s;
        return s;
    }

    QVector<ChatMessage> conversation;
    int lookups = 0;

    void load_session(const QString&, std::function<void(bool, ChatSession, QVector<ChatMessage>, QString, int)> cb) {
        ++lookups;
        cb(true, {}, conversation, {}, 200);
    }
    void create_session(const QString&, std::function<void(bool, ChatSession, QString)> cb) { cb(false, {}, {}); }
    void refresh_credit_balance(int) {}
    void report_credit_balance(double) {}
};

} // namespace fincept::chat_mode
