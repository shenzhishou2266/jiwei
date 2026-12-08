// 到点判定（05）：纯函数，不碰 QTimer、不改系统时间。
//
// 钉住决策票 03 / 施工票 05 的边界：±1 秒与 2 分钟宽限、跨日回看、同分钟 / 相邻分钟
// 合并、三层开关与非法时间、LastFired 按应响日 + 时分、时钟回拨、改时间后可再响、
// 以及 `catchUpFrom` 对「事后变化」的 cutoff。
#include "alarms/alarm_decision.h"
#include "AlarmTestFixtures.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QTest>
#include <QTimeZone>
#include <QVector>
#include <QtTest>

using namespace jiwei;
using namespace jiwei::alarmtest;

namespace
{
AlarmPage otherPage(const QVector<Alarm> &alarms, bool enabled = true)
{
    return page(QStringLiteral("page-2"), QStringLiteral("休闲"), alarms, enabled);
}
} // namespace

class AlarmDecisionTest : public QObject
{
    Q_OBJECT

private slots:
    void graceBoundaries();
    void crossMidnightLookback();
    void sameMinuteAndAdjacentMinuteAreOneGroup();
    void inactivePageAndAlarmAreNotCandidates();
    void lastFiredIsPerDueDateTime();
    void clockRollbackDoesNotDuplicate();
    void changedTimeCanFireAgain();
    void catchUpFromBlocksOldDue();
};

void AlarmDecisionTest::graceBoundaries()
{
    const AlarmsSnapshot snapshot = snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
    const QDate day(2026, 11, 2);
    const QDateTime catchUp = at(day, 6, 0);

    QCOMPARE(dueAlarms(at(day, 6, 59, 59), snapshot, {}, catchUp).size(), 0); // -1s
    QCOMPARE(dueAlarms(at(day, 7, 0, 0), snapshot, {}, catchUp).size(), 1);   // 正好
    QCOMPARE(dueAlarms(at(day, 7, 1, 59), snapshot, {}, catchUp).size(), 1);  // +119s
    QCOMPARE(dueAlarms(at(day, 7, 2, 0), snapshot, {}, catchUp).size(), 1);   // +120s
    QCOMPARE(dueAlarms(at(day, 7, 2, 1), snapshot, {}, catchUp).size(), 0);   // +121s
}

void AlarmDecisionTest::crossMidnightLookback()
{
    const AlarmsSnapshot snapshot = snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("23:59"))});
    const QDate yesterday(2026, 11, 1);
    const QDate today(2026, 11, 2);

    const QVector<AlarmOccurrence> once =
        dueAlarms(at(today, 0, 0, 30), snapshot, {}, at(yesterday, 23, 58, 30));
    QCOMPARE(once.size(), 1);
    QCOMPARE(once.first().alarmId, QStringLiteral("a1"));
    QCOMPARE(once.first().dueDate, yesterday);
    QCOMPARE(once.first().dueTime, QTime(23, 59));

    // 同一个昨天 23:59 在 +120s 仍补，+121s 不补。
    QCOMPARE(dueAlarms(at(today, 0, 1, 0), snapshot, {}, at(yesterday, 23, 58, 30)).size(), 1);
    QCOMPARE(dueAlarms(at(today, 0, 1, 1), snapshot, {}, at(yesterday, 23, 58, 30)).size(), 0);

    // LastFired 也按昨天那个应响时分挡住，重启不会重复。
    QHash<QString, FiredMark> fired;
    fired.insert(QStringLiteral("a1"),
                 FiredMark{QStringLiteral("2026-11-01"), QStringLiteral("23:59")});
    QCOMPARE(dueAlarms(at(today, 0, 0, 30), snapshot, fired, at(yesterday, 23, 58, 30)).size(), 0);
}

void AlarmDecisionTest::sameMinuteAndAdjacentMinuteAreOneGroup()
{
    const AlarmsSnapshot snapshot =
        snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00")),
                    alarm(QStringLiteral("a2"), QStringLiteral("07:00")),
                    alarm(QStringLiteral("a3"), QStringLiteral("07:01"))});
    const QDate day(2026, 11, 2);

    // 07:01 这一拍：07:00 的两条还在 120s 宽限内，07:01 正好到点。
    const QVector<AlarmOccurrence> due =
        dueAlarms(at(day, 7, 1, 0), snapshot, {}, at(day, 6, 0));
    QCOMPARE(due.size(), 3);
    QCOMPARE(ids(due), QVector<QString>({QStringLiteral("a1"), QStringLiteral("a2"),
                                         QStringLiteral("a3")}));
}

void AlarmDecisionTest::inactivePageAndAlarmAreNotCandidates()
{
    const QDate day(2026, 11, 2);
    const QDateTime now = at(day, 7, 0, 30);
    const QDateTime catchUp = at(day, 6, 0);

    // 页总开关关。
    QCOMPARE(dueAlarms(now, snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))},
                                       /*pageEnabled=*/false),
                       {}, catchUp)
                 .size(),
             0);

    // 单条没启用。
    QCOMPARE(dueAlarms(now, snapshotOf({alarmSwitched(QStringLiteral("a1"),
                                                      QStringLiteral("07:00"), false)}),
                       {}, catchUp)
                 .size(),
             0);

    // 非法时间：即使 TimeValid 被误标成 true，解析失败也不候选。
    QCOMPARE(dueAlarms(now, snapshotOf({alarmSwitched(QStringLiteral("a1"),
                                                      QStringLiteral("7:00"), true, true)}),
                       {}, catchUp)
                 .size(),
             0);
    QCOMPARE(dueAlarms(now, snapshotOf({alarmSwitched(QStringLiteral("a1"),
                                                      QStringLiteral("07:00"), true, false)}),
                       {}, catchUp)
                 .size(),
             0);

    // 闹钟在没选中的页上。
    const AlarmsSnapshot notSelected =
        snapshotOf({}, true, QStringLiteral("page-1"),
                   {otherPage({alarm(QStringLiteral("a2"), QStringLiteral("07:00"))})});
    QCOMPARE(dueAlarms(now, notSelected, {}, catchUp).size(), 0);
}

void AlarmDecisionTest::lastFiredIsPerDueDateTime()
{
    const AlarmsSnapshot snapshot = snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
    const QDate day(2026, 11, 2);

    QHash<QString, FiredMark> todayFired;
    todayFired.insert(QStringLiteral("a1"),
                      FiredMark{QStringLiteral("2026-11-02"), QStringLiteral("07:00")});
    QCOMPARE(dueAlarms(at(day, 7, 0, 30), snapshot, todayFired, at(day, 6, 0)).size(), 0);

    // 昨天响过不挡今天同一时分。
    QHash<QString, FiredMark> yesterdayFired;
    yesterdayFired.insert(QStringLiteral("a1"),
                          FiredMark{QStringLiteral("2026-11-01"), QStringLiteral("07:00")});
    QCOMPARE(dueAlarms(at(day, 7, 0, 30), snapshot, yesterdayFired, at(day, 6, 0)).size(), 1);
}

void AlarmDecisionTest::clockRollbackDoesNotDuplicate()
{
    const AlarmsSnapshot snapshot = snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
    const QDate day(2026, 11, 2);

    QHash<QString, FiredMark> fired;
    fired.insert(QStringLiteral("a1"),
                 FiredMark{QStringLiteral("2026-11-02"), QStringLiteral("07:00")});
    // 回拨到刚响过之后：仍是同一应响日 + 时分，不再候选。
    QCOMPARE(dueAlarms(at(day, 7, 0, 5), snapshot, fired, at(day, 7, 0, 5)).size(), 0);
}

void AlarmDecisionTest::changedTimeCanFireAgain()
{
    const QDate day(2026, 11, 2);
    const AlarmsSnapshot snapshot = snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:01"))});

    QHash<QString, FiredMark> fired;
    fired.insert(QStringLiteral("a1"),
                 FiredMark{QStringLiteral("2026-11-02"), QStringLiteral("07:00")});
    const QVector<AlarmOccurrence> due =
        dueAlarms(at(day, 7, 1, 0), snapshot, fired, at(day, 6, 0));
    QCOMPARE(due.size(), 1);
    QCOMPARE(due.first().dueTime, QTime(7, 1));
}

void AlarmDecisionTest::catchUpFromBlocksOldDue()
{
    const AlarmsSnapshot snapshot = snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
    const QDate day(2026, 11, 2);

    // 启动 / 休眠：catchUpFrom = now - 120s，07:00 仍在宽限内。
    QCOMPARE(dueAlarms(at(day, 7, 1, 0), snapshot, {}, at(day, 6, 59, 0)).size(), 1);
    // 切页 / 事后打开：catchUpFrom = now，07:00 已经过去。
    QCOMPARE(dueAlarms(at(day, 7, 1, 0), snapshot, {}, at(day, 7, 1, 0)).size(), 0);
    // 边界：due 正好等于 catchUpFrom 仍然补。
    QCOMPARE(dueAlarms(at(day, 7, 1, 0), snapshot, {}, at(day, 7, 0, 0)).size(), 1);
}

QTEST_APPLESS_MAIN(AlarmDecisionTest)
#include "AlarmDecisionTest.moc"
