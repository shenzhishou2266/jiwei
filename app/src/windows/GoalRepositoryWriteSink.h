// 写回端口的生产实现：把 `BoardWriteSink` 接到 `GoalRepository::Edit` 上。
//
// 这是写回 module 的 adapter——只做“三个落点 → 三个写入方法”的翻译，
// 准入、trim、凭据与文案都在 `windows/BoardWriteBack.h`。
// 放在 app 目标里（不进 `jiwei_app_common`）：它认识 GoalRepository 与 FFI 聚合。
#pragma once

#include "windows/BoardWriteBack.h"

namespace jiwei
{

class GoalRepository;

class GoalRepositoryWriteSink : public BoardWriteSink
{
public:
    explicit GoalRepositoryWriteSink(const GoalRepository *goals);

    BoardWriteOutcome write(BoardWriteBackKind kind, const QString &goalId,
                            const QString &text) override;

private:
    const GoalRepository *m_goals = nullptr;
};

} // namespace jiwei
