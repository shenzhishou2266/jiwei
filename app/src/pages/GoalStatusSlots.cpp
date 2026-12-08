#include "pages/GoalStatusSlots.h"

namespace jiwei
{

bool statusActionForSlot(GoalStatusSlot slot, GoalStatusAction &out)
{
    // 槽位序（视觉）→ 动作号（磁盘）。注意 `Start` 与 `Pending` 是**交叉**的：
    // 视觉上是"开始"在"搁置"前面，而磁盘上搁置(2)在重新开始(3)前面。
    // 这个交叉就是当初那个 `{-1,0,1,3,2}` 数组的全部内容。
    switch (slot) {
    case GoalStatusSlot::Complete:
        out = GoalStatusAction::Complete;
        return true;
    case GoalStatusSlot::Fail:
        out = GoalStatusAction::Fail;
        return true;
    case GoalStatusSlot::Start:
        out = GoalStatusAction::Reactivate;
        return true;
    case GoalStatusSlot::Pending:
        out = GoalStatusAction::Pending;
        return true;
    case GoalStatusSlot::Once:
    case GoalStatusSlot::Count:
        return false; // "完成一次"不是状态变更；Count 不是槽位
    }
    return false;
}

} // namespace jiwei
