#include "TimerPage.h"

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

#include <QCursor>
#include <QDateTime>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

namespace jiwei
{
namespace
{
NumberScroll *makeDigit(int maxValue)
{
    auto *digit = new NumberScroll(maxValue);
    digit->setEditable(true);
    return digit;
}

} // namespace

TimerPage::TimerPage(const AppContext &context, TimerHandles &handles, SessionController &session,
                     SessionRegistry &sessions, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_handles(handles)
    , m_session(session)
    , m_sessions(sessions)
{
    m_timer = handles.timer; // 全局共享句柄（与小组件窗同源）

    auto *rootLayout = new QVBoxLayout(this);
    // 设计：布局外边距=20、整块垂直居中
    rootLayout->setContentsMargins(20, 20, 20, 20);
    rootLayout->setSpacing(0);
    rootLayout->addStretch(1);

    // 模式切换：计时/倒计时（内边距 20,12、圆角 16、
    // 默认字号 12、Medium 字重、按钮阴影阴影；激活 #3B82F6 白字，未激活卡片底灰字）。
    // 按钮自带 4px 阴影余量：布局间距置 0，可视间距仍是 8px。
    auto *modeRow = new QHBoxLayout;
    modeRow->setAlignment(Qt::AlignCenter);
    modeRow->setSpacing(0);
    m_stopwatchButton = new HoverShadowButton(HoverShadowButton::Rounded, 4, this);
    m_stopwatchButton->setText(QStringLiteral("计时"));
    m_countdownButton = new HoverShadowButton(HoverShadowButton::Rounded, 4, this);
    m_countdownButton->setText(QStringLiteral("倒计时"));
    for (HoverShadowButton *button : {m_stopwatchButton, m_countdownButton}) {
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setBodyColors(ThemeColor::CardBackground, Theme::color(ThemeColor::ButtonBorder),
                              ThemeColor::TextSecondary);
        button->setCheckedColors(Theme::color(ThemeColor::StatusBlue), Qt::white);
        modeRow->addWidget(button);
    }
    m_stopwatchButton->setChecked(true);
    rootLayout->addLayout(modeRow);
    rootLayout->addSpacing(16); // 模式行外边距 0,0,0,20（含按钮 4px 阴影余量）

    // 会话标签（"Stopwatch"/"Countdown"，会话标签字号=14）
    m_sessionLabel = new QLabel(QStringLiteral("Stopwatch"));
    m_sessionLabel->setAlignment(Qt::AlignCenter);
    QFont sessionFont = m_sessionLabel->font();
    sessionFont.setPixelSize(14);
    m_sessionLabel->setFont(sessionFont);
    m_sessionLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                      .arg(Theme::current().textTertiary.name()));
    rootLayout->addWidget(m_sessionLabel);
    rootLayout->addSpacing(10); // 会话标签外边距 0,0,0,10

    // 数字面板（680x140，天组左对齐 20px，
    // 时/分/秒组在整面板宽度内居中——网格两个子元素按各自对齐独立布局）
    buildDigits();
    const auto unitLabel = [](const QString &text) {
        auto *label = new QLabel(text);
        label->setAlignment(Qt::AlignCenter);
        QFont font = label->font();
        font.setPixelSize(12); // 单位标签样式字号=12
        label->setFont(font);
        label->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                 .arg(Theme::current().textTertiary.name()));
        return label;
    };
    const auto colonLabel = []() {
        auto *colon = new QLabel(QStringLiteral(":"));
        colon->setAlignment(Qt::AlignCenter);
        QFont font = colon->font();
        font.setPixelSize(48); // 分隔符样式字号=48 粗体
        font.setBold(true);
        colon->setFont(font);
        colon->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                 .arg(Theme::current().textPrimary.name()));
        return colon;
    };
    const auto digitColumn = [&unitLabel](const QString &unit, NumberScroll *const *digits,
                                          int count) {
        auto *column = new QVBoxLayout;
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4); // 单位标签外边距 0,0,0,4
        column->addWidget(unitLabel(unit));
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
        for (int i = 0; i < count; ++i) {
            row->addWidget(digits[i]);
        }
        column->addLayout(row);
        return column;
    };

    auto *displayPanel = new QWidget(this);
    displayPanel->setFixedSize(680, 140); // 布局宽=680 + 数字面板高=140

    // 天组（水平对齐=左 + 外边距 20,0,0,0）
    QWidget *daysWidget = new QWidget(displayPanel);
    auto *daysColumn = digitColumn(QStringLiteral("天"), m_days, 3);
    daysWidget->setLayout(daysColumn);
    // 时/分/秒居中组（水平对齐=居中，冒号两侧外边距 8）
    QWidget *centerWidget = new QWidget(displayPanel);
    auto *centerRow = new QHBoxLayout(centerWidget);
    centerRow->setContentsMargins(0, 0, 0, 0);
    centerRow->setSpacing(0);
    centerRow->addLayout(digitColumn(QStringLiteral("时"), m_hours, 2));
    centerRow->addSpacing(8);
    centerRow->addWidget(colonLabel());
    centerRow->addSpacing(8);
    centerRow->addLayout(digitColumn(QStringLiteral("分"), m_minutes, 2));
    centerRow->addSpacing(8);
    centerRow->addWidget(colonLabel());
    centerRow->addSpacing(8);
    centerRow->addLayout(digitColumn(QStringLiteral("秒"), m_seconds, 2));
    // 两组在固定面板内绝对定位（网格子元素按对齐方式独立摆放）
    daysWidget->adjustSize();
    centerWidget->adjustSize();
    daysWidget->move(20, (140 - daysWidget->height()) / 2);
    centerWidget->move((680 - centerWidget->width()) / 2, (140 - centerWidget->height()) / 2);

    rootLayout->addWidget(displayPanel, 0, Qt::AlignHCenter);
    rootLayout->addSpacing(20); // 数字面板外边距 0,0,0,20

    // 当前目标名（黄色大字，当前目标文本字号=30 半粗 #FFD700）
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
    m_goalNameLabel->setMaximumWidth(680);
    rootLayout->addWidget(m_goalNameLabel, 0, Qt::AlignHCenter);
    rootLayout->addSpacing(15); // 当前目标文本外边距 0,0,0,15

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
    rootLayout->addSpacing(18); // 控制行外边距 0,0,0,24（含按钮 6px 阴影余量）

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
        // 停表并把目标设为全局目标，显示复位到默认值
        m_session.clearGoal();
        updateDisplay(true); // 清空目标后的总时间比较滚动
    });
    connect(addGoalButton, &QPushButton::clicked, this, [this]() {
        // 有进行中的目标则挂为其子目标，否则加为根目标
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
        updateDisplay(true);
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

    connect(m_stopwatchButton, &QPushButton::clicked, this, [this]() {
        jiwei_timer_switch_to_stopwatch(m_timer, m_session.goalSeedSeconds());
        m_sessions.refreshClock(); // 切换模式会停表：时钟要重新判断
        updateDisplay(true); // 按状态刷新数字
    });
    connect(m_countdownButton, &QPushButton::clicked, this, [this]() {
        jiwei_timer_switch_to_countdown(m_timer);
        m_sessions.refreshClock(); // 切换模式会停表：时钟要重新判断
        updateDisplay(true); // 按状态刷新数字
    });
    connect(m_playButton, &QPushButton::clicked, this, &TimerPage::togglePlayPause);
    connect(stopButton, &QPushButton::clicked, this, &TimerPage::stopWithRecord);
    connect(resetButton, &QPushButton::clicked, this, [this]() {
        jiwei_timer_reset(m_timer);
        m_sessions.refreshClock(); // 重置会停表：时钟要重新判断
        updateDisplay(true); // 重置后按总时间比较的全局方向滚动
    });
    connect(m_goalButton, &QPushButton::clicked, this, &TimerPage::selectGoal);

    // 数字编辑（空闲时）→ 同步回计时器
    for (NumberScroll *digit : m_allDigits) {
        connect(digit, &NumberScroll::valueChanged, this, [this](int) {
            if (!m_updatingUi) {
                applyScrollerValues();
            }
        });
    }

    // **不再自持 1s 推进定时器**：推进（`m_session.tick()`）与广播都由
    // `SessionRegistry::startClock()` 那个唯一时钟源负责（这里服务自己持有
    // 计时器、页面只订阅属性变更通知）。本页现在只订阅 `ticked` 渲染。
    connect(&m_sessions, &SessionRegistry::ticked, this, [this](TimerKind kind) {
        if (kind != TimerKind::Timer) {
            return;
        }
        // 推进只画：`updateDisplay()` 里已经带 `updateEditable()`，也不再广播 stateChanged。
        // 小组件由 `ticked` 跟同一拍；把"推进"当"状态变了"会让它同拍刷两遍。
        updateDisplay(true, false);
    });

    // Enter → 快速记录窗（计时器页按键处理）
    installQuickRecordHandler(this, m_context, [this]() { return m_session.goalId(); });

    updateDisplay(false);
}

void TimerPage::debugStartStopwatch()
{
    if (!jiwei_timer_is_active(m_timer) && !jiwei_timer_is_stopwatch(m_timer)) {
        jiwei_timer_switch_to_stopwatch(m_timer, m_session.goalSeedSeconds());
    }
    if (!jiwei_timer_is_active(m_timer)) {
        jiwei_timer_toggle_play_pause(m_timer);
        m_session.debugSyncActiveState();
    }
    m_sessions.refreshClock(); // 直接动过句柄：时钟要重新判断
    updateDisplay(true);
}

void TimerPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // 隐藏期间只记了脏：这一拍补刷成**当前**值，不是停表那一刻的值。
    if (m_refreshGate.shouldRefreshOnShow()) {
        updateDisplay(false);
    }
}

void TimerPage::buildDigits()
{
    // 数位上限：
    // 天 9/9/9；时十位 2、时个位随时十位收缩（2→3，否则 9）；分/秒十位 5；分/秒个位 9。
    const int dayMax[3] = {9, 9, 9};
    for (int i = 0; i < 3; ++i) {
        m_days[i] = makeDigit(dayMax[i]);
        m_allDigits.append(m_days[i]);
    }
    const int hourMax[2] = {2, 9};
    for (int i = 0; i < 2; ++i) {
        m_hours[i] = makeDigit(hourMax[i]);
        m_allDigits.append(m_hours[i]);
    }
    for (int i = 0; i < 2; ++i) {
        m_minutes[i] = makeDigit(i == 0 ? 5 : 9);
        m_allDigits.append(m_minutes[i]);
    }
    for (int i = 0; i < 2; ++i) {
        m_seconds[i] = makeDigit(i == 0 ? 5 : 9);
        m_allDigits.append(m_seconds[i]);
    }
}

void TimerPage::updateDisplay(bool animate, bool notify)
{
    // 页面不可见时只记脏：推进仍在注册表里继续（隐藏页不停表），但渲染留到
    // `showEvent` 补一次。这样空闲/隐藏时不再每秒重跑一遍数字滚动与广播。
    if (!isVisible()) {
        m_refreshGate.markDirty();
        return;
    }
    m_refreshGate.markClean();

    int days = 0, hours = 0, minutes = 0, seconds = 0;
    jiwei_timer_parts(m_timer, &days, &hours, &minutes, &seconds);

    // 滚动方向全局判定：与上次显示的总秒数比较，整体增加所有位向上滚、
    // 整体减少所有位向下滚（进位 9→0 / 借位 0→9 由 NumberScroll 沿同方向绕行），
    // 避免各数位按自身值增减独立判断导致方向打架（如 09→10 时个位向下、十位向上）。
    const qint64 total = ((qint64(days) * 24 + hours) * 60 + minutes) * 60 + seconds;
    ScrollDirection globalDir = ScrollDirection::Auto;
    if (animate && m_lastTotalSeconds >= 0) {
        if (total > m_lastTotalSeconds) {
            globalDir = ScrollDirection::Up;
        } else if (total < m_lastTotalSeconds) {
            globalDir = ScrollDirection::Down;
        }
    }
    // 临时诊断日志（排查切换滚动方向问题后移除）
    if (qEnvironmentVariableIsSet("JIWEI_DEBUG_SETVALUE") && animate) {
        QFile logFile(QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                      + QStringLiteral("/jiwei_setvalue.log"));
        if (logFile.open(QIODevice::Append | QIODevice::Text)) {
            logFile.write(QStringLiteral("updateDisplay: last=%1 new=%2 dir=%3\n")
                              .arg(m_lastTotalSeconds)
                              .arg(total)
                              .arg(globalDir == ScrollDirection::Up
                                       ? QStringLiteral("Up")
                                       : (globalDir == ScrollDirection::Down ? QStringLiteral("Down")
                                                                             : QStringLiteral("Auto")))
                              .toUtf8());
            logFile.close();
        }
    }
    m_lastTotalSeconds = total;

    m_updatingUi = true;
    m_days[0]->setValue(days / 100, animate, globalDir);
    m_days[1]->setValue(days / 10 % 10, animate, globalDir);
    m_days[2]->setValue(days % 10, animate, globalDir);
    // 时个位上限随时十位变化（小时的十位变化 → 设置数字上限）
    m_hours[0]->setMaxValue(2);
    m_hours[0]->setValue(hours / 10, animate, globalDir);
    m_hours[1]->setMaxValue(m_hours[0]->value() == 2 ? 3 : 9);
    m_hours[1]->setValue(hours % 10, animate, globalDir);
    m_minutes[0]->setValue(minutes / 10, animate, globalDir);
    m_minutes[1]->setValue(minutes % 10, animate, globalDir);
    m_seconds[0]->setValue(seconds / 10, animate, globalDir);
    m_seconds[1]->setValue(seconds % 10, animate, globalDir);
    m_updatingUi = false;

    const bool active = jiwei_timer_is_active(m_timer);
    const bool stopwatch = jiwei_timer_is_stopwatch(m_timer);
    // 播放/暂停矢量图标（播放图标/暂停图标）
    if (active != m_lastPlayState) {
        m_lastPlayState = active;
        renderPlayIcon();
    }
    // 模式按钮：两态配色在构造时已设置，这里只切激活态
    m_stopwatchButton->setChecked(stopwatch);
    m_countdownButton->setChecked(!stopwatch);

    // 会话标签与目标名（会话标签/当前目标文本）：同值不写控件。
    // 标签本身每秒都会被 `updateDisplay` 走到，同值 `setText` 仍会触发 relayout。
    const QString sessionText = stopwatch ? QStringLiteral("Stopwatch")
                                          : QStringLiteral("Countdown");
    if (m_sessionLabel->text() != sessionText) {
        m_sessionLabel->setText(sessionText);
    }
    updateGoalName();

    updateWhiteNoiseButton();
    updateEditable();
    // 状态已刷新 → 通知小组件立刻跟（共享服务的属性变更通知）。
    // 放在 updateDisplay 末尾，重置/播放暂停/停止/切换模式/应用设置所有入口一并覆盖。
    // 每秒推进那一拍传 `notify=false`：它只画读数，小组件已经由 `ticked` 跟上了。
    if (notify) {
        m_sessions.notifyStateChanged(TimerKind::Timer);
    }
}

void TimerPage::updateGoalName()
{
    // 页面不可见：只记脏，显示时 `updateDisplay` 会一并把目标名刷成当前值。
    if (!isVisible()) {
        m_refreshGate.markDirty();
        return;
    }
    // `计时器页刷新目标名`：**只**更新目标名标签。
    //
    // 由 `updateDisplay()` 调用。小组件换目标时外部走的是完整的 `updateDisplay(false)`
    // ——目标换了，秒表读数也会按新目标的累计时长重新起步，只刷名字不够
    // （见 `MainWindow` 的 `goalChanged` 分支、ADR-0002 的修订）。
    const QString title = m_session.goalTitle();
    if (m_goalNameLabel->text() != title) {
        m_goalNameLabel->setText(title);
    }
}

void TimerPage::updateWhiteNoiseButton()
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
        && playing == m_whiteNoisePlayingState) {
        return;
    }
    m_whiteNoiseInitialized = true;
    // 保持与其它控制按钮一致的圆形外观，仅换图标颜色
    m_whiteNoiseButton->setVisible(presentation.visible);
    m_whiteNoiseButton->setToolTip(presentation.tooltip);
    renderWhiteNoiseIcon();
    m_whiteNoiseVisible = presentation.visible;
    m_whiteNoisePlayingState = playing;
}

void TimerPage::debugResetForProbe()
{
    // 与重置按钮回调同一条路径（--debug-widget-reset-sync 用）
    jiwei_timer_reset(m_timer);
    m_sessions.refreshClock();
    updateDisplay(true);
}

void TimerPage::renderPlayIcon()
{
    if (m_playButton == nullptr) {
        return;
    }
    m_playButton->setIcon(renderVectorIcon(QString::fromUtf8(m_lastPlayState ? session_icons::kPauseIcon : session_icons::kPlayIcon),
                                           Theme::color(ThemeColor::TextSecondary), 24,
                                           devicePixelRatioF()));
}

void TimerPage::renderWhiteNoiseIcon()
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

void TimerPage::updateEditable()
{
    // 语义：活跃中或存在进行中的会话（暂停）时都不可编辑数字
    const bool editable = !jiwei_timer_is_active(m_timer)
                          && !jiwei_timer_is_session_started(m_timer);
    for (NumberScroll *digit : m_allDigits) {
        digit->setEditable(editable);
    }
}

void TimerPage::applyScrollerValues()
{
    // 与 `updateEditable()` 同一条判据：进行中**或暂停中**都不是"空闲"，改数位会让
    // 计时器的显示与 session_start 对不上（暂停中的会话接下来算 elapsed 会错）。
    if (jiwei_timer_is_active(m_timer) || jiwei_timer_is_session_started(m_timer)) {
        return;
    }
    const int days = m_days[0]->value() * 100 + m_days[1]->value() * 10 + m_days[2]->value();
    const int hours = qMin(23, m_hours[0]->value() * 10 + m_hours[1]->value());
    const int minutes = qMin(59, m_minutes[0]->value() * 10 + m_minutes[1]->value());
    const int seconds = qMin(59, m_seconds[0]->value() * 10 + m_seconds[1]->value());
    jiwei_timer_set_current_time(m_timer, days, hours, minutes, seconds);
    if (!jiwei_timer_is_stopwatch(m_timer)) {
        jiwei_timer_set_countdown_time(m_timer, days, hours, minutes, seconds);
    }
    updateDisplay(false);
}

void TimerPage::togglePlayPause()
{
    // 互斥：同一目标不能同时被两种计时器计时（裁定与注册表同步在控制器里）
    if (const QString conflict = m_session.togglePlayPause(); !conflict.isEmpty()) {
        MessageBoxWindow::information(this, QStringLiteral("提示"), conflict);
        return;
    }
    updateDisplay(true);
}

void TimerPage::stopWithRecord()
{
    m_session.stopAndRecord();
    updateDisplay(true); // 属性变更通知驱动的动画回零
}

void TimerPage::debugAddChildGoal(const QString &title)
{
    m_session.addGoalRelativeToCurrent(title, QString(), 0);
    updateDisplay(true);
}

void TimerPage::selectGoal()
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
        // 停表 / 倒计时重置 / 秒表起步 / 注册表同步都在控制器（同一目标且未计时的
        // early-return 也在其中）
        m_session.selectGoal(newGoalId);
        updateDisplay(true); // 按状态刷新数字
    }
}

} // namespace jiwei
