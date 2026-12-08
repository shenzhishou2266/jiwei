// 计时器页：计时器页。滚动数字 + 秒表/倒计时切换 + 计时控制。
#pragma once

#include <QWidget>

#include "appcontext.h"
#include "controls/HoverEffects.h"
#include "controls/NumberScroll.h"
#include "controls/RefreshGate.h"
#include "session/SessionController.h"

class QLabel;
class QPushButton;
class QTimer;

namespace jiwei
{

class TimerPage : public QWidget
{
    Q_OBJECT

public:
    explicit TimerPage(const AppContext &context, TimerHandles &handles,
                       SessionController &session, SessionRegistry &sessions,
                       QWidget *parent = nullptr);

    /// 调试辅助（--autoplay）：空闲时自动开始秒表计时。
    void debugStartStopwatch();

    /// 调试辅助（--debug-add-child）：复现"在当前目标下添加子目标"的完整流程，
    /// 跳过对话框直接走按钮回调里的同一段逻辑，用于核对页面是否同步显示新子目标。
    void debugAddChildGoal(const QString &title);

    /// 调试：走与重置按钮同一条路径（页面主动重置）。
    void debugResetForProbe();

    /// 调试：页面最近一次渲染出的总秒数（`m_lastTotalSeconds`）。用来核对
    /// "小组件选目标 → 主页读数跟着按累计时长起步"，读的是**显示值**不是句柄。
    qint64 debugDisplayedTotalSeconds() const { return m_lastTotalSeconds; }

    /// 计时状态被别处（小组件窗）改动后刷新显示（这里小组件改的是同一个
    /// 计时服务，其属性变更通知直接驱动本页刷新）。默认不播数字动画（设置变更、
    /// 隐藏页补刷这类"只要当前值"的场景）；按钮动作与小组件触发的重置/停止/换目标都传
    /// `true`，与页面自己点按钮时的滚动切换保持一致。
    ///
    /// `notify=false` 是**每秒推进**那一拍用的：它只把读数画到屏幕上，不广播
    /// `stateChanged`。小组件已经通过 `ticked` 收到同一拍；再把"推进"说成"状态变了"
    /// 会让它同拍刷两遍（见 `WidgetWindow::onSessionTicked` / `onStateChanged`）。
    void updateDisplay(bool animate = false, bool notify = true);

protected:
    /// 隐藏期间只记脏；显示时用 `RefreshGate` 补一次（ADR-0065/0077）。
    void showEvent(QShowEvent *event) override;

private:
    void buildDigits();
    void updateEditable();
    void updateWhiteNoiseButton();
    /// 只刷新目标名标签（`计时器页刷新目标名`，`updateDisplay()` 内部用）。
    void updateGoalName();
    // 图标位图要按当前主题色重渲染（换主题时通过 Theme::onThemeChanged 回调）
    void renderPlayIcon();
    void renderWhiteNoiseIcon();
    void togglePlayPause();
    void stopWithRecord();
    void selectGoal();
    void applyScrollerValues();

    const AppContext &m_context;
    TimerHandles &m_handles;
    SessionController &m_session;
    /// 通知出口（同 `PomodoroPage`：两个信号都从注册表发，本页不再自己声明）。
    SessionRegistry &m_sessions;
    jiwei_timer_handle *m_timer = nullptr;

    NumberScroll *m_days[3] = {};
    NumberScroll *m_hours[2] = {};
    NumberScroll *m_minutes[2] = {};
    NumberScroll *m_seconds[2] = {};
    QList<NumberScroll *> m_allDigits;

    HoverShadowButton *m_playButton = nullptr;
    QPushButton *m_goalButton = nullptr;
    HoverShadowButton *m_stopwatchButton = nullptr;
    HoverShadowButton *m_countdownButton = nullptr;
    HoverShadowButton *m_whiteNoiseButton = nullptr; // 白噪音快捷开关
    QLabel *m_sessionLabel = nullptr;          // Stopwatch/Countdown
    QLabel *m_goalNameLabel = nullptr;         // 当前目标名（黄色大字，对应当前目标文本）
    bool m_whiteNoiseInitialized = false;
    bool m_whiteNoiseVisible = false;
    bool m_whiteNoisePlayingState = false;
    bool m_lastPlayState = false; // 播放/暂停图标当前状态（避免每秒重渲染图标）

    QString m_goalId = QStringLiteral("global-goal");
    bool m_updatingUi = false;
    qint64 m_lastTotalSeconds = -1; // 上次显示的总秒数：两次比较决定所有数位的滚动方向
    /// 隐藏页的刷新闸门：不可见时只记脏，`showEvent` 补一次当前值。
    RefreshGate m_refreshGate;
};

} // namespace jiwei
