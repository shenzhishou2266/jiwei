#include "session/SessionConflict.h"

#include <QtTest>

using namespace jiwei;

class SessionConflictTest : public QObject
{
    Q_OBJECT

private slots:
    // ---- 拦得住的情形 ----

    void blocksSameGoalAcrossKinds()
    {
        // 番茄钟在为目标 A 计时 → 计时器不能开始
        const QString blocked =
            sessionConflictMessage(TimerKind::Timer, true, QStringLiteral("goal-a"),
                                   QStringLiteral("goal-a"), TimerKind::Pomodoro);
        QVERIFY(!blocked.isEmpty());
        QVERIFY(blocked.contains(QStringLiteral("番茄钟")));

        // 反向同理，且提示里说的是对方那一个
        const QString reverse =
            sessionConflictMessage(TimerKind::Pomodoro, true, QStringLiteral("goal-a"),
                                   QStringLiteral("goal-a"), TimerKind::Timer);
        QVERIFY(!reverse.isEmpty());
        QVERIFY(reverse.contains(QStringLiteral("计时器")));
        QVERIFY(reverse != blocked);
    }

    // ---- 放过的情形（每条都是"看起来该拦、实际不该"的边界）----

    void allowsWhenOtherSideIsIdle()
    {
        QVERIFY(sessionConflictMessage(TimerKind::Timer, false, QStringLiteral("goal-a"),
                                       QStringLiteral("goal-a"), TimerKind::Pomodoro)
                    .isEmpty());
    }

    void allowsDifferentGoals()
    {
        // 两个计时器各计各的目标，是正常用法（也允许）
        QVERIFY(sessionConflictMessage(TimerKind::Timer, true, QStringLiteral("goal-a"),
                                       QStringLiteral("goal-b"), TimerKind::Pomodoro)
                    .isEmpty());
    }

    void globalGoalNeverConflicts()
    {
        // 全局目标记的是"与具体目标无关"的内容：两边可以各记各的
        QVERIFY(sessionConflictMessage(TimerKind::Timer, true, QStringLiteral("global-goal"),
                                       QStringLiteral("global-goal"), TimerKind::Pomodoro)
                    .isEmpty());
        // 空 id 同样按全局目标处理（选中目标被删时会回到这个哨兵）
        QVERIFY(sessionConflictMessage(TimerKind::Timer, true, QString(), QString(),
                                       TimerKind::Pomodoro)
                    .isEmpty());
    }

    void otherSideOnGlobalGoalDoesNotBlockAConcreteGoal()
    {
        // 另一侧在给全局目标计时、本侧要为具体目标开始：本侧不是为那个目标计时，不算冲突
        QVERIFY(sessionConflictMessage(TimerKind::Timer, true, QStringLiteral("goal-a"),
                                       QStringLiteral("global-goal"), TimerKind::Pomodoro)
                    .isEmpty());
    }
};

QTEST_MAIN(SessionConflictTest)
#include "SessionConflictTest.moc"
