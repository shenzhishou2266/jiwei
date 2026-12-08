#include "pages/GoalDetailForm.h"

namespace jiwei
{

quint32 GoalDetailForm::dirtyMask(const GoalDetailValues &current) const
{
    quint32 mask = 0;
    if (current.title != m_saved.title) {
        mask |= goalFieldBit(GoalField::Title);
    }
    if (current.description != m_saved.description) {
        mask |= goalFieldBit(GoalField::Description);
    }
    if (current.processAnalysis != m_saved.processAnalysis) {
        mask |= goalFieldBit(GoalField::ProcessAnalysis);
    }
    if (current.resultFeedback != m_saved.resultFeedback) {
        mask |= goalFieldBit(GoalField::ResultFeedback);
    }
    if (current.goalType != m_saved.goalType) {
        mask |= goalFieldBit(GoalField::GoalType);
    }
    return mask;
}

} // namespace jiwei
