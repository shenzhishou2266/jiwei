// 调度器（05）：假时钟 + 假快照，不真等 60 秒、不碰音频 / UI / 文件。
//
// 钉住：
//   * 活跃 = 选中页 + 页总开关 + 至少一条启用且时间合法；不活跃两只表都停、0 唤醒；
//   * 活跃时 60s 粗表一直走，只有 due ± 2 分钟内才走 1s 细表；
//   * 同一组在 resolve 前不重发；签名变化清 pending；
//   * catchUpFrom：启动 / 休眠 now-120s，切页 / 页开关 / 单条启用 / 改时间 now；
//   * 时钟回拨 now；resumeGap 细表 5s、粗表 90s。
#include "alarms/AlarmScheduler.h"
#include "AlarmTestFixtures.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QStringList>
#include <QTest>
#include <QTimeZone>
#include <QVector>
#include <QtTest>

using namespace jiwei;
using namespace jiwei::alarmtest;

/// 调度器测试的页名：fixture 的 page() 只带 id / 名称 / 开关。
AlarmPage schedulerPage(const QString &id, const QVector<Alarm> &alarms, bool enabled = true)
{
    return page(id, id == QStringLiteral("page-1") ? QStringLiteral("日常")
                                                    : QStringLiteral("休闲"),
                alarms, enabled);
}

/// 假时钟 + 可变快照 + 捕获 due。
class SchedulerHarness
{
public:
    explicit SchedulerHarness(AlarmsSnapshot initial = snapshotOf({}), QDateTime initialNow = at(2, 6, 0))
        : snapshot(std::move(initial)), now(std::move(initialNow)),
          scheduler([this]() { return snapshot; }, [this]() { return now; })
    {
        QObject::connect(&scheduler, &AlarmScheduler::due, [this](const QVector<AlarmOccurrence> &group) {
            groups.append(group);
        });
    }

    AlarmsSnapshot snapshot;
    QDateTime now;
    AlarmScheduler scheduler;
    QVector<QVector<AlarmOccurrence>> groups;
};

class AlarmSchedulerTest : public QObject
{
    Q_OBJECT

private slots:
    void inactiveSnapshotHasNoTimersOrWakeups();
    void activeAlarmRunsCoarseAlwaysAndFineOnlyNearDue();
    void dueIsPendingUntilResolved();
    void timeChangeClearsPendingAndFiresAgain();
    void labelChangeKeepsCutoffButPageSwitchDoesNotCatchUp();
    void masterAndSingleSwitchesDoNotCatchUp();
    void startupAndResumeCatchUp();
    void startupBeyondGraceSkips();
    void restartWithinGraceUsesPersistedLastFired();
    void crossMidnightRestartUsesPersistedDueDate();
    void normalTicksDoNotChangeCutoff();
    void oneHourSleepCatchesWithinGraceAndSkipsBeyond();
    void fineResumeGapIsFiveSeconds();
    void rollbackMovesCutoffToNow();
    void inactiveTransitionStopsBothTimers();
};

void AlarmSchedulerTest::inactiveSnapshotHasNoTimersOrWakeups()
{
    QVector<AlarmsSnapshot> inactive;
    inactive << snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))},
                           /*pageEnabled=*/false)
             << snapshotOf({alarmSwitched(QStringLiteral("a1"), QStringLiteral("07:00"),
                                          /*enabled=*/false)})
             << snapshotOf({alarmSwitched(QStringLiteral("a1"), QStringLiteral("07:00"),
                                          /*enabled=*/true, /*timeValid=*/false)});

    for (const AlarmsSnapshot &snapshot : inactive) {
        SchedulerHarness harness(snapshot, at(2, 7, 0, 30));
        harness.scheduler.start();
        QVERIFY2(!harness.scheduler.coarseRunning(), "无活跃时粗表必须停");
        QVERIFY2(!harness.scheduler.fineRunning(), "无活跃时细表必须停");
        QCOMPARE(harness.scheduler.coarseWakeups(), 0);
        QCOMPARE(harness.scheduler.fineWakeups(), 0);
        QCOMPARE(harness.groups.size(), 0);
    }
}

void AlarmSchedulerTest::activeAlarmRunsCoarseAlwaysAndFineOnlyNearDue()
{
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 6, 58, 0)); // due - 2min，窗口边界
    harness.scheduler.start();
    QVERIFY(harness.scheduler.coarseRunning());
    QVERIFY2(harness.scheduler.fineRunning(), "due - 2min 应在细表窗口内");

    harness.now = at(2, 6, 57, 59); // 差一秒，窗口外
    harness.scheduler.tickCoarse();
    QVERIFY(!harness.scheduler.fineRunning());

    harness.now = at(2, 7, 2, 1); // due + 2min + 1s
    harness.scheduler.tickCoarse();
    QVERIFY(!harness.scheduler.fineRunning());

    harness.now = at(2, 7, 1, 0); // 重新进入 due ± 2min
    harness.scheduler.tickCoarse();
    QVERIFY(harness.scheduler.fineRunning());
    QVERIFY(harness.scheduler.coarseRunning());
}

void AlarmSchedulerTest::dueIsPendingUntilResolved()
{
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 7, 0, 0));
    harness.scheduler.start();
    QCOMPARE(harness.groups.size(), 1);
    QCOMPARE(ids(harness.groups.first()), QVector<QString>({QStringLiteral("a1")}));

    harness.now = at(2, 7, 0, 1);
    harness.scheduler.tickCoarse();
    QCOMPARE(harness.groups.size(), 1); // pending，未解决不重发

    harness.scheduler.resolve(harness.groups.first(), true);
    harness.now = at(2, 7, 0, 2);
    harness.scheduler.tickCoarse();
    QCOMPARE(harness.groups.size(), 1); // 已解决；快照里的 LastFired 还没回写也不重发

    // 明天同一时分是新的应响日，必须还能响。
    harness.now = at(3, 7, 0, 0);
    harness.scheduler.tickCoarse();
    QCOMPARE(harness.groups.size(), 2);
}

void AlarmSchedulerTest::timeChangeClearsPendingAndFiresAgain()
{
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 7, 0, 0));
    harness.scheduler.start();
    QCOMPARE(harness.groups.size(), 1);
    harness.scheduler.resolve(harness.groups.first(), true);

    harness.snapshot.pages[0].alarms[0].time = QStringLiteral("07:01");
    harness.now = at(2, 7, 1, 0);
    harness.scheduler.snapshotChanged();

    QCOMPARE(harness.groups.size(), 2);
    QCOMPARE(harness.groups.last().first().dueTime, QTime(7, 1));
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("policy"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 7, 1, 0));
}

void AlarmSchedulerTest::labelChangeKeepsCutoffButPageSwitchDoesNotCatchUp()
{
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 6, 50, 0));
    harness.scheduler.start();
    QCOMPARE(harness.groups.size(), 0);
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 48, 0));

    // 只改文本：签名不变，cutoff 不动；这一拍立刻评估，07:00 仍在启动宽限内。
    harness.snapshot.pages[0].alarms[0].label = QStringLiteral("起床");
    harness.now = at(2, 7, 1, 0);
    harness.scheduler.snapshotChanged();
    QCOMPARE(harness.groups.size(), 1);
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("snapshot"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 48, 0));

    // 切到另一页：签名变化 → cutoff = now，旧时刻不追溯。
    harness.snapshot.pages.append(
        schedulerPage(QStringLiteral("page-2"),
                      {alarm(QStringLiteral("b1"), QStringLiteral("07:00"))}));
    harness.snapshot.selectedPageId = QStringLiteral("page-2");
    harness.now = at(2, 7, 1, 30);
    harness.scheduler.snapshotChanged();
    QCOMPARE(harness.groups.size(), 1);

    // 再切回来也不补。
    harness.snapshot.selectedPageId = QStringLiteral("page-1");
    harness.now = at(2, 7, 1, 40);
    harness.scheduler.snapshotChanged();
    QCOMPARE(harness.groups.size(), 1);
}

void AlarmSchedulerTest::masterAndSingleSwitchesDoNotCatchUp()
{
    // 页总开关：07:00 前就开始跑，07:00:30 关、07:00:40 开 → 不追溯。
    {
        SchedulerHarness harness(
            snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}), at(2, 6, 59, 59));
        harness.scheduler.start();
        harness.now = at(2, 7, 0, 30);
        harness.snapshot.pages[0].enabled = false;
        harness.scheduler.snapshotChanged();
        QVERIFY(!harness.scheduler.coarseRunning());
        QVERIFY(!harness.scheduler.fineRunning());

        harness.now = at(2, 7, 0, 40);
        harness.snapshot.pages[0].enabled = true;
        harness.scheduler.snapshotChanged();
        QCOMPARE(harness.groups.size(), 0);
    }

    // 单条启用：先关着，07:00:30 打开 → 不追溯。
    {
        SchedulerHarness harness(
            snapshotOf({alarmSwitched(QStringLiteral("a1"), QStringLiteral("07:00"),
                                     /*enabled=*/false)}),
            at(2, 6, 59, 59));
        harness.scheduler.start();
        harness.now = at(2, 7, 0, 30);
        harness.snapshot.pages[0].alarms[0].enabled = true;
        harness.scheduler.snapshotChanged();
        QCOMPARE(harness.groups.size(), 0);
    }
}

void AlarmSchedulerTest::startupAndResumeCatchUp()
{
    // 启动：07:01 开，07:00 在 2 分钟内 → 补。
    {
        SchedulerHarness harness(
            snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}), at(2, 7, 1, 0));
        harness.scheduler.start();
        QCOMPARE(harness.groups.size(), 1);
        QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("startup"));
        QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 59, 0));
    }

    // 休眠后醒来：粗表 11 分钟没拍 → 按 resume 补。
    {
        SchedulerHarness harness(
            snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}), at(2, 6, 50, 0));
        harness.scheduler.start();
        QCOMPARE(harness.groups.size(), 0);
        harness.now = at(2, 7, 1, 0);
        harness.scheduler.tickCoarse();
        QCOMPARE(harness.groups.size(), 1);
        QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("resume"));
        QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 59, 0));
    }

    // 醒来时已超过宽限 → 跳过等明天。
    {
        SchedulerHarness harness(
            snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}), at(2, 6, 50, 0));
        harness.scheduler.start();
        harness.now = at(2, 7, 3, 0);
        harness.scheduler.tickCoarse();
        QCOMPARE(harness.groups.size(), 0);
        QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("resume"));
    }
}

void AlarmSchedulerTest::startupBeyondGraceSkips()
{
    // 07:03 启动：catchUpFrom = 07:01，07:00 已超出 2 分钟宽限 → 跳过等明天。
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 7, 3, 0));
    harness.scheduler.start();
    QCOMPARE(harness.groups.size(), 0);
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("startup"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 7, 1, 0));
}

void AlarmSchedulerTest::restartWithinGraceUsesPersistedLastFired()
{
    // 进程重启：持久化的 LastFired 已是今天 07:00；07:01 启动仍不能重复响。
    Alarm fired = alarm(QStringLiteral("a1"), QStringLiteral("07:00"));
    fired.lastFired = FiredMark{QStringLiteral("2026-11-02"), QStringLiteral("07:00")};
    SchedulerHarness harness(snapshotOf({fired}), at(2, 7, 1, 0));
    harness.scheduler.start();
    QCOMPARE(harness.groups.size(), 0);
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("startup"));

    // 只有「应响日 + 时分」都匹配才挡；换一天同一时分仍要响。
    SchedulerHarness tomorrow(
        snapshotOf({fired}), at(3, 7, 1, 0));
    tomorrow.scheduler.start();
    QCOMPARE(tomorrow.groups.size(), 1);
    QCOMPARE(tomorrow.groups.first().first().dueDate, QDate(2026, 11, 3));
}

void AlarmSchedulerTest::crossMidnightRestartUsesPersistedDueDate()
{
    // 23:59 在 00:00:30 补响后写的是「昨天 23:59」；重启仍按这个应响日挡住。
    Alarm fired = alarm(QStringLiteral("a1"), QStringLiteral("23:59"));
    fired.lastFired = FiredMark{QStringLiteral("2026-11-01"), QStringLiteral("23:59")};
    SchedulerHarness harness(snapshotOf({fired}), at(2, 0, 0, 30));
    harness.scheduler.start();
    QCOMPARE(harness.groups.size(), 0);

    // 没有持久化标记时，补响的候选必须带昨天的应响日。
    SchedulerHarness fresh(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("23:59"))}),
                           at(2, 0, 0, 30));
    fresh.scheduler.start();
    QCOMPARE(fresh.groups.size(), 1);
    QCOMPARE(fresh.groups.first().first().dueDate, QDate(2026, 11, 1));
    QCOMPARE(fresh.groups.first().first().dueTime, QTime(23, 59));
}

void AlarmSchedulerTest::normalTicksDoNotChangeCutoff()
{
    // 普通 60s 粗拍 / 1s 细拍：cutoff 保持启动时的值，不把每一拍当成休眠。
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 6, 59, 0));
    harness.scheduler.start();
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 57, 0));

    harness.now = at(2, 7, 0, 0); // 距上一拍 60s，未超过粗表 resumeGap 90s
    harness.scheduler.tickCoarse();
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("normal"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 57, 0));
    QCOMPARE(harness.groups.size(), 1);

    harness.scheduler.resolve(harness.groups.first(), true);
    harness.now = at(2, 7, 0, 1);
    harness.scheduler.tickFine();
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("normal"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 57, 0));
    QCOMPARE(harness.groups.size(), 1);
}

void AlarmSchedulerTest::oneHourSleepCatchesWithinGraceAndSkipsBeyond()
{
    // 1 小时休眠后 07:01 醒来：gap 远超 90s → resume，07:00 仍在宽限内 → 补。
    {
        SchedulerHarness harness(
            snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}), at(2, 6, 1, 0));
        harness.scheduler.start();
        QCOMPARE(harness.groups.size(), 0);
        harness.now = at(2, 7, 1, 0);
        harness.scheduler.tickCoarse();
        QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("resume"));
        QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 59, 0));
        QCOMPARE(harness.groups.size(), 1);
    }

    // 1 小时休眠后 07:03 醒来：超出宽限 → 跳过。
    {
        SchedulerHarness harness(
            snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}), at(2, 6, 1, 0));
        harness.scheduler.start();
        harness.now = at(2, 7, 3, 0);
        harness.scheduler.tickCoarse();
        QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("resume"));
        QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 7, 1, 0));
        QCOMPARE(harness.groups.size(), 0);
    }
}

void AlarmSchedulerTest::fineResumeGapIsFiveSeconds()
{
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 6, 59, 0));
    harness.scheduler.start();
    QVERIFY(harness.scheduler.fineRunning());

    harness.now = at(2, 6, 59, 3);
    harness.scheduler.tickFine();
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("normal"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 57, 0));

    harness.now = at(2, 6, 59, 10); // 距上一拍 7s > 5s
    harness.scheduler.tickFine();
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("resume"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 6, 57, 10));
}

void AlarmSchedulerTest::rollbackMovesCutoffToNow()
{
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 7, 0, 30));
    harness.scheduler.start();
    QCOMPARE(harness.groups.size(), 1);
    harness.scheduler.resolve(harness.groups.first(), true);

    harness.now = at(2, 7, 0, 20); // 回拨到刚响过之后
    harness.scheduler.tickCoarse();
    QCOMPARE(harness.scheduler.lastClockMode(), QStringLiteral("rollback"));
    QCOMPARE(harness.scheduler.lastCatchUpFrom(), at(2, 7, 0, 20));
    QCOMPARE(harness.groups.size(), 1);
}

void AlarmSchedulerTest::inactiveTransitionStopsBothTimers()
{
    SchedulerHarness harness(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))}),
                             at(2, 6, 59, 0));
    harness.scheduler.start();
    QVERIFY(harness.scheduler.coarseRunning());
    QVERIFY(harness.scheduler.fineRunning());

    harness.snapshot.pages[0].enabled = false;
    harness.scheduler.snapshotChanged();
    QVERIFY(!harness.scheduler.coarseRunning());
    QVERIFY(!harness.scheduler.fineRunning());
    QCOMPARE(harness.groups.size(), 0);
}

QTEST_GUILESS_MAIN(AlarmSchedulerTest)
#include "AlarmSchedulerTest.moc"
