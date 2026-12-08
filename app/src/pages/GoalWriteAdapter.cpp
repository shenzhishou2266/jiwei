#include "pages/GoalWriteAdapter.h"

#include "data/GoalRepository.h"

namespace jiwei
{

GoalMutationOutcome RepositoryGoalWriter::write(const GoalMutationRequest &request)
{
    GoalMutationOutcome outcome;
    if (m_goals == nullptr) {
        outcome.error = goalMutationOpenFailureReason();
        return outcome;
    }

    MutationResult result;
    bool opened = false;
    switch (request.action) {
    case GoalMutationAction::AddRootGoal:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.addRootGoal(request.title, request.description, request.goalType);
        });
        break;
    case GoalMutationAction::ChangeStatus:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.changeStatus(request.goalId, request.statusAction);
        });
        break;
    case GoalMutationAction::RecurringOnce:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.incrementRecurring(request.goalId);
        });
        break;
    case GoalMutationAction::AddSubgoal:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.addSubGoal(request.goalId, request.title, request.description,
                                     request.goalType);
        });
        break;
    case GoalMutationAction::RemoveSubtree:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.removeSubtree(request.goalId);
        });
        break;
    case GoalMutationAction::SetTopLevel:
        opened = m_goals->edit(
            [&](GoalRepository::Edit &edit) { result = edit.setParent(request.goalId, QString()); });
        break;
    case GoalMutationAction::SetParent:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.setParent(request.goalId, request.newParentId);
        });
        break;
    case GoalMutationAction::SaveDetails:
        opened = m_goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.updateFieldsMasked(request.goalId, request.changedMask, request.title,
                                             request.description, request.processAnalysis,
                                             request.resultFeedback, request.goalType);
        });
        break;
    }

    outcome.opened = opened;
    if (!opened) {
        // body 没执行：核心没被调用，也就没有 MutationResult 可读。
        outcome.error = goalMutationOpenFailureReason();
        return outcome;
    }
    outcome.success = result.success;
    outcome.error = result.error;
    outcome.id = result.id;
    outcome.removedIds = result.removedIds;
    outcome.quantity = result.quantity;
    return outcome;
}

} // namespace jiwei
