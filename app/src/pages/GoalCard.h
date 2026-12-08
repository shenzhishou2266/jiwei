// 目标卡片。结构 = 阴影卡片本体（HoverCardFrame：卡片交互样式的阴影动画
// + 1px 边框色描边）+ 子目标面板（外边距 36,10,0,0）。
// 展开/收起只切换面板可见性，不触发列表重建。
//
// 卡片进池复用（目标列表的卡片复用）：五个状态按钮按当前设计布局
// 顺序一次性建好，updateRow 只改文本/可见性——刷新不再销毁重建控件。
#pragma once

#include <QHash>
#include <QWidget>

#include <functional>

#include "controls/HoverEffects.h"
#include "data/GoalStatusAction.h"
#include "goalrow.h"
#include "pages/GoalStatusSlots.h"

class QHBoxLayout;
class QLabel;
class QPushButton;
class QVBoxLayout;

namespace jiwei
{

class GoalSelectionMenu;

class GoalCard : public QWidget
{
    Q_OBJECT

public:
    GoalCard(const GoalRow &row, const QString &parentTitle, QWidget *parent = nullptr);

    /// 就地更新全部显示数据（不创建/销毁控件，只改文本与可见性）。
    void updateRow(const GoalRow &row, const QString &parentTitle);

    void setExpanded(bool expanded);
    bool isExpanded() const { return m_expanded; }
    const GoalRow &row() const { return m_row; }
    /// 调试辅助：右键菜单的落点控件（探针用它投递 Q菜单Event，复现右键开详情流程）。
    QWidget *contextMenuTarget() const { return m_body; }
    /// 挂一个子卡片到子目标面板（页面按查询的 DFS 序嵌套调用）。
    void addChildCard(GoalCard *child);

    /// "修改父目标"子菜单改为惰性构建（O(N²) 的候选列表不再随刷新携带）：
    /// 右键打开菜单时由页面按当前设计构建目标菜单的递归结构填充——
    /// 候选树 + GoalSelectionMenu 次级菜单（点父项选父目标、叶子直接选）。
    /// onPick 由卡片提供（发出 setParentRequested）。
    void setParentMenuBuilder(
        const std::function<void(GoalSelectionMenu &, const GoalRow &,
                                 const std::function<void(const QString &)> &)> &builder)
    {
        m_parentMenuBuilder = builder;
    }

signals:
    /// 状态变更请求。动作号是**具名的**（`GoalStatusAction`，值 = FFI 契约）——此前这里是个
    /// 裸 int + 注释，谁也不知道那三个数字是"磁盘序"而不是"槽位序"（ADR-0026）。
    void statusActionRequested(const QString &goalId, GoalStatusAction action);
    void recurringOnceRequested(const QString &goalId);
    void openDetailRequested(const QString &goalId);
    void addSubgoalRequested(const QString &parentGoalId);
    void timelineRequested(const QString &goalId);
    void boardRequested(const QString &goalId);
    void removeRequested(const QString &goalId);
    void setTopLevelRequested(const QString &goalId);
    void setParentRequested(const QString &goalId, const QString &newParentId);
    void expandToggled(const QString &goalId, bool expanded);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void buildUi();
    void updateExpandIcon();
    LongPressButton *makeStyledButton(const QString &text, const QString &color, int width,
                                      int fontPx);
    void attachLongPress(LongPressButton *button, const std::function<void()> &onTrigger);

    GoalRow m_row;
    QString m_parentTitle;
    bool m_expanded = false;
    int m_appliedStatus = -1; // 已应用的状态配色（避免每次刷新重设样式表）
    int m_longPressElapsed = 0;
    std::function<void(GoalSelectionMenu &, const GoalRow &,
                       const std::function<void(const QString &)> &)>
        m_parentMenuBuilder;

    HoverCardFrame *m_body = nullptr;       // 阴影卡片本体（标题/时长/按钮所在）
    QWidget *m_childrenPanel = nullptr;     // 子目标面板（展开时可见）
    QVBoxLayout *m_childrenLayout = nullptr;
    QHBoxLayout *m_buttonRow = nullptr;     // 状态按钮行（槽位序 = 布局序）
    QLabel *m_titleLabel = nullptr;
    QLabel *m_durationLabel = nullptr;
    QLabel *m_badge = nullptr; // 重复目标完成次数角标（惰性创建）
    QPushButton *m_expandButton = nullptr;

    // 状态按钮槽位（目标卡片版式布局的固定顺序）——槽位表与"槽位 → 动作"
    // 的映射在 `pages/GoalStatusSlots.h`（具名、可测；此前是一个私有数组 + 注释）。
    // 惰性创建：只按当前状态建需要的槽位（大量非重复目标不再白建"完成一次"），
    // 建好后跨刷新复用，可见性按状态表切换（见 updateRow）。
    LongPressButton *m_slotButtons[kGoalStatusSlotCount] = {};

    void ensureSlots(const GoalRow &row);
    void ensureBadge();
    /// 把重复目标角标摆到本体右上角（创建时与每次尺寸变化都要调用）。
    void positionBadge();
    void createSlot(int index);
    /// 应用状态配色：卡片底色 + 标题/时长/展开钮的字色（状态分支）。
    /// **换主题时也走这里**（buildUi 末尾登记的回调）：主题底卡取当前主题色，固定彩底卡
    /// 取固定墨色——固定底与固定字永远一起变、一起不变。
    void applyStatusColors(int status);
};

} // namespace jiwei
