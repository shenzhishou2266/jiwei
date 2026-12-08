// 会话编排：两种计时器（番茄钟 + 计时器）的注册表与**唯一通知出口**。
//
// 此前这件事分在三个地方：
//   1. `SessionControllers` 结构体里两个控制器**互相持有兄弟指针**（`setSibling`，
//      还为此给 `SessionController` 开了 friend），互斥规则靠"问兄弟"实现；
//   2. `MainWindow` 里 8 条 `connect`：两页各 2 个信号接到小组件、再加 4 条探针。主窗口
//      必须同时认识 `PomodoroPage`、`TimerPage`、`WidgetWindow` 三种类型，加一个视图就要
//      再改一遍它；
//   3. `forKind()` 分发器（全仓只被 `WidgetWindow::session()` 用）。
//
// 现在：注册表自己持有两个控制器、自己裁互斥（口径在 `SessionConflict.h` 的纯函数里）、
// 自己广播。视图只需要 `at()` 取控制器 + 连一次信号；加第三个计时器或第三个视图时，
// 主窗口那一处不再需要改。
#pragma once

#include <QObject>
#include <QTimer>

#include <functional>
#include <memory>

#include "session/SessionConflict.h"
#include "session/SessionController.h"
#include "session/SessionPorts.h"
#include "session/TimerKind.h"

namespace jiwei
{

struct TimerHandles;

class SessionRegistry : public QObject, public ClockSink
{
    Q_OBJECT

public:
    /// 注册表自己就是时钟接缝：两侧控制器任何"该不该走"的变化都回到 `activityChanged()`。
    /// 目标 / 会话 / 声音三个端口由装配处递进来（生产见 `SessionAdapters`，测试用假实现）。
    SessionRegistry(TimerHandles &handles, GoalPort &goals, SessionSink &sessions,
                    SoundPort &sound, QObject *parent = nullptr);
    ~SessionRegistry() override;

    /// **唯一的计时时钟源**：由它自己推进两个计时器，并通过 `ticked` 广播。
    ///
    /// 这里 `计时服务`/`番茄钟服务` 各自持有一个 `计时器`
    /// 推进状态，再经 `属性变更通知` 通知所有订阅者（页面 + 小组件）。
    ///
    /// 此前 Qt 侧没有这个源：**两个页面各自持一个 1s `QTimer` 推自己那个句柄**，
    /// 于是"每秒推进"这件事变成按页面存在（页面不可见就跟着受影响），而且页面既当
    /// 推进源又当显示，两个视图之间天然存在相位差窗口。收进来之后：
    ///   * 推进只有一个源，与任何窗口的可见性/重绘节流无关；
    ///   * 视图（页面/小组件）只订阅 `ticked` 渲染，不再自己计时。
    ///
    /// **这只表按需启停**（ADR-0077）：没有活的计时器时 `stop()`，空闲 0 次唤醒；
    /// 开始/暂停/停止/自然完成/切换模式/重置之后都经 `refreshClock()` 重新判断。
    void startClock();

    /// 按类型取控制器（`TimerKind` 只有两个取值，所以是二分而不是表）。
    SessionController &at(TimerKind kind);
    const SessionController &at(TimerKind kind) const;

    /// 两个控制器都做一遍（删目标清引用、改名刷新标题、探针批量设目标等）。
    /// 存在的意义：调用方不必自己列两遍——加第三个计时器时这里自动覆盖。
    void forEach(const std::function<void(SessionController &)> &body);

    /// 目标被改名后刷新两侧缓存标题（目标页保存字段后调用）。
    void invalidateGoalTitles();

    // ---- 通知：视图只订阅这里 ----
    //
    // `ticked` 每秒一次（"状态推进了"，订阅方与主页同拍渲染）；
    // `stateChanged` 是一次**操作**的结果（重置/播放暂停/停止/切换模式/应用设置）。
    // 两个信号都带 `TimerKind`：订阅方据此只刷新自己关心的那一半。
    void notifyTicked(TimerKind kind);
    void notifyStateChanged(TimerKind kind);

    // ---- 只读探针：时钟到底醒了多少次、推进了几秒 ----
    //
    // `clockWakeups` 是 100ms 表的 `timeout` 次数（含没凑满 1 秒的那些）；
    // `clockTicks` 是真正推进了状态的次数（每次推进 = 一秒）。
    // 空闲验收线是两者都不再增长（ADR-0077）。
    quint64 clockWakeups() const { return m_clockWakeups; }
    quint64 clockTicks() const { return m_clockTicks; }
    bool clockRunning() const;

    /// 按"现在有没有活的计时器"启停时钟。控制器与直接改句柄的视图都调它；
    /// `SessionRegistry` 仍是唯一决定者，视图不自己起表。
    void refreshClock();

    /// `ClockSink`：控制器在开始/暂停/停止/切目标/重置之后叫一声，这里重判时钟。
    void activityChanged() override { refreshClock(); }

signals:
    void ticked(jiwei::TimerKind kind);
    void stateChanged(jiwei::TimerKind kind);

private:
    std::unique_ptr<SessionController> m_pomodoro;
    std::unique_ptr<SessionController> m_timer;
    /// 时钟（见 `startClock`）。100ms 轮询 + 按墙钟差凑满 1 秒才推进：
    /// 定时器即便被系统降频，累计时间也不会漂。只在有活的计时器时 `start()`。
    QTimer *m_clock = nullptr;
    qint64 m_lastTickMs = 0;
    quint64 m_clockWakeups = 0;
    quint64 m_clockTicks = 0;
};

} // namespace jiwei
