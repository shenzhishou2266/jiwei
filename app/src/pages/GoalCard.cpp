#include "GoalCard.h"

#include "pages/GoalSelectionMenu.h"
#include "controls/LayoutSettle.h" // 展开/收起的"冻住重绘 + 当场算完"（与时间线卡片共用）
#include "controls/MenuPanel.h"
#include "durationtext.h"
#include "goals_dialogs.h"
#include "theme/Theme.h"

#include <QContextMenuEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace jiwei
{
namespace
{
// 长按触发时长
constexpr int kLongPressMs = 1200;
constexpr int kLongPressTickMs = 30;

// 时长展示（短时长文案）：
// 分解口径在核心层（jiwei-core::format，经 FFI 取文案），这里只拼 "⏱ " 前缀。
QString formatDuration(int totalSeconds)
{
    const QString text = formatDurationShort(totalSeconds);
    return text.isEmpty() ? QString() : QStringLiteral("⏱ %1").arg(text);
}

// 状态按钮配色（目标卡片版式各按钮的固定背景色）
QString kCompleteOnceColor() { return Theme::color(ThemeColor::StatusBlue).name(); }   // 完成一次-蓝
QString kCompleteColor() { return Theme::color(ThemeColor::StatusGreen).name(); }     // 完成/开始-绿
QString kFailColor() { return Theme::color(ThemeColor::StatusRed).name(); }           // 失败-红
QString kPendingColor() { return Theme::color(ThemeColor::StatusOrange).name(); }     // 搁置-橙

// 卡片本体底色与标题色（已完成浅绿、已失败
// 浅粉、已搁置浅黄，标题同时变黑并划线；进行中保持主题卡片色）。
// 这三个是固定色，不随明暗主题变化，所以这里用本色而不是主题色。
QColor statusBodyColor(int status)
{
    switch (status) {
    case 1: return QColor(0x90, 0xEE, 0x90); // 浅绿固定色
    case 2: return QColor(0xFF, 0xB6, 0xC1); // 浅粉固定色
    case 3: return QColor(0xFF, 0xFF, 0xE0); // 浅黄固定色
    default: return QColor();
    }
}

QColor statusTitleColor(int status)
{
    return statusBodyColor(status).isValid() ? QColor(Qt::black) : Theme::current().textPrimary;
}

// 固定亮底上的次级文字（时长、▲▼ 展开钮）：**底色不跟主题，字也不跟**。
// 取固定灰 Gray600：浅色主题那一档 textTertiary(#6B7280) 压浅粉只有 2.9:1、浅绿 3.4:1，
// 彩底上会发虚；#4B5563 在黄/绿/粉三张彩底上分别是 7.4 / 5.3 / 4.6:1。
QColor statusMutedColor(int status)
{
    return statusBodyColor(status).isValid() ? Theme::color(ThemeColor::Gray600)
                                             : Theme::current().textTertiary;
}

// 标题/时长这类"只有颜色"的标签样式表（背景透明、无边框由窗口底色接住）。
QString inkSheet(const QColor &color)
{
    return QStringLiteral("color: %1; background: transparent; border: none;").arg(color.name());
}
} // namespace

GoalCard::GoalCard(const GoalRow &row, const QString &parentTitle, QWidget *parent)
    : QWidget(parent)
    , m_row(row)
    , m_parentTitle(parentTitle)
{
    buildUi();
    if (m_row.showParentRef && !m_parentTitle.isEmpty()) {
        // 设计：父目标引用显示为卡片 ToolTip（非可见标签）
        m_body->setToolTip(QStringLiteral("隶属于: %1").arg(m_parentTitle));
    }
}

void GoalCard::updateRow(const GoalRow &row, const QString &parentTitle)
{
    m_row = row;
    m_parentTitle = parentTitle;

    // 标题（重名去重后的显示名；已完成/失败/搁置划线）
    const QString title = row.displayTitle.isEmpty() ? row.title : row.displayTitle;
    if (m_titleLabel->text() != title) {
        m_titleLabel->setText(title);
    }
    QFont titleFont = m_titleLabel->font();
    const bool strike = row.status == 1 || row.status == 2 || row.status == 3;
    if (titleFont.strikeOut() != strike) {
        titleFont.setStrikeOut(strike);
        m_titleLabel->setFont(titleFont);
    }

    // 状态配色：卡片底色 + 标题颜色（仅在状态变化时重设，避免每次刷新重解析样式表）
    if (row.status != m_appliedStatus) {
        applyStatusColors(row.status);
    }

    // 时长
    const QString duration = formatDuration(row.elapsedWithChildren);
    if (m_durationLabel->text() != duration) {
        m_durationLabel->setText(duration);
    }

    // 状态按钮可见性（可见性表；顺序由槽位序固定）
    ensureSlots(row);

    // 角标（重复目标完成次数）
    if (row.isRecurring) {
        ensureBadge();
        const QString count = QString::number(row.recurringCount);
        if (m_badge->text() != count) {
            m_badge->setText(count);
        }
        m_badge->setVisible(true);
    } else if (m_badge != nullptr) {
        m_badge->setVisible(false);
    }

    // "隶属于" ToolTip
    if (row.showParentRef && !parentTitle.isEmpty()) {
        m_body->setToolTip(QStringLiteral("隶属于: %1").arg(parentTitle));
    } else {
        m_body->setToolTip(QString());
    }
}

void GoalCard::applyStatusColors(int status)
{
    m_appliedStatus = status;
    if (m_body != nullptr) {
        m_body->setBodyColor(statusBodyColor(status)); // 无效色 = 回到主题卡片色
    }
    if (m_titleLabel != nullptr) {
        m_titleLabel->setStyleSheet(inkSheet(statusTitleColor(status)));
    }
    if (m_durationLabel != nullptr) {
        m_durationLabel->setStyleSheet(inkSheet(statusMutedColor(status)));
    }
    if (m_expandButton != nullptr) {
        // 字号必须一起写：这里每次都整段换样式表，漏了 font-size 会掉回默认字号
        m_expandButton->setStyleSheet(
            QStringLiteral("QPushButton { background: transparent; border: none; color: %1;"
                           " font-size: 14px; }")
                .arg(statusMutedColor(status).name()));
    }
}

void GoalCard::ensureSlots(const GoalRow &row)
{
    // 各槽位是否需要（可见性表）；顺序 = `GoalStatusSlot` 的声明序
    const bool need[kGoalStatusSlotCount] = {
        (row.status == 0 || row.status == 3) && row.isRecurring, // 完成一次
        row.status == 0,                                         // 完成
        row.status == 0 || row.status == 3,                      // 失败
        row.status == 1 || row.status == 2 || row.status == 3,   // 开始
        row.status == 0,                                         // 搁置
    };
    for (int i = 0; i < kGoalStatusSlotCount; ++i) {
        if (m_slotButtons[i] == nullptr) {
            if (!need[i]) {
                continue; // 惰性：不需要的槽位不建
            }
            createSlot(i);
        }
        m_slotButtons[i]->setVisible(need[i]);
    }
}

void GoalCard::createSlot(int index)
{
    const GoalStatusSlot slot = static_cast<GoalStatusSlot>(index);
    const auto trigger = [this, slot]() {
        GoalStatusAction action = GoalStatusAction::Complete;
        if (!statusActionForSlot(slot, action)) {
            // "完成一次"不是状态变更，它走另一条路（重复目标递增）
            emit recurringOnceRequested(m_row.id);
            return;
        }
        emit statusActionRequested(m_row.id, action);
    };
    auto *button =
        slot == GoalStatusSlot::Once
            ? makeStyledButton(QStringLiteral("完成一次"), kCompleteOnceColor(), 68, 11)
            : makeStyledButton(slot == GoalStatusSlot::Complete ? QStringLiteral("完成")
                               : slot == GoalStatusSlot::Fail ? QStringLiteral("失败")
                               : slot == GoalStatusSlot::Start ? QStringLiteral("开始")
                                                              : QStringLiteral("搁置"),
                               slot == GoalStatusSlot::Complete || slot == GoalStatusSlot::Start
                                   ? kCompleteColor()
                               : slot == GoalStatusSlot::Fail ? kFailColor()
                                                             : kPendingColor(),
                               54, 12);
    attachLongPress(button, trigger);

    // 插到槽位序正确的位置：第一个已存在的更晚槽位之前
    int at = m_buttonRow->count();
    for (int later = index + 1; later < kGoalStatusSlotCount; ++later) {
        if (m_slotButtons[later] != nullptr) {
            at = m_buttonRow->indexOf(m_slotButtons[later]);
            break;
        }
    }
    m_buttonRow->insertWidget(at, button);
    m_slotButtons[index] = button;
}

void GoalCard::ensureBadge()
{
    if (m_badge != nullptr) {
        return;
    }
    // 重复目标角标：右上角红色圆形（完成角标；重叠在卡片角上）。
    // 角标伸出卡片外沿 8px，Qt 子控件会被父矩形裁剪，收进阴影余量内压住本体角。
    m_badge = new QLabel(QString::number(m_row.recurringCount), m_body);
    m_badge->setFixedSize(20, 20);
    m_badge->setAlignment(Qt::AlignCenter);
    m_badge->setStyleSheet(QStringLiteral(
        "QLabel { background-color: %1; color: white; border-radius: 10px; font-size: 11px;"
        " font-weight: bold; }")
                               .arg(Theme::color(ThemeColor::StatusRed).name()));
    m_badge->raise();
    // 创建时立即定位一次：卡片"先建好、之后才变成重复目标"时（详情窗把类型改成重复 →
    // 保存 → 刷新），若这次刷新没改变卡片尺寸就不会有 resizeEvent，角标会停在 (0,0)
    // 压住展开按钮，直到窗口重新布局才自愈。
    positionBadge();
}

void GoalCard::positionBadge()
{
    if (m_badge == nullptr) {
        return;
    }
    // 本体横向铺满容器（布局无外边距），直接用容器宽度定位
    m_badge->move(width() - 20, 0);
    m_badge->raise();
}

void GoalCard::addChildCard(GoalCard *child)
{
    if (m_childrenLayout != nullptr) {
        m_childrenLayout->addWidget(child);
    }
}

LongPressButton *GoalCard::makeStyledButton(const QString &text, const QString &color, int width,
                                            int fontPx)
{
    // 悬停放大 1.08（交互按钮；页面级是 1.05），
    // 长按时叠加进度覆盖层（模板的进度覆盖层）
    auto *button = new LongPressButton;
    button->setHoverTarget(1.08);
    button->setText(text);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(width, 30);
    // 状态色是目标卡片版式写死的固定色（其中"完成一次"的蓝恰好等于浅色主题的
    // 强调色），标记为固定色，换主题时不要重染
    Theme::markFixedColors(button);
    button->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; color: white; border: none; border-radius: 7px;"
        " font-size: %2px; }")
                              .arg(color)
                              .arg(fontPx));
    return button;
}

// 长按触发（仅长按 1200ms 触发，短按无反应；
// 按住期间铺进度覆盖层，松开/触发即清除）
void GoalCard::attachLongPress(LongPressButton *button, const std::function<void()> &onTrigger)
{
    auto *timer = new QTimer(button);
    timer->setInterval(kLongPressTickMs);
    connect(timer, &QTimer::timeout, button, [this, button, timer, onTrigger]() {
        m_longPressElapsed += kLongPressTickMs;
        button->setPressProgress(qMin(1.0, m_longPressElapsed / qreal(kLongPressMs)));
        if (m_longPressElapsed >= kLongPressMs) {
            timer->stop();
            m_longPressElapsed = 0;
            button->setPressProgress(0);
            button->setDown(false);
            onTrigger();
        }
    });
    connect(button, &QPushButton::pressed, button, [this, timer]() {
        m_longPressElapsed = 0;
        timer->start();
    });
    connect(button, &QPushButton::released, button, [this, timer, button]() {
        timer->stop();
        m_longPressElapsed = 0;
        button->setPressProgress(0);
        button->setDown(false);
    });
}

void GoalCard::buildUi()
{
    // 容器 = 卡片本体 + 子目标面板（目标卡片根网格的两行结构）
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // 卡片本体（阴影+描边）。内边距 = 阴影余量 6
    // + 边框 1px + 内边距 16——边框画在内边距外侧（本体总高
    // 1+16+30+16+1 = 64），描边因此落在本体最外沿。
    m_body = new HoverCardFrame(this);
    m_body->setShadowBorderStyle(ThemeColor::CardBackground, ThemeColor::BorderColor, 1.0, 12, 6);
    auto *bodyLayout = new QHBoxLayout(m_body);
    bodyLayout->setContentsMargins(16 + 1 + 6, 16 + 1 + 6, 16 + 1 + 6, 16 + 1 + 6);
    bodyLayout->setSpacing(0);

    // 展开按钮（28x28，▲ 折叠 / ▼ 展开）
    m_expandButton = new QPushButton;
    m_expandButton->setFixedSize(28, 28);
    m_expandButton->setCursor(Qt::PointingHandCursor);
    // 字色由 applyStatusColors 按状态给（固定彩底上不跟主题）。标固定色是为了让
    // Theme::apply 的字面色替换跳过它，换主题时改由下面登记的回调整体重算。
    Theme::markFixedColors(m_expandButton);
    connect(m_expandButton, &QPushButton::clicked, this, [this]() {
        // 无条件取反（不判断有无子目标）。无子目标时
        // 子目标面板可见但为空，仍留下子目标面板外边距 10 的那道空白
        // （Qt 侧 4，见 m_childrenPanel 的余量说明）——点击因此始终有反馈。
        //
        // 整块可见列表**冻住重绘再放开**（`layout_settle::withoutIntermediateFrame`，
        // 与时间线卡片的「展开全文」共用那一份）：可见性/几何变化会把"腾空的区域 + 位移的
        // 卡片"分别标脏、各自成一次重绘，多层嵌套收起时中间那片区域会被分帧刷出来
        // （看着就是闪）；冻住、把布局当场算完、再放开，Qt 把整个区域一次原子更新。
        jiwei::layout_settle::withoutIntermediateFrame(this, [this]() {
            setExpanded(!m_expanded);
            emit expandToggled(m_row.id, m_expanded);
        });
    });
    bodyLayout->addWidget(m_expandButton);
    bodyLayout->addSpacing(10);

    // 标题（17px Medium；划线由 updateRow 按状态切换）
    const QString title = m_row.displayTitle.isEmpty() ? m_row.title : m_row.displayTitle;
    m_titleLabel = new QLabel(title);
    QFont titleFont = m_titleLabel->font();
    titleFont.setPixelSize(17);
    titleFont.setWeight(QFont::Medium);
    if (m_row.status == 1 || m_row.status == 2 || m_row.status == 3) {
        titleFont.setStrikeOut(true);
    }
    m_titleLabel->setFont(titleFont);
    // 字色（黑字 / 主题主文字）由 applyStatusColors 在 buildUi 结尾统一给；先标固定色，
    // 挡掉换主题时的字面色替换（黑 #000000 正好是暗色页面底，暗→浅会被换成 #F9FAFB）。
    Theme::markFixedColors(m_titleLabel);
    bodyLayout->addWidget(m_titleLabel);

    bodyLayout->addStretch(1);

    // 时长（13px 灰，左右各 12，外边距 12,0,12,0）
    m_durationLabel = new QLabel(formatDuration(m_row.elapsedWithChildren));
    QFont durationFont = m_durationLabel->font();
    durationFont.setPixelSize(13);
    m_durationLabel->setFont(durationFont);
    Theme::markFixedColors(m_durationLabel); // 同上：字色由 applyStatusColors 按状态重算
    bodyLayout->addSpacing(12);
    bodyLayout->addWidget(m_durationLabel);
    bodyLayout->addSpacing(12);

    // 状态操作按钮：槽位惰性创建（ensureSlots/updateRow 按当前状态建需要的），
    // 间距 8 由子布局的 spacing 承担（隐藏的槽位连间距一起被布局跳过，不会留
    // 双倍空隙）；仅长按触发
    m_buttonRow = new QHBoxLayout;
    m_buttonRow->setSpacing(8);
    bodyLayout->addLayout(m_buttonRow);
    bodyLayout->addSpacing(8); // 最后一个按钮的外边距 0,0,8,0
    layout->addWidget(m_body);

    // 子目标面板：外边距 36,10,0,0。本体自带 6px 阴影余量（本体下沿在边框外
    // 6px 处结束），而 10px 是边框到子项的净距 → 上边距 10-6=4；相邻子卡片
    // 间各自的余量抵消（6+6=12 上下外边距 6+6），间距 0。
    m_childrenPanel = new QWidget(this);
    m_childrenLayout = new QVBoxLayout(m_childrenPanel);
    m_childrenLayout->setContentsMargins(36, 10 - 6, 0, 0);
    m_childrenLayout->setSpacing(0);
    m_childrenPanel->setVisible(false);
    layout->addWidget(m_childrenPanel);

    // 右键菜单挂在卡片本体（目标卡片边框菜单；子目标区域不弹父菜单）。
    // 菜单根用 GoalSelectionMenu：点"修改父目标"子树里带次级菜单的父目标项时，
    // 由它记录所选 id 并收起全部菜单（同计时器页选择目标的消费方式）。
    m_body->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_body, &QFrame::customContextMenuRequested, this, [this](const QPoint &pos) {
        // 目标卡片的菜单（应用样式：圆角面板 + 整行悬停），由
        // MenuPanel（GoalSelectionMenu 基类）提供；菜单每次右键现建，取色即当前主题。
        GoalSelectionMenu menu(this);
        menu.addAction(QStringLiteral("添加"), this,
                       [this]() { emit addSubgoalRequested(m_row.id); });
        menu.addAction(QStringLiteral("详情"), this, [this]() { emit openDetailRequested(m_row.id); });
        menu.addAction(QStringLiteral("时间线"), this,
                       [this]() { emit timelineRequested(m_row.id); });
        menu.addAction(QStringLiteral("分析板"), this,
                       [this]() { emit boardRequested(m_row.id); });
        // 带标签分隔线：两条 1px 分隔线夹"目标层级"小字
        {
            auto *labeled = new QWidget;
            auto *sepLayout = new QVBoxLayout(labeled);
            sepLayout->setContentsMargins(8, 4, 8, 4);
            sepLayout->setSpacing(4);
            const auto separatorLine = []() {
                auto *line = new QFrame;
                line->setFrameShape(QFrame::NoFrame);
                line->setFixedHeight(1);
                line->setStyleSheet(QStringLiteral("background-color: %1;")
                                        .arg(Theme::current().borderColor.name()));
                return line;
            };
            sepLayout->addWidget(separatorLine());
            auto *sepLabel = new QLabel(QStringLiteral("目标层级"));
            sepLabel->setAlignment(Qt::AlignCenter);
            QFont sepFont = sepLabel->font();
            sepFont.setPixelSize(12);
            sepLabel->setFont(sepFont);
            sepLabel->setStyleSheet(QStringLiteral(
                "color: %1; background: transparent; border: none;")
                                        .arg(Theme::current().textTertiary.name()));
            sepLayout->addWidget(sepLabel);
            sepLayout->addWidget(separatorLine());
            auto *sepAction = new QWidgetAction(&menu);
            sepAction->setDefaultWidget(labeled);
            sepAction->setEnabled(false); // 纯展示：不可点、不参与悬停高亮
            menu.addAction(sepAction);
        }
        // 已经是顶层目标时不显示这一项：点了是**空操作**，而它会白写一次 goals.json
        // （从根列表摘下来再追加到末尾）并让各窗口白刷一轮。与"修改父目标"菜单排除当前
        // 父目标是同一个思路——不做无效果的选项。
        if (!m_row.parentId.isEmpty()) {
            menu.addAction(QStringLiteral("置为顶层目标"), this,
                           [this]() { emit setTopLevelRequested(m_row.id); });
        }
        // 修改父目标：候选树惰性构建（递归结构——
        // 根目标列出、有子目标的挂同构次级菜单、点父项选父目标；排除
        // 全局目标/自身/当前父目标，被排除节点的子树一并跳过——**兄弟因此也不可选**，
        // 想挂到兄弟下请先"置为顶层"再挂，见目标页::addParentGoalMenuItems 的说明）
        if (m_parentMenuBuilder) {
            auto *parentMenu = new GoalSelectionMenu(&menu);
            parentMenu->setTitle(QStringLiteral("修改父目标"));
            menu.addMenu(parentMenu);
            m_parentMenuBuilder(*parentMenu, m_row, [this](const QString &goalId) {
                emit setParentRequested(m_row.id, goalId);
            });
        }
        menu.addSeparator();
        // 删除红色文字（前景色="#EF4444"；悬停仍整行高亮）
        auto *deleteLabel = new QLabel(QStringLiteral("删除"));
        QFont deleteFont = deleteLabel->font();
        deleteFont.setPixelSize(14);
        deleteLabel->setFont(deleteFont);
        deleteLabel->setStyleSheet(QStringLiteral(
            "color: %1; background: transparent; border: none; padding: 10px 16px;")
                                       .arg(Theme::color(ThemeColor::StatusRed).name()));
        auto *deleteAction = new QWidgetAction(&menu);
        deleteAction->setDefaultWidget(deleteLabel);
        connect(deleteAction, &QAction::triggered, this, [this]() { emit removeRequested(m_row.id); });
        menu.addAction(deleteAction);
        menu.exec(m_body->mapToGlobal(pos));
        // 点"修改父目标"子树里带次级菜单的父目标项：exec 返回空，所选 id 由
        // GoalSelectionMenu 记录（同计时器页选择目标的消费方式）
        if (!menu.chosenGoalId().isEmpty()) {
            emit setParentRequested(m_row.id, menu.chosenGoalId());
        }
    });

    // 按初始行建需要的按钮槽位与角标（后续刷新走 updateRow）
    ensureSlots(m_row);
    if (m_row.isRecurring) {
        ensureBadge();
    }
    // 状态配色（卡片底色 + 标题/时长/展开钮字色）按初始行先应用一次，后续刷新走 updateRow
    applyStatusColors(m_row.status);

    // 换主题时按当前状态整体重算一遍：这三处字色一半跟主题（进行中）、一半是固定色
    // （完成/失败/搁置的彩底），不能交给样式表的字面色替换——那份替换不认"这块是固定
    // 墨色"，`#000000` 与暗色页面底同值，暗→浅会把完成/失败/搁置的标题换成页面底色
    // （黄底上 1.03:1，等于看不见）。上面已把三个标签标成固定色，替换会跳过它们，
    // 换主题只走这一条回调。
    Theme::onThemeChanged(this, [this]() { applyStatusColors(m_row.status); });
}

void GoalCard::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    positionBadge();
}

void GoalCard::setExpanded(bool expanded)
{
    m_expanded = expanded;
    // 仅切换子面板可见性，列表布局不重建。
    // 这里不做同步落位：重建路径（页面刷新）自己冻结重绘，逐张卡片清算反而把
    // O(N) 的重建拖成 O(N²)。交互路径由展开按钮点击后走
    // `layout_settle::withoutIntermediateFrame`（冻住 + 当场算完 + 放开）。
    if (m_childrenPanel != nullptr) {
        m_childrenPanel->setVisible(expanded);
    }
    updateExpandIcon();
}

void GoalCard::updateExpandIcon()
{
    if (m_expandButton != nullptr) {
        // ▲ 折叠 / ▼ 展开（展开图标文本）
        m_expandButton->setText(m_expanded ? QStringLiteral("▼") : QStringLiteral("▲"));
    }
}

} // namespace jiwei
