// 闹钟的纯值口径（04）：新页 / 新闹钟默认值、空文本占位与严格时间。
//
// 这些函数不碰 FFI、不建窗口；默认值只有这一份，页面只调用它们。
#include "data/Alarms.h"

#include <QtTest>

using namespace jiwei;

class AlarmModelTest : public QObject
{
    Q_OBJECT

private slots:
    void newPageNameUsesTheSmallestUnusedPositiveNumber()
    {
        AlarmsSnapshot snapshot;
        QCOMPARE(defaultNewPageName(snapshot), QStringLiteral("新页 1"));

        snapshot.pages = {AlarmPage{QStringLiteral("p1"), QStringLiteral("日常"), true, {}},
                          AlarmPage{QStringLiteral("p2"), QStringLiteral("新页 1"), true, {}},
                          AlarmPage{QStringLiteral("p3"), QStringLiteral("新页 3"), true, {}}};
        QCOMPARE(defaultNewPageName(snapshot), QStringLiteral("新页 2"));

        snapshot.pages.append(
            AlarmPage{QStringLiteral("p4"), QStringLiteral("新页 2"), true, {}});
        QCOMPARE(defaultNewPageName(snapshot), QStringLiteral("新页 4"));

        // 「新页 0」不是合法默认名（N 从 1 起），不占用编号。
        snapshot.pages.append(
            AlarmPage{QStringLiteral("p5"), QStringLiteral("新页 0"), true, {}});
        QCOMPARE(defaultNewPageName(snapshot), QStringLiteral("新页 4"));
    }

    void newAlarmTimeDefaultsToMidnight()
    {
        QCOMPARE(alarmDefaultTime(), QStringLiteral("00:00"));
    }

    void emptyLabelRendersAsUnnamed()
    {
        Alarm alarm;
        alarm.label = QString();
        QCOMPARE(alarmDisplayLabel(alarm), QStringLiteral("未命名闹钟"));
        alarm.label = QStringLiteral("   ");
        QCOMPARE(alarmDisplayLabel(alarm), QStringLiteral("未命名闹钟"));
        alarm.label = QStringLiteral("起床");
        QCOMPARE(alarmDisplayLabel(alarm), QStringLiteral("起床"));
    }

    void pageDeletePromptUsesTheStoredNameNotTheEditedOne()
    {
        // 对话框里改了名再点删除：提示必须说仓库里存着的那一页。
        QCOMPARE(alarmPageDeletePrompt(QStringLiteral("休闲"), 3),
                 QStringLiteral("删除页「休闲」？页内 3 条闹钟会一起删除，不能撤销。"));
    }
};

QTEST_MAIN(AlarmModelTest)
#include "AlarmModelTest.moc"
