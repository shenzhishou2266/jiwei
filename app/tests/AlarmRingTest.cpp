// 响铃控制器（06）：假时钟 + 假音频 + 假仓库 / 调度器端口。
//
// 钉住：进入 / 手动关 / 10 秒超时 / 合并不延时 / 跨分钟逐条 LastFired /
// 下一拍不重发 / 复核全失败不写任何标记 / 三条停响路径 / 总开关。
#include "alarms/AlarmRingController.h"
#include "audio/AudioPriority.h"
#include "AlarmTestFixtures.h"

#include <QDate>
#include <QDateTime>
#include <QTest>
#include <QTimeZone>
#include <QVector>
#include <QtTest>

using namespace jiwei;
using namespace jiwei::alarmtest;

namespace
{
AlarmPage pageOf(const QString &id, const QString &name, const QVector<Alarm> &alarms,
                 bool enabled = true)
{
    return page(id, name, alarms, enabled);
}

QVector<AlarmOccurrence> group(const QVector<AlarmOccurrence> &occurrences)
{
    return occurrences;
}

struct RingHarness
{
    explicit RingHarness(AlarmsSnapshot initial, QDateTime initialNow)
        : snapshot(std::move(initial)), now(std::move(initialNow)),
          controller([this]() { return snapshot; },
                     [this](const QVector<AlarmRingItem> &items, QString *error) {
                         if (markFails) {
                             if (error != nullptr) {
                                 *error = markError;
                             }
                             return false;
                         }
                         marked.append(items);
                         return true;
                     },
                     [this]() { return now; })
    {
        controller.setSoundEnabledSource([this]() { return soundEnabled; });
        controller.setSoundPort([this](const QString &sound) { plays.append(sound); },
                                [this]() { ++stops; });
        controller.setTimerArm([this](int milliseconds, std::function<void()> onTimeout) {
            ++timerArms;
            timerMs = milliseconds;
            timeout = std::move(onTimeout);
        });
        controller.setResolve([this](const QVector<AlarmOccurrence> &resolvedGroup, bool fired) {
            resolvedGroups.append(resolvedGroup);
            resolvedFired.append(fired);
        });
        QObject::connect(&controller, &AlarmRingController::ringingChanged,
                         [this](const AlarmRing &state) { states.append(state); });
        QObject::connect(&controller, &AlarmRingController::markFailed,
                         [this](const QString &error) { markErrors.append(error); });
    }

    AlarmsSnapshot snapshot;
    QDateTime now;
    bool soundEnabled = true;
    bool markFails = false;
    QString markError;
    QVector<AlarmRingItem> marked;
    QStringList plays;
    int stops = 0;
    int timerArms = 0;
    int timerMs = 0;
    std::function<void()> timeout;
    QVector<QVector<AlarmOccurrence>> resolvedGroups;
    QVector<bool> resolvedFired;
    QVector<AlarmRing> states;
    QStringList markErrors;
    AlarmRingController controller;
};
} // namespace

class AlarmRingTest : public QObject
{
    Q_OBJECT

private slots:
    void enterRingsMarksAndStartsTenSecondTimer();
    void manualCloseStopsImmediatelyAndStaleTimeoutDoesNothing();
    void timeoutReturnsToIdle();
    void mergeSamePageKeepsDeadlineAndMarksOnlyNewItems();
    void crossMinuteGroupMarksEachOwnDueDateAndTime();
    void nextDueTickWhileRingingDoesNotReemit();
    void allRecheckFailuresWriteNothingAndResolveFalse();
    void pageSwitchPageOffDeleteAndDisableStopRinging();
    void deletePageStopsAndDoesNotResume();
    void renameAndEditsDoNotInterruptThisRound();
    void ringStateIndependentOfVisibilityAndMode();
    void soundOffStillRingsAndReturnsToSoundOnWithoutResuming();
    void audioPriorityDropsOnlyAutomaticSlots();
    void audioLevelsApplyToBothOutputsLive();
    void markFailureDoesNotStopRinging();
    void markFailureIsSignalledOncePerRound();
    void ringProgressUsesTheInjectedClock();
    void dataPathSwitchStopsRingWithoutResuming();
    void quitStopsSoundWithoutWritingOrWaiting();
};

void AlarmRingTest::enterRingsMarksAndStartsTenSecondTimer()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"), QStringLiteral("音效二"))}),
                        at(2, 7, 0, 0));
    const AlarmOccurrence due = occurrence(QStringLiteral("a1"), 2, 7, 0);
    harness.controller.onDue(group({due}));

    QVERIFY(harness.controller.isRinging());
    const AlarmRing state = harness.controller.state();
    QCOMPARE(state.pageId, QStringLiteral("page-1"));
    QCOMPARE(state.pageName, QStringLiteral("日常"));
    QCOMPARE(state.items.size(), 1);
    QCOMPARE(state.items.first().alarmId, QStringLiteral("a1"));
    QCOMPARE(state.items.first().label, QStringLiteral("起床"));
    QCOMPARE(state.startedAt, at(2, 7, 0, 0));
    QCOMPARE(state.deadline, at(2, 7, 0, 0).addSecs(10));
    QCOMPARE(state.soundName, QStringLiteral("音效二"));
    QVERIFY(state.soundEnabled);

    QCOMPARE(harness.marked.size(), 1);
    QCOMPARE(harness.marked.first().alarmId, QStringLiteral("a1"));
    QCOMPARE(harness.marked.first().dueDate, QDate(2026, 11, 2));
    QCOMPARE(harness.marked.first().dueTime, QTime(7, 0));
    QCOMPARE(harness.plays, QStringList({QStringLiteral("音效二")}));
    QCOMPARE(harness.timerArms, 1);
    QCOMPARE(harness.timerMs, 10000);
    QCOMPARE(harness.resolvedGroups.size(), 1);
    QCOMPARE(harness.resolvedFired.first(), true);
    QCOMPARE(harness.states.size(), 1);
    QVERIFY(harness.states.first().isRinging());
}

void AlarmRingTest::manualCloseStopsImmediatelyAndStaleTimeoutDoesNothing()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    QVERIFY(harness.controller.isRinging());

    harness.controller.closeRing();
    QVERIFY(!harness.controller.isRinging());
    QCOMPARE(harness.stops, 1);
    QCOMPARE(harness.states.size(), 2);
    QVERIFY(!harness.states.last().isRinging());

    // 已排上的单发超时不能把下一轮或空态改掉。
    if (harness.timeout) {
        harness.timeout();
    }
    QVERIFY(!harness.controller.isRinging());
    QCOMPARE(harness.states.size(), 2);
    QCOMPARE(harness.stops, 1);
}

void AlarmRingTest::timeoutReturnsToIdle()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    QVERIFY(harness.controller.isRinging());

    harness.now = at(2, 7, 0, 10);
    QVERIFY(harness.timeout);
    harness.timeout();

    QVERIFY(!harness.controller.isRinging());
    QCOMPARE(harness.controller.state().pageId, QString());
    QCOMPARE(harness.stops, 1);
    QCOMPARE(harness.states.size(), 2);
    QVERIFY(!harness.states.last().isRinging());
}

void AlarmRingTest::mergeSamePageKeepsDeadlineAndMarksOnlyNewItems()
{
    RingHarness harness(
        snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"), QStringLiteral("起床")),
                    alarm(QStringLiteral("a2"), QStringLiteral("07:01"), QStringLiteral("开会"),
                          QStringLiteral("音效二"))}),
        at(2, 7, 0, 0));
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    const QDateTime deadline = harness.controller.state().deadline;

    harness.now = at(2, 7, 0, 2);
    harness.controller.onDue(group({occurrence(QStringLiteral("a2"), 2, 7, 1)}));

    const AlarmRing state = harness.controller.state();
    QCOMPARE(state.items.size(), 2);
    QCOMPARE(state.deadline, deadline);
    QCOMPARE(state.startedAt, at(2, 7, 0, 0));
    QCOMPARE(state.soundName, QStringLiteral("音效一"));
    QCOMPARE(harness.timerArms, 1);
    QCOMPARE(harness.plays.size(), 1);
    QCOMPARE(harness.marked.size(), 2);
    QCOMPARE(harness.marked.last().alarmId, QStringLiteral("a2"));
    const QVector<bool> twoFired{true, true};
    QCOMPARE(harness.resolvedFired, twoFired);
    QCOMPARE(state.items.last().dueTime, QTime(7, 1));
}

void AlarmRingTest::crossMinuteGroupMarksEachOwnDueDateAndTime()
{
    RingHarness harness(
        snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("06:59"), QStringLiteral("起床")),
                    alarm(QStringLiteral("a2"), QStringLiteral("07:00"), QStringLiteral("开会"))}),
        at(2, 7, 0, 0));
    harness.controller.onDue(group({occurrence(QStringLiteral("a2"), 2, 7, 0),
                                    occurrence(QStringLiteral("a1"), 1, 6, 59)}));

    QCOMPARE(harness.marked.size(), 2);
    QCOMPARE(harness.marked.at(0).alarmId, QStringLiteral("a1"));
    QCOMPARE(harness.marked.at(0).dueDate, QDate(2026, 11, 1));
    QCOMPARE(harness.marked.at(0).dueTime, QTime(6, 59));
    QCOMPARE(harness.marked.at(1).alarmId, QStringLiteral("a2"));
    QCOMPARE(harness.marked.at(1).dueDate, QDate(2026, 11, 2));
    QCOMPARE(harness.marked.at(1).dueTime, QTime(7, 0));
    QCOMPARE(harness.controller.state().items.first().dueTime, QTime(6, 59));
}

void AlarmRingTest::nextDueTickWhileRingingDoesNotReemit()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    const QVector<AlarmOccurrence> due = group({occurrence(QStringLiteral("a1"), 2, 7, 0)});
    harness.controller.onDue(due);
    QCOMPARE(harness.controller.state().items.size(), 1);

    harness.controller.onDue(due); // 同一组再发一拍：已在卡片里，不新增、不再发状态
    QCOMPARE(harness.controller.state().items.size(), 1);
    QCOMPARE(harness.marked.size(), 1);
    QCOMPARE(harness.plays.size(), 1);
    QCOMPARE(harness.states.size(), 1);
    const QVector<bool> twoFired{true, true};
    QCOMPARE(harness.resolvedFired, twoFired);
}

void AlarmRingTest::allRecheckFailuresWriteNothingAndResolveFalse()
{
    const AlarmOccurrence due = occurrence(QStringLiteral("a1"), 2, 7, 0);

    {
        // 选中页已经切走。
        RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                             QStringLiteral("起床"))}),
                            at(2, 7, 0, 0));
        harness.snapshot.selectedPageId = QStringLiteral("page-2");
        harness.controller.onDue(group({due}));
        QVERIFY(!harness.controller.isRinging());
        QVERIFY(harness.marked.isEmpty());
        QVERIFY(harness.plays.isEmpty());
        QCOMPARE(harness.resolvedFired, QVector<bool>({false}));
    }
    {
        // 页总开关关。
        RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                             QStringLiteral("起床"))},
                                       /*pageEnabled=*/false),
                            at(2, 7, 0, 0));
        harness.controller.onDue(group({due}));
        QVERIFY(!harness.controller.isRinging());
        QVERIFY(harness.marked.isEmpty());
        QCOMPARE(harness.resolvedFired, QVector<bool>({false}));
    }
    {
        // 单条被关 / 时间无效。
        RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                             QStringLiteral("起床"), QStringLiteral("音效一"),
                                             /*enabled=*/false)}),
                            at(2, 7, 0, 0));
        harness.controller.onDue(group({due}));
        QVERIFY(!harness.controller.isRinging());
        QVERIFY(harness.marked.isEmpty());
        QCOMPARE(harness.resolvedFired, QVector<bool>({false}));
    }
    {
        // 闹钟已经不存在。
        RingHarness harness(snapshotOf({}), at(2, 7, 0, 0));
        harness.controller.onDue(group({due}));
        QVERIFY(!harness.controller.isRinging());
        QVERIFY(harness.marked.isEmpty());
        QCOMPARE(harness.resolvedFired, QVector<bool>({false}));
    }
}

void AlarmRingTest::pageSwitchPageOffDeleteAndDisableStopRinging()
{
    const auto makeHarness = []() {
        return new RingHarness(
            snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                              QStringLiteral("起床")),
                        alarm(QStringLiteral("a2"), QStringLiteral("07:01"),
                              QStringLiteral("开会"))}),
            at(2, 7, 0, 0));
    };

    {
        RingHarness *harness = makeHarness();
        harness->controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
        harness->snapshot.selectedPageId = QStringLiteral("page-2");
        harness->controller.refresh();
        QVERIFY(!harness->controller.isRinging());
        QCOMPARE(harness->stops, 1);
        delete harness;
    }
    {
        RingHarness *harness = makeHarness();
        harness->controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
        harness->snapshot.pages[0].enabled = false;
        harness->controller.refresh();
        QVERIFY(!harness->controller.isRinging());
        delete harness;
    }
    {
        RingHarness *harness = makeHarness();
        harness->controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
        harness->snapshot.pages[0].alarms.removeFirst();
        harness->controller.refresh();
        QVERIFY(!harness->controller.isRinging());
        delete harness;
    }
    {
        RingHarness *harness = makeHarness();
        harness->controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0),
                                         occurrence(QStringLiteral("a2"), 2, 7, 1)}));
        harness->snapshot.pages[0].alarms[1].enabled = false;
        harness->controller.refresh();
        QVERIFY2(harness->controller.isRinging(), "删掉一条不空组时继续响");
        QCOMPARE(harness->controller.state().items.size(), 1);
        harness->snapshot.pages[0].alarms[0].enabled = false;
        harness->controller.refresh();
        QVERIFY(!harness->controller.isRinging());

        // 切回 / 重新打开也不再续响。
        harness->snapshot.selectedPageId = QStringLiteral("page-1");
        harness->snapshot.pages[0].enabled = true;
        harness->controller.refresh();
        QVERIFY(!harness->controller.isRinging());
        delete harness;
    }
}

void AlarmRingTest::deletePageStopsAndDoesNotResume()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    harness.snapshot.pages.append(pageOf(QStringLiteral("page-2"), QStringLiteral("休闲"), {}));
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    QVERIFY(harness.controller.isRinging());

    const AlarmPage ringingPage = harness.snapshot.pages.first();
    harness.snapshot.pages.removeFirst();
    harness.snapshot.selectedPageId = QStringLiteral("page-2"); // 核心删选中页后选相邻页
    harness.controller.refresh();

    QVERIFY2(!harness.controller.isRinging(), "响铃页被删立即停");
    QCOMPARE(harness.stops, 1);
    QCOMPARE(harness.marked.size(), 1); // 已响保持：LastFired 早已写过

    // 切回同一 id 的页（重建）也不续响。
    harness.snapshot.pages.prepend(ringingPage);
    harness.snapshot.selectedPageId = QStringLiteral("page-1");
    harness.controller.refresh();
    QVERIFY(!harness.controller.isRinging());
    QCOMPARE(harness.plays.size(), 1);
    QCOMPARE(harness.timerArms, 1);
}

void AlarmRingTest::renameAndEditsDoNotInterruptThisRound()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"), QStringLiteral("音效一"))}),
                        at(2, 7, 0, 0));
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    const QDateTime deadline = harness.controller.state().deadline;
    const QString startedSound = harness.controller.state().soundName;

    // 页改名 + 改文本 + 换提示音：卡片跟随，声音 / deadline / 播放次数都不动。
    harness.snapshot.pages[0].name = QStringLiteral("日常（改）");
    harness.snapshot.pages[0].alarms[0].label = QStringLiteral("起床（改）");
    harness.snapshot.pages[0].alarms[0].sound = QStringLiteral("音效三");
    harness.controller.refresh();

    QVERIFY2(harness.controller.isRinging(), "改文本 / 换音不打断这一轮");
    QCOMPARE(harness.controller.state().pageName, QStringLiteral("日常（改）"));
    QCOMPARE(harness.controller.state().items.first().label, QStringLiteral("起床（改）"));
    QCOMPARE(harness.controller.state().soundName, startedSound);
    QCOMPARE(harness.controller.state().deadline, deadline);
    QCOMPARE(harness.plays.size(), 1);

    // 改时间（仍合法）：这一轮已响过，卡片仍按原应响时分；新时刻不影响本轮。
    harness.snapshot.pages[0].alarms[0].time = QStringLiteral("08:00");
    harness.controller.refresh();
    QVERIFY(harness.controller.isRinging());
    QCOMPARE(harness.controller.state().items.first().dueTime, QTime(7, 0));
    QCOMPARE(harness.controller.state().deadline, deadline);
    QCOMPARE(harness.plays.size(), 1);
    QCOMPARE(harness.stops, 0);
}

void AlarmRingTest::ringStateIndependentOfVisibilityAndMode()
{
    // 控制器没有"页面可见 / 当前模式 / 最小化"这类输入：响铃与 10 秒只由控制器状态
    // 和仓库变化决定。这里模拟"切到番茄钟 / 托盘"（对控制器什么都不调）后再回来。
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    const QDateTime deadline = harness.controller.state().deadline;

    harness.now = at(2, 7, 0, 5);
    harness.controller.refresh(); // 无关的仓库变化（例如别的页改名）
    QVERIFY2(harness.controller.isRinging(), "不在闹钟页 / 切模式 / 最小化都不该停");
    QCOMPARE(harness.controller.state().deadline, deadline);
    QCOMPARE(harness.now.msecsTo(harness.controller.state().deadline), qint64(5000));

    // 10 秒到点才收（窗口不可见也照常走控制器这一颗表）。
    harness.now = at(2, 7, 0, 10);
    QVERIFY(harness.timeout);
    harness.timeout();
    QVERIFY(!harness.controller.isRinging());
    QCOMPARE(harness.stops, 1);
}

void AlarmRingTest::soundOffStillRingsAndReturnsToSoundOnWithoutResuming()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    harness.soundEnabled = false;
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));

    QVERIFY2(harness.controller.isRinging(), "总开关关也算已响");
    QVERIFY(!harness.controller.state().soundEnabled);
    QVERIFY(harness.plays.isEmpty());
    QCOMPARE(harness.marked.size(), 1);
    QCOMPARE(harness.resolvedFired, QVector<bool>({true}));

    // 响铃中再打开：不续响。
    harness.soundEnabled = true;
    harness.controller.reapplySoundSetting();
    QVERIFY(harness.controller.state().soundEnabled);
    QVERIFY(harness.plays.isEmpty());

    // 另一轮：开着响 → 关掉立即停声、卡片与 10 秒继续；再打开也不续响。
    harness.controller.closeRing();
    harness.soundEnabled = true;
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    QCOMPARE(harness.plays.size(), 1);
    const QDateTime deadline = harness.controller.state().deadline;
    const int stopsBefore = harness.stops;
    harness.soundEnabled = false;
    harness.controller.reapplySoundSetting();
    QVERIFY(harness.controller.isRinging());
    QVERIFY(!harness.controller.state().soundEnabled);
    QCOMPARE(harness.controller.state().deadline, deadline); // 卡片与 10 秒继续
    QCOMPARE(harness.stops, stopsBefore + 1);
    QCOMPARE(harness.plays.size(), 1);

    harness.soundEnabled = true;
    harness.controller.reapplySoundSetting();
    QCOMPARE(harness.plays.size(), 1);
    QVERIFY(harness.controller.isRinging());
}

void AlarmRingTest::audioPriorityDropsOnlyAutomaticSlots()
{
    // 自动提示音（计时槽 / 目标状态槽）在响铃期间直接丢弃，不排队、不延后。
    QVERIFY(soundRequestAllowed(SoundRequest::Automatic, false));
    QVERIFY(!soundRequestAllowed(SoundRequest::Automatic, true));

    // 试听 / 白噪音 / 闹钟自己都不受压；本轮不做 ducking / 混音。
    QVERIFY(soundRequestAllowed(SoundRequest::Preview, true));
    QVERIFY(soundRequestAllowed(SoundRequest::Noise, true));
    QVERIFY(soundRequestAllowed(SoundRequest::Alarm, true));
}

void AlarmRingTest::audioLevelsApplyToBothOutputsLive()
{
    AudioLevels levels;
    levels.setVolume(37);
    QCOMPARE(levels.volume, 37);
    QVERIFY(levels.live);

    levels.setVolume(150); // 上限夹到 100
    QCOMPARE(levels.volume, 100);

    levels.setVolume(-5); // 下限夹到 0
    QCOMPARE(levels.volume, 0);
}

void AlarmRingTest::markFailureDoesNotStopRinging()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    harness.markFails = true;
    harness.markError = QStringLiteral("磁盘满");
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));

    QVERIFY2(harness.controller.isRinging(), "写 LastFired 失败不阻止响铃");
    QCOMPARE(harness.controller.lastMarkError(), QStringLiteral("磁盘满"));
    QCOMPARE(harness.markErrors, QStringList({QStringLiteral("磁盘满")}));
    QCOMPARE(harness.plays.size(), 1);
    QCOMPARE(harness.resolvedFired, QVector<bool>({true}));
    QCOMPARE(harness.controller.state().deadline,
             harness.controller.state().startedAt.addSecs(10));
}

void AlarmRingTest::markFailureIsSignalledOncePerRound()
{
    // 一轮响铃里第一次写失败报一次；同一轮再并入失败不重复弹。
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床")),
                                    alarm(QStringLiteral("a2"), QStringLiteral("07:01"),
                                          QStringLiteral("开会"))}),
                        at(2, 7, 0, 0));
    harness.markFails = true;
    harness.markError = QStringLiteral("磁盘满");
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    QCOMPARE(harness.markErrors.size(), 1);

    harness.now = at(2, 7, 0, 2);
    harness.controller.onDue(group({occurrence(QStringLiteral("a2"), 2, 7, 1)}));
    QCOMPARE(harness.markErrors.size(), 1, "同一轮只提示一次");
    QVERIFY(harness.controller.isRinging());
}

void AlarmRingTest::ringProgressUsesTheInjectedClock()
{
    // 进度是 `now` 的函数：同一个 state、换假时钟就换千分比；
    // 页面注入控制器时钟后，探针的假时钟不会与 10 秒状态脱节。
    AlarmRing ring;
    ring.pageId = QStringLiteral("page-1");
    ring.items = {AlarmRingItem{QStringLiteral("a1"), QStringLiteral("起床"),
                                QDate(2026, 11, 2), QTime(7, 0)}};
    ring.startedAt = at(2, 7, 0, 0);
    ring.deadline = ring.startedAt.addSecs(10);

    QCOMPARE(ringProgressPermille(ring, at(2, 7, 0, 0)), 1000);
    QCOMPARE(ringProgressPermille(ring, at(2, 7, 0, 5)), 500);
    QCOMPARE(ringProgressPermille(ring, at(2, 7, 0, 10)), 0);
    QCOMPARE(ringProgressPermille(ring, at(2, 7, 0, 12)), 0);

    // 控制器把同一个时钟暴露给页面（不再让页面自取 currentDateTime）。
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"))}),
                        at(2, 7, 0, 0));
    QCOMPARE(harness.controller.now(), at(2, 7, 0, 0));
}

void AlarmRingTest::dataPathSwitchStopsRingWithoutResuming()
{
    RingHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                         QStringLiteral("起床"), QStringLiteral("音效二"))}),
                        at(2, 7, 0, 0));
    harness.controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
    QVERIFY(harness.controller.isRinging());
    QCOMPARE(harness.plays.size(), 1);
    const int stopsBefore = harness.stops;

    // `AppContext::applyDataPath` 在换 alarmsPath 前调的那一脚。
    harness.controller.stop();

    QVERIFY(!harness.controller.isRinging());
    QCOMPARE(harness.stops, stopsBefore + 1);
    QVERIFY(!harness.states.last().isRinging());

    // 新目录重载 / 刷新不会把旧目录那一轮重新点着。
    harness.snapshot = snapshotOf({alarm(QStringLiteral("a2"), QStringLiteral("08:00"),
                                         QStringLiteral("新目录"))});
    harness.controller.refresh();
    QVERIFY(!harness.controller.isRinging());
    if (harness.timeout) {
        harness.timeout(); // 旧 10 秒表已失效
    }
    QVERIFY(!harness.controller.isRinging());
    QCOMPARE(harness.plays.size(), 1);
}

void AlarmRingTest::quitStopsSoundWithoutWritingOrWaiting()
{
    int stops = 0;
    int plays = 0;
    int marks = 0;
    const AlarmsSnapshot snapshot = snapshotOf({alarm(QStringLiteral("a1"),
                                                       QStringLiteral("07:00"),
                                                       QStringLiteral("起床"))});
    {
        AlarmRingController controller(
            [&snapshot]() { return snapshot; },
            [&marks](const QVector<AlarmRingItem> &items, QString *) {
                marks += items.size();
                return true;
            },
            [now = at(2, 7, 0, 0)]() { return now; });
        controller.setSoundPort([&plays](const QString &) { ++plays; },
                                [&stops]() { ++stops; });
        controller.setTimerArm([](int, std::function<void()>) {});
        controller.onDue(group({occurrence(QStringLiteral("a1"), 2, 7, 0)}));
        QVERIFY(controller.isRinging());
        QCOMPARE(plays, 1);
        QCOMPARE(marks, 1);
    }

    // 退出 / 析构只停声：不多写 LastFired、不等待（析构同步返回）。
    QCOMPARE(stops, 1);
    QCOMPARE(plays, 1);
    QCOMPARE(marks, 1);
}

QTEST_MAIN(AlarmRingTest)
#include "AlarmRingTest.moc"
