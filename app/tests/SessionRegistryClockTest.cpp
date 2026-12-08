// 计时时钟的启停（架构审查候选 01 / ADR-0077）。
//
// 这条测试只碰注册表与两个控制器，不建窗口、不读数据文件：
//   * 空闲时 100ms 表根本不该起（wakeups/ticks 都不涨）；
//   * `togglePlayPause()` 开始后表起、推进；暂停后表真的停；
//   * `stopAndRecord()` 后同样停。
//
// 端到端那一半（隐藏页补刷、自然完成仍记录、跨窗口同拍）在
// `build/tools/test-clock-gate.py`，这里只钉住"启停判据"本身。
#include <QTest>
#include <QtTest>

#include <memory>

#include "session/SessionRegistry.h"
#include "session/TimerHandles.h"

using namespace jiwei;

namespace
{
/// 四个接缝的假实现：这条测试只关心"时钟该不该走"，不碰目标数据、不写会话、不出声。
/// 这正是 06 的判据——构造一个计时器不再需要 AppContext、AudioService 或 goals.json。
class FakeGoals : public GoalPort
{
public:
    QString title(const QString &) const override { return QString(); }
    int elapsedSeconds(const QString &) const override { return 0; }
    QString addGoal(const QString &, const QString &, const QString &, int, QString *) override
    {
        return QString();
    }
};

class FakeSessions : public SessionSink
{
public:
    SessionWriteResult recordSession(const QString &, int, int, bool) override
    {
        ++records;
        return {true, {}};
    }
    int records = 0;
};

class FakeSound : public SoundPort
{
public:
    void playTimerSound() override { ++plays; }
    int plays = 0;
};
} // namespace

class SessionRegistryClockTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void idleDoesNotWakeTheClock();
    void startingStartsTheClockAndPausingStopsIt();
    void stoppingStopsTheClock();

private:
    // 假实现先声明、注册表最后声明：析构时注册表先走，引用不会悬空。
    FakeGoals m_goals;
    FakeSessions m_sessions;
    FakeSound m_sound;
    std::unique_ptr<TimerHandles> m_handles;
    std::unique_ptr<SessionRegistry> m_registry;
};

void SessionRegistryClockTest::init()
{
    // 这条测试不碰目标数据：控制器的构造函数默认就是 global-goal，不查 goals。
    m_sessions.records = 0;
    m_sound.plays = 0;
    m_handles = std::make_unique<TimerHandles>();
    m_handles->pomodoro = jiwei_pomodoro_new(25, 5, 15, 4);
    m_handles->timer = jiwei_timer_new(0, 0, 5, 0);
    QVERIFY(m_handles->pomodoro != nullptr);
    QVERIFY(m_handles->timer != nullptr);

    m_registry = std::make_unique<SessionRegistry>(*m_handles, m_goals, m_sessions, m_sound);
    // 清空目标：`recordSession` 就不会写盘（这条测试不该产生数据文件）。
    m_registry->at(TimerKind::Pomodoro).setGoalId(QString());
    m_registry->at(TimerKind::Timer).setGoalId(QString());
    m_registry->startClock();
}

void SessionRegistryClockTest::cleanup()
{
    m_registry.reset();
    m_handles.reset();
}

void SessionRegistryClockTest::idleDoesNotWakeTheClock()
{
    QVERIFY(!m_registry->clockRunning());
    const quint64 wakeups = m_registry->clockWakeups();
    const quint64 ticks = m_registry->clockTicks();

    QTest::qWait(350);

    QCOMPARE(m_registry->clockWakeups(), wakeups);
    QCOMPARE(m_registry->clockTicks(), ticks);
    QVERIFY(!m_registry->clockRunning());
}

void SessionRegistryClockTest::startingStartsTheClockAndPausingStopsIt()
{
    SessionController &pomodoro = m_registry->at(TimerKind::Pomodoro);
    QCOMPARE(pomodoro.togglePlayPause(), QString());
    QVERIFY(m_registry->clockRunning());

    const quint64 before = m_registry->clockTicks();
    QTRY_VERIFY_WITH_TIMEOUT(m_registry->clockTicks() > before, 2500);
    QVERIFY(m_registry->clockWakeups() > 0);

    // 暂停：表要真的停，之后再等一秒多也不能再推进。
    QCOMPARE(pomodoro.togglePlayPause(), QString());
    QTRY_VERIFY(!m_registry->clockRunning());
    const quint64 pausedTicks = m_registry->clockTicks();
    QTest::qWait(1300);
    QCOMPARE(m_registry->clockTicks(), pausedTicks);
    QVERIFY(!m_registry->clockRunning());

    // 再次开始：从"现在"重新起表。
    QCOMPARE(pomodoro.togglePlayPause(), QString());
    QVERIFY(m_registry->clockRunning());
}

void SessionRegistryClockTest::stoppingStopsTheClock()
{
    SessionController &timer = m_registry->at(TimerKind::Timer);
    QCOMPARE(timer.togglePlayPause(), QString());
    QVERIFY(m_registry->clockRunning());

    const quint64 before = m_registry->clockTicks();
    QTRY_VERIFY_WITH_TIMEOUT(m_registry->clockTicks() > before, 2500);

    timer.stopAndRecord();
    QTRY_VERIFY(!m_registry->clockRunning());
    const quint64 stoppedTicks = m_registry->clockTicks();
    QTest::qWait(1300);
    QCOMPARE(m_registry->clockTicks(), stoppedTicks);
    QVERIFY(!m_registry->clockRunning());
}

QTEST_MAIN(SessionRegistryClockTest)
#include "SessionRegistryClockTest.moc"
