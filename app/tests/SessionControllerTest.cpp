// 控制器只认四个接缝（架构审查 06）。
//
// 这条测试不建 AppContext、不链 QtMultimedia、不写 goals.json：目标、会话、提示音、
// 时钟各是一个假实现。它钉住"控制器从哪儿拿依赖"：
//   * 构造时只读 global-goal，不碰目标数据；
//   * 换目标读标题 / 累计都经 GoalPort；
//   * 添加目标把当前目标当父目标，并经 GoalPort 选中新目标；
//   * 开始/暂停/切目标/清目标都经 ClockSink 通知；
//   * 自然完成经 SoundPort 响、经 SessionSink 落一条会话。
#include <QHash>
#include <QTest>
#include <QVector>
#include <QtTest>

#include <memory>

#include "session/SessionController.h"
#include "session/TimerHandles.h"

using namespace jiwei;

namespace
{
class FakeGoals : public GoalPort
{
public:
    QString title(const QString &goalId) const override
    {
        titlesRead.append(goalId);
        return titles.value(goalId);
    }

    int elapsedSeconds(const QString &goalId) const override
    {
        elapsedRead.append(goalId);
        return elapsed.value(goalId, 0);
    }

    QString addGoal(const QString &parentId, const QString &goalTitle, const QString &, int,
                    QString *error) override
    {
        addParent = parentId;
        addTitle = goalTitle;
        if (error != nullptr) {
            error->clear();
        }
        return addResult;
    }

    mutable QStringList titlesRead;
    mutable QStringList elapsedRead;
    QHash<QString, QString> titles;
    QHash<QString, int> elapsed;
    QString addParent;
    QString addTitle;
    QString addResult;
};

class FakeSessions : public SessionSink
{
public:
    struct Record
    {
        QString goalId;
        int elapsedSeconds = 0;
        int timerType = -1;
        bool isStopRecord = false;
    };

    SessionWriteResult recordSession(const QString &goalId, int elapsedSeconds, int timerType,
                                     bool isStopRecord) override
    {
        records.append(Record{goalId, elapsedSeconds, timerType, isStopRecord});
        return result;
    }

    QVector<Record> records;
    /// 默认成功；写失败用例把它换成 `{false, "…"}`。
    SessionWriteResult result{true, {}};
};

class FakeSound : public SoundPort
{
public:
    void playTimerSound() override { ++plays; }
    int plays = 0;
};

class FakeClock : public ClockSink
{
public:
    void activityChanged() override { ++changes; }
    int changes = 0;
};

std::unique_ptr<TimerHandles> makeHandles(int pomodoroMinutes = 25)
{
    auto handles = std::make_unique<TimerHandles>();
    handles->pomodoro = jiwei_pomodoro_new(pomodoroMinutes, 5, 15, 4);
    handles->timer = jiwei_timer_new(0, 0, 5, 0);
    return handles;
}
} // namespace

class SessionControllerTest : public QObject
{
    Q_OBJECT

private slots:
    void constructorStartsOnGlobalGoalWithoutReadingGoals();
    void goalTitleAndSeedGoThroughTheGoalPort();
    void addGoalUsesCurrentGoalAsParentAndSelectsTheNewOne();
    void actionsTellTheClockThroughThePort();
    void naturalCompletionUsesSoundAndSessionPorts();
    void pausedStopwatchGoalChangeSettlesOldGoalAndStartsNewOne();
    void runningStopwatchGoalChangeSettlesOldGoalAndStartsNewOne();
    void sameStopwatchGoalChangeDoesNotSettle();
    void countdownGoalChangeDoesNotSettle();
    void pomodoroGoalChangeDoesNotSettle();
    // 写入失败可见（ADR-0167）：三条记录路径各提示一次，成功不提示。
    void stopReportsSessionWriteFailureOnce();
    void naturalCompletionReportsSessionWriteFailureOnce();
    void goalChangeSettlementReportsSessionWriteFailureOnce();
    void successfulWriteDoesNotReportSessionWriteFailure();
    // 遗留的两处换目标入口：清空目标与加子目标后的切换都先结算旧目标。
    void clearGoalSettlesRunningStopwatchAndResetsToGlobal();
    void clearGoalSettlesPausedStopwatchAndResetsToGlobal();
    void switchGoalPreservingStateDuringRunningKeepsRunning();
    void switchGoalPreservingStateDuringPauseKeepsPaused();
    void switchGoalPreservingStateWhileIdleOnlySeeds();
    void countdownSwitchGoalPreservingStateDoesNotSettleOrReset();
    void pomodoroSwitchGoalPreservingStateDoesNotSettleOrReset();
};

void SessionControllerTest::constructorStartsOnGlobalGoalWithoutReadingGoals()
{
    FakeGoals goals;
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Pomodoro, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    QCOMPARE(controller.goalId(), QStringLiteral("global-goal"));
    QVERIFY(controller.goalTitle().isEmpty());
    QVERIFY(goals.titlesRead.isEmpty());
    QVERIFY(goals.elapsedRead.isEmpty());
}

void SessionControllerTest::goalTitleAndSeedGoThroughTheGoalPort()
{
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("读一本书"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 1234);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));

    QCOMPARE(controller.goalId(), QStringLiteral("goal-a"));
    QCOMPARE(controller.goalTitle(), QStringLiteral("读一本书"));
    QVERIFY(goals.titlesRead.contains(QStringLiteral("goal-a")));
    QCOMPARE(controller.goalSeedSeconds(), 1234);
    QVERIFY(goals.elapsedRead.contains(QStringLiteral("goal-a")));
}

void SessionControllerTest::addGoalUsesCurrentGoalAsParentAndSelectsTheNewOne()
{
    FakeGoals goals;
    goals.addResult = QStringLiteral("goal-child");
    goals.titles.insert(QStringLiteral("goal-child"), QStringLiteral("子目标"));
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Pomodoro, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-parent"));
    const QString added = controller.addGoalRelativeToCurrent(QStringLiteral("子目标"), QString(), 0);

    QCOMPARE(added, QStringLiteral("goal-child"));
    QCOMPARE(goals.addParent, QStringLiteral("goal-parent"));
    QCOMPARE(goals.addTitle, QStringLiteral("子目标"));
    QCOMPARE(controller.goalId(), QStringLiteral("goal-child"));
    QCOMPARE(controller.goalTitle(), QStringLiteral("子目标"));

    // 全局目标下添加 = 根目标：父目标传空串，具体加根由 GoalPort 决定。
    controller.clearGoal();
    goals.addResult = QStringLiteral("goal-root");
    goals.titles.insert(QStringLiteral("goal-root"), QStringLiteral("根目标"));
    QCOMPARE(controller.addGoalRelativeToCurrent(QStringLiteral("根目标"), QString(), 0),
             QStringLiteral("goal-root"));
    QVERIFY(goals.addParent.isEmpty());
}

void SessionControllerTest::actionsTellTheClockThroughThePort()
{
    FakeGoals goals;
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Pomodoro, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    QCOMPARE(clock.changes, 0);
    QCOMPARE(controller.togglePlayPause(), QString());
    QVERIFY(clock.changes > 0);
    const int afterStart = clock.changes;

    controller.selectGoal(QStringLiteral("goal-a"));
    QVERIFY(clock.changes > afterStart);
    const int afterSelect = clock.changes;

    controller.clearGoal();
    QVERIFY(clock.changes > afterSelect);
}

void SessionControllerTest::naturalCompletionUsesSoundAndSessionPorts()
{
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("专注"));
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    // 1 分钟工作段：手动推 60 秒就自然完成，不必等真实时间。
    auto handles = makeHandles(1);
    SessionController controller(TimerKind::Pomodoro, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    // 1 分钟工作段：第一拍把 minutes 1 → 0 / seconds 59，再走 59 秒，最后一拍完成。
    for (int second = 0; second < 61; ++second) {
        controller.tick();
    }

    QCOMPARE(controller.naturalCompletions(), 1);
    QCOMPARE(sound.plays, 1);
    QCOMPARE(sessions.records.size(), 1);
    if (!sessions.records.isEmpty()) {
        QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
        QCOMPARE(sessions.records.constFirst().elapsedSeconds, 60);
        QCOMPARE(sessions.records.constFirst().timerType, 0); // Focus
        QCOMPARE(sessions.records.constFirst().isStopRecord, false);
    }
}

void SessionControllerTest::pausedStopwatchGoalChangeSettlesOldGoalAndStartsNewOne()
{
    // 秒表暂停中换目标：换之前的那一段归旧目标，换之后只归新目标。
    // 这一条走真实的控制器 + FFI 句柄。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 7200); // 旧目标累计 2 小时
    goals.elapsed.insert(QStringLiteral("goal-b"), 3600); // 新目标累计 1 小时
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a")); // 秒表从旧目标的 2 小时起步
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 90; ++second) {
        controller.tick();
    }
    QCOMPARE(controller.togglePlayPause(), QString()); // 暂停在 2:01:30
    QVERIFY(!controller.isHandleActive());

    controller.selectGoal(QStringLiteral("goal-b"));

    // 先结算旧目标：切换前跑的 90 秒要有一条 A 的记录（秒表记录类型）。
    QCOMPARE(sessions.records.size(), 1);
    if (!sessions.records.isEmpty()) {
        QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
        QCOMPARE(sessions.records.constFirst().elapsedSeconds, 90);
        QCOMPARE(sessions.records.constFirst().timerType, 2); // Stopwatch
        QCOMPARE(sessions.records.constFirst().isStopRecord, true);
    }

    // 显示的是新目标的累计时长（1 小时），不是旧目标的读数，也不再处于会话中。
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 3600);
    QVERIFY(!controller.isHandleActive());

    // 恢复 30 秒后停止：只记新目标的这 30 秒，不是 90 + 30。
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 30; ++second) {
        controller.tick();
    }
    controller.stopAndRecord();
    QCOMPARE(sessions.records.size(), 2);
    if (sessions.records.size() == 2) {
        QCOMPARE(sessions.records.constLast().goalId, QStringLiteral("goal-b"));
        QCOMPARE(sessions.records.constLast().elapsedSeconds, 30);
        QCOMPARE(sessions.records.constLast().timerType, 2); // Stopwatch
        QCOMPARE(sessions.records.constLast().isStopRecord, true);
    }
}

void SessionControllerTest::runningStopwatchGoalChangeSettlesOldGoalAndStartsNewOne()
{
    // 运行中换目标同样先结算旧目标，不能把已经跑掉的时间静默丢掉。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 500);
    goals.elapsed.insert(QStringLiteral("goal-b"), 3600);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 60; ++second) {
        controller.tick();
    }

    controller.selectGoal(QStringLiteral("goal-b"));

    QCOMPARE(sessions.records.size(), 1);
    if (!sessions.records.isEmpty()) {
        QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
        QCOMPARE(sessions.records.constFirst().elapsedSeconds, 60);
        QCOMPARE(sessions.records.constFirst().timerType, 2); // Stopwatch
        QCOMPARE(sessions.records.constFirst().isStopRecord, true);
    }

    // 停在新目标的累计时长上，不是旧目标的读数。
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 3600);
    QVERIFY(!controller.isHandleActive());

    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 20; ++second) {
        controller.tick();
    }
    controller.stopAndRecord();
    QCOMPARE(sessions.records.size(), 2);
    if (sessions.records.size() == 2) {
        QCOMPARE(sessions.records.constLast().goalId, QStringLiteral("goal-b"));
        QCOMPARE(sessions.records.constLast().elapsedSeconds, 20);
    }
}

void SessionControllerTest::sameStopwatchGoalChangeDoesNotSettle()
{
    // 同一目标不算"换目标"：不结算、不产生记录，保持原有语义。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 100);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 30; ++second) {
        controller.tick();
    }

    controller.selectGoal(QStringLiteral("goal-a")); // 运行中点同一目标：仍照旧停表
    QVERIFY(sessions.records.isEmpty());
    QVERIFY(!controller.isHandleActive());

    controller.selectGoal(QStringLiteral("goal-a")); // 暂停中点同一目标：早退
    QVERIFY(sessions.records.isEmpty());
}

void SessionControllerTest::countdownGoalChangeDoesNotSettle()
{
    // 倒计时换目标仍走既有 reset 语义：不产生结算记录。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    jiwei_timer_switch_to_countdown(handles->timer); // 默认 5 分钟倒计时
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 30; ++second) {
        controller.tick();
    }

    controller.selectGoal(QStringLiteral("goal-b"));

    QVERIFY(sessions.records.isEmpty());
    QVERIFY(!controller.isHandleActive());

    // 重置回倒计时默认时长（5 分钟），不是旧目标的秒表读数。
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 5 * 60);
}

void SessionControllerTest::pomodoroGoalChangeDoesNotSettle()
{
    // 番茄钟换目标仍 reset：不产生结算记录。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Pomodoro, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 60; ++second) {
        controller.tick();
    }

    controller.selectGoal(QStringLiteral("goal-b"));

    QVERIFY(sessions.records.isEmpty());
    QVERIFY(!controller.isHandleActive());
}

void SessionControllerTest::stopReportsSessionWriteFailureOnce()
{
    // 手动停止：写失败只回调一次，错误文本原样交给装配处；记录仍然只尝试一次。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 100);
    FakeSessions sessions;
    sessions.result = {false, QStringLiteral("磁盘已满，写不进去")};
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    QStringList failures;
    controller.setSessionWriteFailureHandler(
        [&failures](const QString &error) { failures.append(error); });

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 10; ++second) {
        controller.tick();
    }
    controller.stopAndRecord();

    QCOMPARE(sessions.records.size(), 1);
    QCOMPARE(failures.size(), 1);
    QCOMPARE(failures.constFirst(), QStringLiteral("磁盘已满，写不进去"));
}

void SessionControllerTest::naturalCompletionReportsSessionWriteFailureOnce()
{
    // 自然完成同样走这一条提示通道：响一次、记录一次、失败提示一次。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("专注"));
    FakeSessions sessions;
    sessions.result = {false, QStringLiteral("核心拒绝写入")};
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles(1);
    SessionController controller(TimerKind::Pomodoro, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    QStringList failures;
    controller.setSessionWriteFailureHandler(
        [&failures](const QString &error) { failures.append(error); });

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 61; ++second) {
        controller.tick();
    }

    QCOMPARE(controller.naturalCompletions(), 1);
    QCOMPARE(sessions.records.size(), 1);
    QCOMPARE(failures.size(), 1);
    QCOMPARE(failures.constFirst(), QStringLiteral("核心拒绝写入"));
}

void SessionControllerTest::goalChangeSettlementReportsSessionWriteFailureOnce()
{
    // 换目标结算失败：旧目标那一条没写成，提示一次后仍按新目标继续（记录行为不变）。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 100);
    goals.elapsed.insert(QStringLiteral("goal-b"), 3600);
    FakeSessions sessions;
    sessions.result = {false, QStringLiteral("写入失败")};
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    QStringList failures;
    controller.setSessionWriteFailureHandler(
        [&failures](const QString &error) { failures.append(error); });

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 60; ++second) {
        controller.tick();
    }
    controller.selectGoal(QStringLiteral("goal-b"));

    QCOMPARE(sessions.records.size(), 1);
    QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
    QCOMPARE(failures.size(), 1);
    QCOMPARE(failures.constFirst(), QStringLiteral("写入失败"));
    // 失败不改变控制器的换目标/播种顺序：目标已切到 B，读数按 B 的累计时长起步。
    QCOMPARE(controller.goalId(), QStringLiteral("goal-b"));
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 3600);
}

void SessionControllerTest::successfulWriteDoesNotReportSessionWriteFailure()
{
    // 成功不提示：同一动作（停止）只在该写失败时回调。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("目标"));
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    QStringList failures;
    controller.setSessionWriteFailureHandler(
        [&failures](const QString &error) { failures.append(error); });

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 10; ++second) {
        controller.tick();
    }
    controller.stopAndRecord();

    QCOMPARE(sessions.records.size(), 1);
    QVERIFY(failures.isEmpty());
}

void SessionControllerTest::clearGoalSettlesRunningStopwatchAndResetsToGlobal()
{
    // 秒表运行中清空目标：旧目标这一段先落一条记录，再回到全局目标并把读数复位到 0。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 100);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 90; ++second) {
        controller.tick();
    }
    controller.clearGoal();

    QCOMPARE(sessions.records.size(), 1);
    QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
    QCOMPARE(sessions.records.constFirst().elapsedSeconds, 90);
    QCOMPARE(sessions.records.constFirst().timerType, 2); // Stopwatch
    QCOMPARE(sessions.records.constFirst().isStopRecord, true);

    QCOMPARE(controller.goalId(), QStringLiteral("global-goal"));
    QVERIFY(!controller.isHandleActive());
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 0);
}

void SessionControllerTest::clearGoalSettlesPausedStopwatchAndResetsToGlobal()
{
    // 暂停中清空目标同样结算：take 取的是这一段的实际时长，不是"现在还在跑"。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 100);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 90; ++second) {
        controller.tick();
    }
    QCOMPARE(controller.togglePlayPause(), QString()); // 暂停在 3:10
    QVERIFY(!controller.isHandleActive());

    controller.clearGoal();

    QCOMPARE(sessions.records.size(), 1);
    QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
    QCOMPARE(sessions.records.constFirst().elapsedSeconds, 90);
    QCOMPARE(controller.goalId(), QStringLiteral("global-goal"));
    QVERIFY(!controller.isHandleActive());
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 0);
}

void SessionControllerTest::switchGoalPreservingStateDuringRunningKeepsRunning()
{
    // 运行中切到新子目标：旧目标结算、仍 active，换目标之后的时间只记新目标。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 100);
    goals.elapsed.insert(QStringLiteral("goal-b"), 3600);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 60; ++second) {
        controller.tick();
    }

    controller.switchGoalPreservingTimerState(QStringLiteral("goal-b"));

    QCOMPARE(sessions.records.size(), 1);
    QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
    QCOMPARE(sessions.records.constFirst().elapsedSeconds, 60);
    QCOMPARE(controller.goalId(), QStringLiteral("goal-b"));
    QVERIFY(controller.isHandleActive()); // 保留运行状态

    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 3600);

    for (int second = 0; second < 20; ++second) {
        controller.tick();
    }
    controller.stopAndRecord();
    QCOMPARE(sessions.records.size(), 2);
    QCOMPARE(sessions.records.constLast().goalId, QStringLiteral("goal-b"));
    QCOMPARE(sessions.records.constLast().elapsedSeconds, 20);
}

void SessionControllerTest::switchGoalPreservingStateDuringPauseKeepsPaused()
{
    // 暂停中切目标：旧目标结算、仍暂停；显示新目标的累计时长，恢复后只记新目标。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 7200);
    goals.elapsed.insert(QStringLiteral("goal-b"), 3600);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 90; ++second) {
        controller.tick();
    }
    QCOMPARE(controller.togglePlayPause(), QString()); // 暂停

    controller.switchGoalPreservingTimerState(QStringLiteral("goal-b"));

    QCOMPARE(sessions.records.size(), 1);
    QCOMPARE(sessions.records.constFirst().goalId, QStringLiteral("goal-a"));
    QCOMPARE(sessions.records.constFirst().elapsedSeconds, 90);
    QCOMPARE(controller.goalId(), QStringLiteral("goal-b"));
    QVERIFY(!controller.isHandleActive()); // 保持暂停
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 3600);

    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 30; ++second) {
        controller.tick();
    }
    controller.stopAndRecord();
    QCOMPARE(sessions.records.size(), 2);
    QCOMPARE(sessions.records.constLast().goalId, QStringLiteral("goal-b"));
    QCOMPARE(sessions.records.constLast().elapsedSeconds, 30);
}

void SessionControllerTest::switchGoalPreservingStateWhileIdleOnlySeeds()
{
    // 空闲时切目标：没有会话可结算，只按新目标累计时长 seed。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    goals.elapsed.insert(QStringLiteral("goal-a"), 100);
    goals.elapsed.insert(QStringLiteral("goal-b"), 3600);
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    controller.switchGoalPreservingTimerState(QStringLiteral("goal-b"));

    QVERIFY(sessions.records.isEmpty());
    QCOMPARE(controller.goalId(), QStringLiteral("goal-b"));
    QVERIFY(!controller.isHandleActive());
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 3600);
}

void SessionControllerTest::countdownSwitchGoalPreservingStateDoesNotSettleOrReset()
{
    // 倒计时仍走 setGoalId 的"只换目标、不动计时"：不结算、不 reset，继续跑。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    jiwei_timer_switch_to_countdown(handles->timer);
    SessionController controller(TimerKind::Timer, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 30; ++second) {
        controller.tick();
    }

    controller.switchGoalPreservingTimerState(QStringLiteral("goal-b"));

    QVERIFY(sessions.records.isEmpty());
    QCOMPARE(controller.goalId(), QStringLiteral("goal-b"));
    QVERIFY(controller.isHandleActive()); // 既有语义：不停表
    int days = 0, hours = 0, minutes = 0, seconds = 0;
    QCOMPARE(jiwei_timer_parts(handles->timer, &days, &hours, &minutes, &seconds), 1);
    QCOMPARE(days * 86400 + hours * 3600 + minutes * 60 + seconds, 5 * 60 - 30);
}

void SessionControllerTest::pomodoroSwitchGoalPreservingStateDoesNotSettleOrReset()
{
    // 番茄钟同样只换目标：不结算、不重置，计时状态原样保留。
    FakeGoals goals;
    goals.titles.insert(QStringLiteral("goal-a"), QStringLiteral("旧目标"));
    goals.titles.insert(QStringLiteral("goal-b"), QStringLiteral("新目标"));
    FakeSessions sessions;
    FakeSound sound;
    FakeClock clock;
    auto handles = makeHandles();
    SessionController controller(TimerKind::Pomodoro, *handles,
                                 SessionPorts{goals, sessions, sound, clock});

    controller.setGoalId(QStringLiteral("goal-a"));
    QCOMPARE(controller.togglePlayPause(), QString());
    for (int second = 0; second < 60; ++second) {
        controller.tick();
    }

    controller.switchGoalPreservingTimerState(QStringLiteral("goal-b"));

    QVERIFY(sessions.records.isEmpty());
    QCOMPARE(controller.goalId(), QStringLiteral("goal-b"));
    QVERIFY(controller.isHandleActive());
    QCOMPARE(jiwei_pomodoro_minutes(handles->pomodoro), 24);
    QCOMPARE(jiwei_pomodoro_seconds(handles->pomodoro), 0);
}

QTEST_MAIN(SessionControllerTest)
#include "SessionControllerTest.moc"
