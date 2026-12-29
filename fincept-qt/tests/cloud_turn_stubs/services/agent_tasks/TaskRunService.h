#pragma once
// TEST STUB for tst_cloud_turn_resume: CloudTurnDriver.cpp names the run service only for the
// app's network backend, which this suite does not use.

#include "services/agent_tasks/TaskRunTypes.h"

#include <QString>
#include <QVector>

namespace fincept::agent_tasks {

class TaskRunService {
  public:
    static TaskRunService& instance() {
        static TaskRunService s;
        return s;
    }
    const TaskRun* find_run(const QString&) const { return nullptr; }
    QVector<RunStep> steps(const QString&) const { return {}; }
};

} // namespace fincept::agent_tasks
