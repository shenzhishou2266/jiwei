// 目标卡片状态槽位 → 动作号的口径测试：**这是"长按哪个按钮就改哪个状态"的唯一判据**。
//
// 为什么值得一条测试（架构复盘候选 6）：槽位序是视觉序（完成一次 / 完成 / 失败 / 开始 / 搁置），
// 动作号是磁盘序（完成 / 失败 / 搁置 / 重新开始）——两者是个**交叉**排列。此前它写在
// `GoalCard` 里一个私有数组 `{-1, 0, 1, 3, 2}` 加一句注释，而且没有任何测试发过那个信号：
// 谁把槽位重排一下（或插一个新的），"开始"按钮就会静默把目标改成"搁置"。
#include <QTest>
#include <QVector>

#include "data/GoalStatusAction.h"
#include "pages/GoalStatusSlots.h"

using namespace jiwei;

class GoalStatusSlotsTest : public QObject
{
    Q_OBJECT

private slots:
    /// **四个动作号的值就是 ABI 契约**（`jiwei_goals_change_status` 的 `int32_t action`）。
    /// Rust 侧 `status_action_ffi_values_are_the_contract` 钉的是同一份契约的另一端。
    void statusActionValuesAreTheAbiContract()
    {
        QCOMPARE(int(GoalStatusAction::Complete), 0);
        QCOMPARE(int(GoalStatusAction::Fail), 1);
        QCOMPARE(int(GoalStatusAction::Pending), 2);
        QCOMPARE(int(GoalStatusAction::Reactivate), 3);
        // 四个值互不相同（"完成 ≠ 失败"这件事也得钉住）
        QCOMPARE(int(GoalStatusAction::Complete) != int(GoalStatusAction::Fail), true);
    }

    /// 视觉槽位 → 动作：注意 `Start`（开始）发的是"重新开始"(3)、`Pending`（搁置）发的是"搁置"(2)。
    /// **这个交叉就是那条测试真正防的东西**——写成一一对应也会"看起来对"，但会把搁置与重新开始换掉。
    void slotToActionIsTheCrossedPermutation()
    {
        GoalStatusAction action = GoalStatusAction::Complete;

        QVERIFY(statusActionForSlot(GoalStatusSlot::Complete, action));
        QCOMPARE(action, GoalStatusAction::Complete);

        QVERIFY(statusActionForSlot(GoalStatusSlot::Fail, action));
        QCOMPARE(action, GoalStatusAction::Fail);

        QVERIFY(statusActionForSlot(GoalStatusSlot::Start, action));
        QCOMPARE(action, GoalStatusAction::Reactivate); // 不是 Pending

        QVERIFY(statusActionForSlot(GoalStatusSlot::Pending, action));
        QCOMPARE(action, GoalStatusAction::Pending); // 不是 Reactivate
    }

    /// "完成一次"不是状态变更（它走 `incrementRecurring`），`Count` 也不是槽位：
    /// 两者都必须返回 false，好让调用方走另一条路，而不是猜一个动作号。
    void onceAndCountAreNotStatusActions()
    {
        GoalStatusAction action = GoalStatusAction::Complete;
        QVERIFY(!statusActionForSlot(GoalStatusSlot::Once, action));
        QVERIFY(!statusActionForSlot(GoalStatusSlot::Count, action));
    }

    /// 四个动作槽位各自映射到**互不相同**的动作——一条覆盖整个槽位表的断言：
    /// 往表里插一个新槽位、或把两个槽位写成同一个动作，这里就会红。
    void everyActionSlotMapsToADistinctAction()
    {
        // 局部变量**不能叫 slots**：Qt 把它定义成宏（Q_SLOTS），预处理会把它抹掉——仓库里
        // 另外几处解析函数也都留着这条注释，这次是测试自己撞上了
        const GoalStatusSlot actionSlots[] = {GoalStatusSlot::Complete, GoalStatusSlot::Fail,
                                             GoalStatusSlot::Start, GoalStatusSlot::Pending};
        QVector<int> seen;
        for (GoalStatusSlot slot : actionSlots) {
            GoalStatusAction action = GoalStatusAction::Complete;
            QVERIFY(statusActionForSlot(slot, action));
            QVERIFY2(!seen.contains(int(action)), "两个槽位映射到同一个动作");
            seen.append(int(action));
        }
        QCOMPARE(seen.size(), 4);
        // 槽位数与"有动作的槽位数 + 1（完成一次）"必须一致
        QCOMPARE(int(GoalStatusSlot::Count), kGoalStatusSlotCount);
        QCOMPARE(kGoalStatusSlotCount, 5);
    }

    /// 每个槽位（除"完成一次"）都必须在 UI 上有名字——标签/颜色那套在 `GoalCard::createSlot` 里，
    /// 这里只钉住"槽位表本身没有洞"：遍历一遍不崩、且 `Once` 之外都有动作。
    void slotTableHasNoHoles()
    {
        for (int i = 0; i < kGoalStatusSlotCount; ++i) {
            const GoalStatusSlot slot = static_cast<GoalStatusSlot>(i);
            GoalStatusAction action = GoalStatusAction::Complete;
            const bool isAction = statusActionForSlot(slot, action);
            QCOMPARE(isAction, slot != GoalStatusSlot::Once);
        }
    }
};

QTEST_MAIN(GoalStatusSlotsTest)
#include "GoalStatusSlotsTest.moc"
