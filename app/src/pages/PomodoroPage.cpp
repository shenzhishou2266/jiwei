#include "PomodoroPage.h"

#include "audio/AudioService.h"
#include "pages/GoalSelectionMenu.h"
#include "controls/ConfirmDialog.h"
#include "controls/SessionIcons.h"
#include "controls/WhiteNoiseButton.h"
#include "controls/VectorIcon.h"
#include "goals_dialogs.h"
#include "session/SessionRegistry.h"
#include "theme/Theme.h"
#include "windows/quick_record.h"

#include <QApplication>
#include <QCursor>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QStackedLayout>
#include <QTimer>
#include <QVBoxLayout>

namespace jiwei
{
namespace
{
} // namespace

// ---- ProgressRing ----

ProgressRing::ProgressRing(QWidget *parent)
    : QWidget(parent)
    , m_color(Theme::color(ThemeColor::Rose)) // 默认玫红（工作状态）
{
    setFixedSize(280, 280);
}

void ProgressRing::setProgress(double progress)
{
    m_progress = qBound(0.0, progress, 1.0);
    update();
}

void ProgressRing::setRingColor(const QColor &color)
{
    if (m_color != color) {
        m_color = color;
        update();
    }
}

void ProgressRing::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // 设计：200x200 画布（轨道椭圆半径 90、线宽 8）按比例放大 1.4 倍到 280。
    // 进度弧与轨道同心同半径，完全重合（代码里进度弧半径 86 比轨道内缩 4px，
    // 属于早期实现的渲染瑕疵；这里按视觉预期画在同一圆周上）。
    constexpr qreal kScale = 280.0 / 200.0;
    const QRectF ring = QRectF(this->rect()).adjusted(10 * kScale, 10 * kScale, -10 * kScale, -10 * kScale);
    const qreal thickness = 8.0 * kScale;

    QPen trackPen(QColor(Theme::current().borderColor), thickness);
    trackPen.setCapStyle(Qt::RoundCap);
    painter.setPen(trackPen);
    painter.drawArc(ring, 90 * 16, 360 * 16);

    if (m_progress > 0.0) {
        QPen accentPen(m_color, thickness);
        accentPen.setCapStyle(Qt::RoundCap);
        painter.setPen(accentPen);
        // 从 12 点方向顺时针（弧线顺时针）
        painter.drawArc(ring, 90 * 16, int(-360 * 16 * m_progress));
    }
}

// ---- PomodoroPage ----

PomodoroPage::PomodoroPage(const AppContext &context, TimerHandles &handles,
                           SessionController &session, SessionRegistry &sessions, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_handles(handles)
    , m_session(session)
    , m_sessions(sessions)
{
    m_pomodoro = handles.pomodoro; // 全局共享句柄（与小组件窗同源）

    auto *rootLayout = new QVBoxLayout(this);
    // 设计：布局外边距=20、宽=400、整块垂直居中
    rootLayout->setContentsMargins(20, 20, 20, 20);
    rootLayout->setSpacing(0);
    rootLayout->addStretch(1);

    // 工作/休息切换（内边距 20,12、圆角 16、字号 12、
    // Medium 字重、按钮阴影阴影；激活玫红/翠绿白字，未激活卡片底灰字）。
    // 按钮自带 4px 阴影余量：布局间距置 0，可视间距仍是 8px。
    auto *sessionRow = new QHBoxLayout;
    sessionRow->setAlignment(Qt::AlignCenter);
    sessionRow->setSpacing(0);
    m_workButton = new HoverShadowButton(HoverShadowButton::Rounded, 4, this);
    m_workButton->setText(QStringLiteral("专注"));
    m_breakButton = new HoverShadowButton(HoverShadowButton::Rounded, 4, this);
    m_breakButton->setText(QStringLiteral("休息"));
    for (HoverShadowButton *button : {m_workButton, m_breakButton}) {
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        // 两态配色恒定（1px #ABADB3 边框来自默认按钮）；悬停加深/变暗、
        // 按下缩放关阴影的三态由按钮类按当前设计触发器语义负责
        button->setBodyColors(ThemeColor::CardBackground, Theme::color(ThemeColor::ButtonBorder),
                              ThemeColor::TextSecondary);
        sessionRow->addWidget(button);
    }
    m_workButton->setCheckedColors(Theme::color(ThemeColor::Rose), Qt::white);
    m_breakButton->setCheckedColors(Theme::color(ThemeColor::StatusGreen), Qt::white);
    rootLayout->addLayout(sessionRow);
    rootLayout->addSpacing(6); // 模式行外边距 0,0,0,10（含按钮 4px 阴影余量）

    // 圆环 280x280 + 叠放时间/会话文本（网格 280 > 等比缩放画布 > 200）
    auto *ringStack = new QWidget;
    ringStack->setFixedSize(280, 280);
    auto *stackLayout = new QStackedLayout(ringStack);
    stackLayout->setStackingMode(QStackedLayout::StackAll);
    stackLayout->setContentsMargins(0, 0, 0, 0);

    m_ring = new ProgressRing(ringStack);
    auto *overlay = new QWidget(ringStack);
    auto *overlayLayout = new QVBoxLayout(overlay);
    overlayLayout->setContentsMargins(0, 0, 0, 0);

    m_timeLabel = new QLabel(QStringLiteral("25:00"));
    m_timeLabel->setAlignment(Qt::AlignCenter);
    QFont timeFont = m_timeLabel->font();
    // 计时文本字号=48 在 200 画布内经 1.4 倍放大 → 67.2px
    timeFont.setPixelSize(67);
    timeFont.setBold(true);
    m_timeLabel->setFont(timeFont);
    m_timeLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                   .arg(Theme::current().textPrimary.name()));

    m_sessionLabel = new QLabel(QStringLiteral("Focus Time"));
    m_sessionLabel->setAlignment(Qt::AlignCenter);
    QFont sessionFont = m_sessionLabel->font();
    sessionFont.setPixelSize(20); // 会话标签字号=14 经 1.4 倍放大
    m_sessionLabel->setFont(sessionFont);
    m_sessionLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                      .arg(Theme::current().textTertiary.name()));

    overlayLayout->addStretch();
    overlayLayout->addWidget(m_timeLabel);
    overlayLayout->addWidget(m_sessionLabel);
    overlayLayout->addStretch();

    stackLayout->addWidget(m_ring);
    stackLayout->addWidget(overlay);
    rootLayout->addWidget(ringStack, 0, Qt::AlignHCenter);

    // 当前目标名（黄色大字，当前目标文本字号=30 半粗 #FFD700；
    // 上边距 -10 抵消圆环下边距 10 → 紧贴圆环，下边距 10）
    m_goalNameLabel = new QLabel;
    // 对象名：探针靠它从外部读"页面此刻显示的目标名"（核对小组件换目标后的反向同步）
    m_goalNameLabel->setObjectName(QStringLiteral("goalNameLabel"));
    m_goalNameLabel->setAlignment(Qt::AlignCenter);
    QFont goalFont = m_goalNameLabel->font();
    goalFont.setPixelSize(30);
    goalFont.setWeight(QFont::DemiBold);
    m_goalNameLabel->setFont(goalFont);
    m_goalNameLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                      .arg(Theme::color(ThemeColor::Gold).name()));
    // 固定占位高度：选择/清空目标只换文字，不引起布局跳动（隐藏占位语义）
    // 占位高度固定（当前目标文本最小高的常量占位语义）：
    // 空文本与有文本时高度一致，避免首次选择目标时布局上下顶动
    m_goalNameLabel->setFixedHeight(m_goalNameLabel->fontMetrics().height());
    m_goalNameLabel->setMaximumWidth(400);
    rootLayout->addWidget(m_goalNameLabel, 0, Qt::AlignHCenter);
    rootLayout->addSpacing(10);

    // 控制行：重置 / 播放暂停 / 停止 / 白噪音（44x44 圆形按钮 + 20px 矢量图标，间距 12，
    // 按钮阴影三态）。按钮自带 6px 阴影余量：
    // 布局间距置 0，可视间距仍是 12px。
    const auto roundIconButton = [this](const char *iconPath, const QString &tooltip) {
        auto *button = new HoverShadowButton(HoverShadowButton::Circle, 6, this);
        button->setBodySize(44);
        button->setIconSize(QSize(24, 24));
        setThemedIcon(button, QString::fromUtf8(iconPath), ThemeColor::TextSecondary, 24);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(tooltip);
        button->setBodyColors(ThemeColor::CardBackground, ThemeColor::None, ThemeColor::TextSecondary);
        return button;
    };
    auto *controlRow = new QHBoxLayout;
    controlRow->setAlignment(Qt::AlignCenter);
    controlRow->setSpacing(0);
    auto *resetButton = roundIconButton(session_icons::kResetIcon, QStringLiteral("重置"));
    m_playButton = roundIconButton(session_icons::kPlayIcon, QStringLiteral("播放/暂停"));
    auto *stopButton = roundIconButton(session_icons::kStopIcon, QStringLiteral("停止"));
    m_whiteNoiseButton = roundIconButton(session_icons::kWhiteNoiseIcon, QStringLiteral("播放白噪音"));
    m_whiteNoiseButton->setVisible(false); // 跟随"启用白噪音"设置
    // 这两个图标依赖运行状态，换主题时按当前状态重渲染
    Theme::onThemeChanged(m_playButton, [this]() { renderPlayIcon(); });
    Theme::onThemeChanged(m_whiteNoiseButton, [this]() { renderWhiteNoiseIcon(); });
    controlRow->addWidget(resetButton);
    controlRow->addWidget(m_playButton);
    controlRow->addWidget(stopButton);
    controlRow->addWidget(m_whiteNoiseButton);
    rootLayout->addLayout(controlRow);
    rootLayout->addSpacing(14); // 控制行外边距 0,0,0,20（含按钮 6px 阴影余量）

    // 目标操作行：选择 / 清空 / 添加（32x32 按钮 + 16px 矢量图标，间距 8）
    const auto smallIconButton = [this](const char *iconPath, const QString &tooltip) {
        auto *button = new QPushButton(this);
        button->setFixedSize(32, 32);
        button->setIconSize(QSize(20, 20));
        setThemedIcon(button, QString::fromUtf8(iconPath), ThemeColor::TextSecondary, 20);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(tooltip);
        button->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: %1; border: 1px solid %2; border-radius: 8px; }"
            "QPushButton:hover { background-color: %3; }")
                                  .arg(Theme::current().cardBackground.name(),
                                       Theme::current().borderColor.name(),
                                       Theme::current().hoverColor.name()));
        return button;
    };
    auto *goalRow = new QHBoxLayout;
    goalRow->setAlignment(Qt::AlignCenter);
    goalRow->setSpacing(8);
    m_goalButton = smallIconButton(session_icons::kSelectGoalIcon, QStringLiteral("选择目标"));
    auto *clearGoalButton = smallIconButton(session_icons::kDismissIcon, QStringLiteral("清空当前目标"));
    auto *addGoalButton = smallIconButton(session_icons::kAddGoalIcon, QStringLiteral("添加目标"));
    goalRow->addWidget(m_goalButton);
    goalRow->addWidget(clearGoalButton);
    goalRow->addWidget(addGoalButton);
    rootLayout->addLayout(goalRow);
    rootLayout->addStretch(1);

    connect(clearGoalButton, &QPushButton::clicked, this, [this]() {
        // 仅把目标设为全局目标（不重置计时；
        // 与计时器页的 clearGoal 不同，番茄钟页这里从来不动计时状态）
        m_session.setGoalId(QStringLiteral("global-goal"));
        updateDisplay();
    });
    connect(addGoalButton, &QPushButton::clicked, this, [this]() {
        // 有进行中的目标则挂为其子目标，否则加为根目标；
        // 新目标选中并重置计时（SelectGoal → ResetTimer）
        AddGoalDialog dialog(QStringLiteral("添加目标"), this);
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const QString addedId = m_session.addGoalRelativeToCurrent(
            dialog.goalTitle(), dialog.description(), dialog.goalType());
        if (addedId.isEmpty()) {
            MessageBoxWindow::information(this, QStringLiteral("添加失败"),
                                          m_session.lastGoalError());
        }
        updateDisplay();
    });

    connect(m_whiteNoiseButton, &QPushButton::clicked, this, [this]() {
        // 播放/暂停白噪音
        if (AudioService::instance().isWhiteNoisePlaying()) {
            AudioService::instance().stopWhiteNoise();
        } else {
            AudioService::instance().playWhiteNoise();
        }
        updateWhiteNoiseButton();
    });
    // 白噪音可能从另一页/小组件开关：AudioService 只在状态真的变了时发一条信号，
    // 页面不再靠每秒 tick 去轮询它（ADR-0077；时钟空闲时也照样跟得上）。
    connect(&AudioService::instance(), &AudioService::whiteNoisePlayingChanged, this,
            [this](bool) {
                if (!isVisible()) {
                    m_refreshGate.markDirty();
                    return;
                }
                updateWhiteNoiseButton();
            });

    connect(m_workButton, &QPushButton::clicked, this, [this]() {
        jiwei_pomodoro_switch_to_work(m_pomodoro);
        m_sessions.refreshClock(); // 切换模式会停表：时钟要重新判断
        updateDisplay();
    });
    connect(m_breakButton, &QPushButton::clicked, this, [this]() {
        jiwei_pomodoro_switch_to_break(m_pomodoro);
        m_sessions.refreshClock(); // 切换模式会停表：时钟要重新判断
        updateDisplay();
    });
    connect(m_playButton, &QPushButton::clicked, this, &PomodoroPage::checkConflictThenPlay);
    connect(stopButton, &QPushButton::clicked, this, &PomodoroPage::stopWithRecord);
    connect(resetButton, &QPushButton::clicked, this, [this]() {
        jiwei_pomodoro_reset(m_pomodoro);
        m_sessions.refreshClock(); // 重置会停表：时钟要重新判断
        updateDisplay();
    });
    connect(m_goalButton, &QPushButton::clicked, this, &PomodoroPage::selectGoal);

    // **不再自持 1s 推进定时器**：推进与广播都归 `SessionRegistry::startClock()` 那个
    // 唯一时钟源（这里服务自己持有计时器、页面只订阅属性变更通知）。
    connect(&m_sessions, &SessionRegistry::ticked, this, [this](TimerKind kind) {
        if (kind != TimerKind::Pomodoro) {
            return;
        }
        // 推进只画：小组件由 `ticked` 跟同一拍，不再把它当 `stateChanged` 再广播一次。
        updateDisplay(false);
    });

    // Enter → 快速记录窗（番茄钟页按键处理）
    installQuickRecordHandler(this, m_context, [this]() { return m_session.goalId(); });

    updateDisplay();
}

void PomodoroPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // 隐藏期间只记了脏：这一拍补刷成**当前**值，不是停表那一刻的值。
    if (m_refreshGate.shouldRefreshOnShow()) {
        updateDisplay();
    }
}

void PomodoroPage::updateDisplay(bool notify)
{
    // 页面不可见时只记脏：推进仍在注册表里继续（隐藏页不停表），但渲染留到
    // `showEvent` 补一次。这样空闲/隐藏时不再每秒重跑一遍 `updateDisplay` 与广播。
    if (!isVisible()) {
        m_refreshGate.markDirty();
        return;
    }
    m_refreshGate.markClean();

    const int minutes = jiwei_pomodoro_minutes(m_pomodoro);
    const int seconds = jiwei_pomodoro_seconds(m_pomodoro);
    const bool active = jiwei_pomodoro_is_active(m_pomodoro);
    const bool isWork = jiwei_pomodoro_is_work_session(m_pomodoro);

    m_timeLabel->setText(QString::fromUtf8("%1:%2").arg(minutes, 2, 10, QLatin1Char('0')).arg(seconds, 2, 10, QLatin1Char('0')));
    // 读数每秒都变；这一句只在工作/休息真的翻转时才写（同值 setText 仍会 relayout）。
    const QString sessionText = isWork ? QStringLiteral("Focus Time") : QStringLiteral("Break Time");
    if (m_sessionLabel->text() != sessionText) {
        m_sessionLabel->setText(sessionText);
    }
    m_ring->setProgress(jiwei_pomodoro_progress(m_pomodoro));
    // 环与按钮配色随工作/休息
    const QColor ringColor = isWork ? Theme::color(ThemeColor::Rose)
                                     : Theme::color(ThemeColor::StatusGreen);
    m_ring->setRingColor(ringColor);

    // 工作/休息按钮着色：两态配色在构造时已设置，这里只切激活态
    // （选中状态切换）
    m_workButton->setChecked(isWork);
    m_breakButton->setChecked(!isWork);

    // 目标名（黄色大字，空则清空文字；标签保留固定占位高度，不引起布局跳动）
    updateGoalName();

    // 播放/暂停图标（播放图标/暂停图标）
    if (active != m_lastPlayState) {
        m_lastPlayState = active;
        renderPlayIcon();
    }
    updateWhiteNoiseButton();
    // 状态已刷新 → 通知小组件立刻跟（共享服务的属性变更通知）。
    // 放在 updateDisplay 末尾，重置/播放暂停/停止/切换模式/应用设置所有入口一并覆盖。
    // 通知出口只有一个：会话注册表。每秒推进那一拍传 `notify=false`。
    if (notify) {
        m_sessions.notifyStateChanged(TimerKind::Pomodoro);
    }
}

void PomodoroPage::debugResetForProbe()
{
    // 与重置按钮回调同一条路径（--debug-widget-reset-sync 用）
    jiwei_pomodoro_reset(m_pomodoro);
    m_sessions.refreshClock();
    updateDisplay();
}

QString PomodoroPage::debugTimeText() const
{
    return m_timeLabel != nullptr ? m_timeLabel->text() : QString();
}

void PomodoroPage::renderPlayIcon()
{
    if (m_playButton == nullptr) {
        return;
    }
    m_playButton->setIcon(renderVectorIcon(QString::fromUtf8(m_lastPlayState ? session_icons::kPauseIcon : session_icons::kPlayIcon),
                                           Theme::color(ThemeColor::TextSecondary), 24,
                                           devicePixelRatioF()));
}

void PomodoroPage::renderWhiteNoiseIcon()
{
    if (m_whiteNoiseButton == nullptr) {
        return;
    }
    // 播放中固定绿色（语义色），未播放用主题次要文字色
    const bool playing = AudioService::instance().isWhiteNoisePlaying();
    const QColor color = playing ? Theme::color(ThemeColor::StatusGreen)
                                 : Theme::color(ThemeColor::TextSecondary);
    m_whiteNoiseButton->setIcon(renderVectorIcon(QString::fromUtf8(session_icons::kWhiteNoiseIcon), color, 24,
                                                 devicePixelRatioF()));
}

void PomodoroPage::updateGoalName()
{
    // 页面不可见：只记脏，显示时 `updateDisplay` 会一并把目标名刷成当前值。
    if (!isVisible()) {
        m_refreshGate.markDirty();
        return;
    }
    // `番茄钟页刷新目标名`：**只**更新目标名标签。
    // 由 `updateDisplay()` 调用；小组件换目标时外部走完整的 `updateDisplay()`。
    const QString title = m_session.goalTitle();
    if (m_goalNameLabel->text() != title) {
        m_goalNameLabel->setText(title);
    }
}

void PomodoroPage::updateWhiteNoiseButton()
{
    // 可见性/提示/颜色是共用口径（决策在 controls/WhiteNoiseButton.h，纯函数、有测试）：
    // 设置里是否启用决定可见性，播放状态决定提示与颜色。这里只负责落到控件上。
    const bool playing = AudioService::instance().isWhiteNoisePlaying();
    // 未播放色：两页用主题次要文字色（小组件用固定灰 #6B7280，那是有意保留的一处差异）
    const session::WhiteNoisePresentation presentation = session::whiteNoisePresentation(
        Settings::instance().current().whiteNoiseEnabled, playing,
        Theme::color(ThemeColor::TextSecondary));
    // 每秒调用：仅在状态变化时更新（避免逐秒重建样式表）
    if (m_whiteNoiseInitialized && presentation.visible == m_whiteNoiseVisible
        && playing == m_whiteNoisePlaying) {
        return;
    }
    m_whiteNoiseInitialized = true;
    // 保持与其它控制按钮一致的圆形外观，仅换图标颜色
    m_whiteNoiseButton->setVisible(presentation.visible);
    m_whiteNoiseButton->setToolTip(presentation.tooltip);
    renderWhiteNoiseIcon();
    m_whiteNoiseVisible = presentation.visible;
    m_whiteNoisePlaying = playing;
}

void PomodoroPage::checkConflictThenPlay()
{
    // 互斥：同一目标不能同时被两种计时器计时（裁定与注册表同步在控制器里）
    if (const QString conflict = m_session.togglePlayPause(); !conflict.isEmpty()) {
        MessageBoxWindow::information(this, QStringLiteral("提示"), conflict);
        return;
    }
    updateDisplay();
}

void PomodoroPage::stopWithRecord()
{
    m_session.stopAndRecord();
    updateDisplay();
}

void PomodoroPage::debugAddChildGoal(const QString &title)
{
    m_session.addGoalRelativeToCurrent(title, QString(), 0);
    updateDisplay();
}

void PomodoroPage::selectGoal()
{
    FlatGoalsGuard flat = m_context.goals->flatten();
    if (!flat) {
        return;
    }
    GoalSelectionMenu menu(this);
    // 样式（含阴影区）由 GoalSelectionMenu 构造函数统一设置，这里不要再覆盖
    if (!buildGoalSelectionMenu(&menu, flat)) {
        // 空列表占位（"没有正在进行的目标"）
        menu.addAction(QStringLiteral("没有正在进行的目标"))->setEnabled(false);
    }

    QAction *chosen = menu.exec(QCursor::pos());
    // 点击带次级菜单的父目标时由 GoalSelectionMenu 记录 id（exec 返回空）
    const QString newGoalId = chosen != nullptr ? chosen->data().toString() : menu.chosenGoalId();
    if (!newGoalId.isEmpty()) {
        // 选择目标后重置计时（SelectGoal → ResetTimer 的语义在控制器里）
        m_session.selectGoal(newGoalId);
        updateDisplay();
    }
}

} // namespace jiwei
