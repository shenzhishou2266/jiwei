#include "windows/GoalRepositoryWriteSink.h"

#include <QDateTime>

#include "data/GoalRepository.h"
#include "windows/TimelineRows.h"

namespace jiwei
{

namespace
{

/// GoalType 的磁盘编号：0=长期 1=短期 2=重复。板上行动默认建短期。
constexpr int kBoardShortTermGoalType = 1;

} // namespace

GoalRepositoryWriteSink::GoalRepositoryWriteSink(const GoalRepository *goals)
    : m_goals(goals)
{
}

BoardWriteOutcome GoalRepositoryWriteSink::write(BoardWriteBackKind kind, const QString &goalId,
                                                 const QString &text)
{
    BoardWriteOutcome outcome;
    if (m_goals == nullptr || goalId.isEmpty()) {
        outcome.status = BoardWriteSinkStatus::SessionUnavailable;
        return outcome;
    }

    MutationResult result;
    bool opened = false;
    switch (kind) {
    case BoardWriteBackKind::Decision:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.addTimelineEntry(goalId, text, TimelineKind::kDecision,
                                           QList<TimelineAttachment>{});
        });
        break;
    case BoardWriteBackKind::SubGoal:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.addSubGoal(goalId, text, QString(), kBoardShortTermGoalType);
        });
        break;
    case BoardWriteBackKind::ProcessAnalysis:
        opened = m_goals->edit(
            [&](GoalRepository::Edit &edit) { result = edit.appendProcessAnalysis(goalId, text); });
        break;
    case BoardWriteBackKind::None:
        outcome.status = BoardWriteSinkStatus::Rejected;
        outcome.error = QStringLiteral("这张卡没有写回落点。");
        return outcome;
    }

    if (!opened) {
        outcome.status = BoardWriteSinkStatus::SessionUnavailable;
        return outcome;
    }
    if (!result.success) {
        outcome.status = BoardWriteSinkStatus::Rejected;
        outcome.error = result.error;
        return outcome;
    }

    outcome.status = BoardWriteSinkStatus::Written;
    switch (kind) {
    case BoardWriteBackKind::Decision:
        outcome.target.id = result.timelineEntry.id;
        outcome.target.at = result.timelineEntry.timestamp > 0
            ? result.timelineEntry.timestamp
            : QDateTime::currentSecsSinceEpoch();
        break;
    case BoardWriteBackKind::SubGoal:
        outcome.target.id = result.id;
        outcome.target.at = QDateTime::currentSecsSinceEpoch();
        break;
    case BoardWriteBackKind::ProcessAnalysis:
        outcome.target.id = goalId;
        outcome.target.at = QDateTime::currentSecsSinceEpoch();
        break;
    case BoardWriteBackKind::None:
        break;
    }
    return outcome;
}

} // namespace jiwei
