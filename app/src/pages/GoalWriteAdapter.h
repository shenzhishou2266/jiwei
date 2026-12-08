// 目标写流程的生产 adapter：把 `GoalMutationRequest` 翻成一次 `GoalRepository::edit()`。
//
// 这是唯一同时认识“写流程的值”与 GoalRepository / MutationResult 的一层：
//   - `edit()` 返回 false（句柄没拿到，body 没执行）→ `opened = false` + 一句人话原因；
//   - body 执行了 → 把核心的 `MutationResult` 原样搬进 `GoalMutationOutcome`。
//
// 不进 `jiwei_app_common`：那一册被几十条纯口径测试共用，不该带上 FFI 写会话。
#pragma once

#include "pages/GoalMutationFlow.h"

namespace jiwei
{

class GoalRepository;

class RepositoryGoalWriter
{
public:
    explicit RepositoryGoalWriter(const GoalRepository *goals) : m_goals(goals) {}

    GoalMutationOutcome write(const GoalMutationRequest &request);

private:
    const GoalRepository *m_goals = nullptr;
};

} // namespace jiwei
