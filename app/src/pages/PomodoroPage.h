// 番茄钟页：番茄钟页。进度环 + 会话标签 + 工作/休息切换 + 计时控制。
#pragma once

#include <QWidget>

#include "appcontext.h"
#include "controls/HoverEffects.h"
#include "controls/RefreshGate.h"
#include "session/SessionController.h"

class QLabel;
class QPushButton;
class QTimer;
namespace jiwei
{

// 圆环进度（进度弧线弧线；几何与 200x200 等比缩放画布一致）
class ProgressRing : public QWidget
{
    Q_OBJECT

public:
    explicit ProgressRing(QWidget *parent = nullptr);
    void setProgress(double progress);
    void setRingColor(const QColor &color);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    double m_progress = 0.0;
    QColor m_color;
};

class PomodoroPage : public QWidget
{
    Q_OBJECT

public:
    explicit PomodoroPage(const AppContext &context, TimerHandles &handles,
                          SessionController &session, SessionRegistry &sessions,
                          QWidget *parent = nullptr);
    ~PomodoroPage() override = default;

    /// 调试辅助（--debug-add-child）：复现"在当前目标下添加子目标"的完整流程，
    /// 跳过对话框直接走按钮回调里的同一段逻辑，用于核对页面是否同步显示新子目标。
    void debugAddChildGoal(const QString &title);

    /// 调试（--debug-widget-reset-sync）：走与重置按钮同一条路径（页面主动重置）。
    void debugResetForProbe();

    /// 调试（--debug-clock-gate）：页面此刻显示的 `MM:SS`（核对隐藏页切回来是不是当前值）。
    QString debugTimeText() const;

    /// 计时状态被别处（小组件窗）改动后刷新显示。小组件改的是同一个
    /// 番茄钟服务，其属性变更通知会直接驱动本页刷新——Qt 侧由
    /// WidgetWindow::timerStateChanged 信号接过来，否则本页要等自己下一次 1s tick
    /// 才显示新状态（"小组件重置后主界面晚一拍"就是这个原因）。
    ///
    /// `notify=false` 只用于**每秒推进**：只画读数，不广播 `stateChanged`；小组件已由
    /// `ticked` 收到同一拍，再广播会让它同拍刷两遍。
    void updateDisplay(bool notify = true);

protected:
    /// 隐藏期间只记脏；显示时用 `RefreshGate` 补一次（ADR-0065/0077）。
    void showEvent(QShowEvent *event) override;

private:
    void updateWhiteNoiseButton();
    /// 只刷新目标名标签（`番茄钟页刷新目标名`，
    /// `updateDisplay()` 内部用）。
    void updateGoalName();
    // 图标位图要按当前主题色重渲染（换主题时通过 Theme::onThemeChanged 回调）
    void renderPlayIcon();
    void renderWhiteNoiseIcon();
    void togglePlayPause();
    void stopWithRecord();
    void selectGoal();
    void checkConflictThenPlay();

    const AppContext &m_context;
    TimerHandles &m_handles;
    SessionController &m_session;
    /// 通知出口（`ticked` / `stateChanged` 都从这里发；本页不再自己声明信号）。
    SessionRegistry &m_sessions;
    jiwei_pomodoro_handle *m_pomodoro = nullptr;
    QTimer *m_tickTimer = nullptr;

    QLabel *m_sessionLabel = nullptr;
    QLabel *m_timeLabel = nullptr;
    QLabel *m_goalNameLabel = nullptr; // 当前目标名（黄色大字）
    ProgressRing *m_ring = nullptr;
    HoverShadowButton *m_workButton = nullptr;
    HoverShadowButton *m_breakButton = nullptr;
    HoverShadowButton *m_playButton = nullptr;
    QPushButton *m_goalButton = nullptr;
    HoverShadowButton *m_whiteNoiseButton = nullptr; // 白噪音快捷开关
    bool m_whiteNoiseInitialized = false;
    bool m_whiteNoiseVisible = false;
    bool m_whiteNoisePlaying = false;
    bool m_lastPlayState = false; // 播放/暂停图标当前状态（避免每秒重渲染图标）
    /// 隐藏页的刷新闸门：不可见时只记脏，`showEvent` 补一次当前值。
    RefreshGate m_refreshGate;
};

} // namespace jiwei
