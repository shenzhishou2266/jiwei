// 目标选择菜单（目标菜单的菜单项行为）与它的层级构建。
//
// 从 pages/goals_dialogs.h 分出来：主窗口与小组件只用这一份菜单，不该为了它把两扇目标
// 对话框（以及对话框里的输入卡、多行输入框）一起编进来。
//
// 外观与交互：带子目标的目标项悬停时展开次级菜单；点击该项本身则选择该目标。
// 面板外观全部来自 controls/MenuPanel（与报表页排序下拉同一套）。
#pragma once

#include "controls/MenuPanel.h"
#include "data/GoalRepository.h" // FlatGoalsGuard：一条批次调用取回扁平目标行

#include <QAction>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QString>
#include <QVector>

namespace jiwei
{

// 本头文件的编译时间戳（编译期常量）：--diagnose 用它判断"手里这个 exe 是不是最新构建"。
inline constexpr const char *kGoalsDialogsCompiledDate = __DATE__;
inline constexpr const char *kGoalsDialogsCompiledTime = __TIME__;

/// 目标选择菜单（目标菜单的菜单项行为）：
/// 带子目标的目标项悬停时展开次级菜单；点击该项本身则选择该目标
/// （父项点击选父目标，子项点击由子项处理）。
///
/// 外观取舍：早期实现靠菜单的阴影（模糊半径 8 / 阴影深度 2 /
/// 不透明度 .1）把面板从页面背景里"托"出来。Qt 这边要复刻外投影，必须在弹窗窗口内预留
/// 面板外的余量，而该弹窗在部分环境下窗口透明合成不生效——余量会露出窗口不透明黑底，
/// 表现为菜单外一圈粗黑边（实测用户机器上即如此）。因此放弃外投影，改为
/// "窗口 = 面板 + 原生圆角窗口遮罩"：任何环境下都只有干净的圆角面板与 1px 描边。
class GoalSelectionMenu : public MenuPanel
{
    Q_OBJECT

public:
    /// 外观（CardBackground + 1px BorderColor + 圆角 8、Fusion 基础样式、圆角窗口遮罩）
    /// 全部来自 MenuPanel：与报表页排序下拉是同一套面板，两处描边/圆角永远一致。
    explicit GoalSelectionMenu(QWidget *parent = nullptr)
        : MenuPanel(parent)
    {
    }

    /// 点击"带次级菜单的父目标项"后被选中的目标 id（exec 返回空时读取）。
    QString chosenGoalId() const { return m_chosenGoalId; }

protected:
    void mouseMoveEvent(QMouseEvent *event) override
    {
        QMenu::mouseMoveEvent(event);
        // 悬停瞬间展开子菜单：Qt 默认按 SH_Menu_SubMenuPopupDelay（约 225ms）延迟弹出，
        // 该延迟在 QMenu 构造期缓存、无法按控件覆盖；这里在光标移到父项后立即
        // 触发 Qt 自己的弹出流程（delay==0 路径，位置等逻辑完全复用 Qt 实现）。
        QAction *action = actionAt(event->position().toPoint());
        if (action == nullptr || action->menu() == nullptr || action->menu()->isVisible()) {
            return;
        }
        QMetaObject::invokeMethod(this, "internalDelayedPopup", Qt::DirectConnection);
        QMenu *sub = action->menu();
        if (!sub->isVisible()) {
            return;
        }
        // 弹出后把子菜单贴合到父菜单（子菜单与父菜单是同款四角圆角卡片）：
        // 1) 左缘叠进父菜单 16px（= 两倍圆角半径 8）：两块面板的圆角区恰好首尾
        //    相接——父菜单的右上圆角区被子菜单的实心面板完全盖住、子菜单的左上
        //    圆角玻璃区背后是父菜单的实心面板，两处都不露出背景，接缝处不会
        //    出现三角形缺口；两面板白色相连，外轮廓连续。
        // 2) 上下边与父菜单接近（≤6px）时取齐，使拼接后的轮廓线对齐。
        //    项数不同时子菜单保持自身高度（不拉伸、不留空白），多出的一段
        //    显示子菜单自己的圆角边，属正常的叠放形态。
        const QRect parentRect = frameGeometry();
        const QRect subRect = sub->frameGeometry();
        const int snapLeft = parentRect.right() - 16;
        int snapTop = subRect.top();
        constexpr int kSnap = 6;
        if (qAbs(subRect.top() - parentRect.top()) <= kSnap) {
            snapTop = parentRect.top();
        } else if (qAbs(subRect.bottom() - parentRect.bottom()) <= kSnap) {
            snapTop = parentRect.bottom() - subRect.height() + 1;
        }
        if (snapLeft != subRect.left() || snapTop != subRect.top()) {
            sub->move(snapLeft, snapTop);
        }
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QAction *action = actionAt(event->position().toPoint());
        if (action != nullptr && action->menu() != nullptr) {
            // 点击父目标：选父目标自身并收起菜单（子菜单由悬停展开）
            GoalSelectionMenu *root = this;
            while (auto *parentMenu = qobject_cast<GoalSelectionMenu *>(root->parent())) {
                root = parentMenu;
            }
            root->m_chosenGoalId = action->data().toString();
            const QList<QMenu *> subMenus = root->findChildren<QMenu *>();
            for (QMenu *subMenu : subMenus) {
                subMenu->close();
            }
            root->close();
            return;
        }
        QMenu::mouseReleaseEvent(event);
    }

private:
    QString m_chosenGoalId;
};

namespace
{
/// 目标选择菜单的层级构建（递归结构）：
/// 仅列进行中目标（排除全局目标）；有进行中直接子目标的项挂次级菜单（悬停展开）。
/// 返回是否添加了至少一个目标项；每个 action / 次级菜单项的 data() 为目标 id。
///
/// 行内容一次取回（`FlatGoalsGuard::rows()`，一条批次 FFI 调用）；行里的字符串是借用
/// 指针，只读、不释放。
inline bool buildGoalSelectionMenu(GoalSelectionMenu *menu, const FlatGoalsGuard &flat)
{
    const QString globalId = QStringLiteral("global-goal");
    const QVector<const jiwei_flat_goal_row_t *> rows = flat.rows();
    const int count = rows.size();
    bool hasAny = false;
    // menuByDepth[d]：深度 d 的目标应挂入的菜单（根菜单为 d=0，深层为其父项的次级菜单）
    QVector<QMenu *> menuByDepth;
    menuByDepth.append(menu);
    // 当前分支可用的最深菜单层级：祖先被过滤时其后代整棵跳过（与递归过滤一致）
    int validDepth = 0;
    for (int i = 0; i < count; ++i) {
        const jiwei_flat_goal_row_t &row = *rows.at(i);
        if (row.status != 0) { // 仅进行中
            continue;
        }
        if (row.id == nullptr) {
            continue;
        }
        const QString id = QString::fromUtf8(row.id);
        if (id == globalId) {
            continue;
        }
        const int depth = row.depth;
        if (depth < 0 || depth > validDepth || depth >= menuByDepth.size()) {
            continue;
        }
        const QString title = row.title != nullptr ? QString::fromUtf8(row.title) : id;
        // 是否有进行中的直接子目标（预读后续条目直到出现不更深的层级）
        bool hasChildren = false;
        for (int j = i + 1; j < count; ++j) {
            const jiwei_flat_goal_row_t &child = *rows.at(j);
            if (child.depth <= depth) {
                break;
            }
            if (child.depth != depth + 1 || child.status != 0) {
                continue;
            }
            if (child.id != nullptr) {
                hasChildren = QString::fromUtf8(child.id) != globalId;
            }
            if (hasChildren) {
                break;
            }
        }
        QMenu *parentMenu = menuByDepth.at(depth);
        if (hasChildren) {
            auto *sub = new GoalSelectionMenu(parentMenu);
            sub->setTitle(title);
            parentMenu->addMenu(sub)->setData(id);
            if (menuByDepth.size() <= depth + 1) {
                menuByDepth.resize(depth + 2);
            }
            menuByDepth[depth + 1] = sub;
            validDepth = depth + 1;
        } else {
            parentMenu->addAction(title)->setData(id);
            validDepth = depth;
        }
        hasAny = true;
    }
    return hasAny;
}
} // namespace
} // namespace jiwei