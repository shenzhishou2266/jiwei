#include "HomePage.h"

#include "AlarmPage.h"
#include "PomodoroPage.h"
#include "TimerPage.h"
#include "controls/HomeModeControl.h"

#include <QResizeEvent>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace jiwei
{

HomePage::HomePage(const AppContext &context, TimerHandles &handles,
                   SessionRegistry &sessions, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
{
    m_stack = new QStackedWidget(this);
    m_pomodoroPage =
        new PomodoroPage(context, handles, sessions.at(TimerKind::Pomodoro), sessions, m_stack);
    m_timerPage = new TimerPage(context, handles, sessions.at(TimerKind::Timer), sessions, m_stack);
    m_alarmPage = new AlarmPageWidget(context, m_stack);
    m_stack->addWidget(m_pomodoroPage);
    m_stack->addWidget(m_timerPage);
    m_stack->addWidget(m_alarmPage);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_stack);

    // 三点式模式控件是**首页内容**的一部分：不随页面重建、不在页面栈里。
    m_modeControl = new HomeModeControl(this);
    m_modeControl->raise();
    connect(m_modeControl, &HomeModeControl::modeRequested, this, &HomePage::setMode);

    // 页内「切换番茄钟 / 计时器」的旧信号已移除：三点式控件是唯一可见的模式入口
    //（票 01 / 决定 06）；`switchTimerMode()` 只留给探针与 HomeModeTest 驱动纯状态。

    setMode(m_mode.mode());
}

void HomePage::setMode(HomeMode mode)
{
    m_mode.setMode(mode);
    m_stack->setCurrentIndex(static_cast<int>(mode));
    if (m_modeControl != nullptr) {
        m_modeControl->setMode(mode);
        m_modeControl->raise();
    }
}

void HomePage::switchTimerMode()
{
    m_mode.switchTimerMode();
    setMode(m_mode.mode());
}

void HomePage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_modeControl != nullptr) {
        // 内容右上角：与页面 20px 外边距对齐（48×16 在 800×600 下不裁切）。
        m_modeControl->move(width() - m_modeControl->width() - 20, 20);
        m_modeControl->raise();
    }
}

} // namespace jiwei
