// 首页：番茄钟 / 计时器 / 闹钟三模式容器（home 页模式切换）。
#pragma once

#include <QWidget>

#include "appcontext.h"
#include "pages/HomeMode.h"
#include "session/SessionRegistry.h"

class QResizeEvent;
class QStackedWidget;

namespace jiwei
{

class AlarmPageWidget;
class HomeModeControl;
class PomodoroPage;
class TimerPage;

class HomePage : public QWidget
{
    Q_OBJECT

public:
    explicit HomePage(const AppContext &context, TimerHandles &handles,
                      SessionRegistry &sessions, QWidget *parent = nullptr);

    /// 三态切换（对应 06/07 定的 HomeMode）。模式控件常驻右上角，切页不重建它。
    HomeMode mode() const { return m_mode.mode(); }
    void setMode(HomeMode mode);
    /// 计时页内的「切换番茄钟 / 计时器」入口：只在两态之间互换；从闹钟进番茄钟。
    void switchTimerMode();

    /// 两种计时页的引用（MainWindow 用来把它们的 sessionTicked 接到小组件窗：
    /// 小组件与主页同一个事件周期里渲染，不靠自己轮询）。
    PomodoroPage *pomodoroPage() const { return m_pomodoroPage; }
    TimerPage *timerPage() const { return m_timerPage; }
    AlarmPageWidget *alarmPage() const { return m_alarmPage; }

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    const AppContext &m_context;
    QStackedWidget *m_stack = nullptr;
    PomodoroPage *m_pomodoroPage = nullptr;
    TimerPage *m_timerPage = nullptr;
    AlarmPageWidget *m_alarmPage = nullptr;
    HomeModeControl *m_modeControl = nullptr;
    HomeModeState m_mode;
};

} // namespace jiwei
