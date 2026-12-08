#include "session/SessionRegistry.h"

#include <QDateTime>

namespace jiwei
{

SessionRegistry::SessionRegistry(TimerHandles &handles, GoalPort &goals, SessionSink &sessions,
                                 SoundPort &sound, QObject *parent)
    : QObject(parent)
    // 注册表自己当 ClockSink：两侧控制器的动作回到 `activityChanged()` → `refreshClock()`。
    , m_pomodoro(std::make_unique<SessionController>(
          TimerKind::Pomodoro, handles, SessionPorts{goals, sessions, sound, *this}))
    , m_timer(std::make_unique<SessionController>(
          TimerKind::Timer, handles, SessionPorts{goals, sessions, sound, *this}))
{
    // 互设对侧：互斥判定（`sessionConflictMessage`）要知道"另一边在不在跑、跑的是哪个目标"。
    // 指针只用来读状态，两个对象不互相拥有（都挂在注册表下）。
    m_pomodoro->setOther(m_timer.get());
    m_timer->setOther(m_pomodoro.get());
}

SessionRegistry::~SessionRegistry() = default;

SessionController &SessionRegistry::at(TimerKind kind)
{
    return kind == TimerKind::Pomodoro ? *m_pomodoro : *m_timer;
}

const SessionController &SessionRegistry::at(TimerKind kind) const
{
    return kind == TimerKind::Pomodoro ? *m_pomodoro : *m_timer;
}

void SessionRegistry::forEach(const std::function<void(SessionController &)> &body)
{
    body(*m_pomodoro);
    body(*m_timer);
}

void SessionRegistry::invalidateGoalTitles()
{
    m_pomodoro->refreshTitle();
    m_timer->refreshTitle();
}

void SessionRegistry::startClock()
{
    if (m_clock != nullptr) {
        return; // 幂等：重复调用不叠定时器
    }
    m_clock = new QTimer(this);
    m_clock->setInterval(100);
    m_lastTickMs = QDateTime::currentMSecsSinceEpoch();
    connect(m_clock, &QTimer::timeout, this, [this]() {
        ++m_clockWakeups;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 delta = now - m_lastTickMs;
        if (delta < 1000) {
            return;
        }
        // **按墙钟差推进，不按"定时器响了几次"**：即便系统把 100ms 定时器降到 1s 精度，
        // 累计时间也不会漂（只在落后 >=1s 时推进一次，与之前"每秒 tick 一次"等价）。
        m_lastTickMs = now;
        ++m_clockTicks;
        // 先推进状态，再广播——顺序不能反：订阅者收到 ticked 时读到的是**推进后**的值。
        m_pomodoro->tick();
        m_timer->tick();
        emit ticked(TimerKind::Pomodoro);
        emit ticked(TimerKind::Timer);
        // 自然完成发生在上面这一拍里（`tick()` 把 is_active 打回 false）；
        // 推进完之后再判断一次，最后一个完成事件不会被"提前关表"截断。
        refreshClock();
    });
    // 启动时可能已经有计时器在跑（探针/恢复路径），所以先判断一次再决定起不起表。
    refreshClock();
}

bool SessionRegistry::clockRunning() const
{
    return m_clock != nullptr && m_clock->isActive();
}

void SessionRegistry::refreshClock()
{
    if (m_clock == nullptr) {
        return; // `startClock()` 还没被调用：没有表可起停
    }
    const bool anyActive = m_pomodoro->isHandleActive() || m_timer->isHandleActive();
    if (anyActive) {
        if (!m_clock->isActive()) {
            // 暂停过再开始：从"现在"重新凑 1 秒，不补暂停期间的时间。
            m_lastTickMs = QDateTime::currentMSecsSinceEpoch();
            m_clock->start();
        }
        return;
    }
    // 没有活的计时器：真的停表，空闲时 0 次唤醒。
    if (m_clock->isActive()) {
        m_clock->stop();
    }
    m_lastTickMs = QDateTime::currentMSecsSinceEpoch();
}

void SessionRegistry::notifyTicked(TimerKind kind)
{
    emit ticked(kind);
}

void SessionRegistry::notifyStateChanged(TimerKind kind)
{
    // 兜底：任何显示层动作（含页面里直接调句柄的切换/重置）都会经过这里；
    // 即使某个入口忘了显式 refreshClock，也不会出现"表停了但计时器在跑"。
    refreshClock();
    emit stateChanged(kind);
}

} // namespace jiwei
