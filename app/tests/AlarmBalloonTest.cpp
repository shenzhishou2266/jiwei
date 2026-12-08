// 托盘气泡文案（ADR-0154）：纯派生，不建窗口、不碰 Win32。
#include "alarms/AlarmBalloon.h"

#include <QDate>
#include <QTest>
#include <QTime>
#include <QtTest>

using namespace jiwei;

namespace
{

AlarmRingItem item(const QString &label, int hour, int minute)
{
    return AlarmRingItem{QStringLiteral("alarm-1"), label, QDate(2026, 11, 4),
                         QTime(hour, minute)};
}

AlarmRing ringWith(const QVector<AlarmRingItem> &items, bool soundEnabled = true,
                   const QString &pageName = QStringLiteral("日常"))
{
    AlarmRing ring;
    ring.pageId = QStringLiteral("page-1");
    ring.pageName = pageName;
    ring.items = items;
    ring.startedAt = QDateTime(QDate(2026, 11, 4), QTime(7, 0));
    ring.deadline = ring.startedAt.addSecs(10);
    ring.soundEnabled = soundEnabled;
    return ring;
}

} // namespace

class AlarmBalloonTest : public QObject
{
    Q_OBJECT

private slots:
    void singleAlarmUsesReminderAsTitle();
    void multipleAlarmsSummarize();
    void sameMinuteListedOnce();
    void crossMinuteKeepsBothTimes();
    void blankLabelFallsBack();
    void soundOffDoesNotAddText();
    void truncatesTitleToNativeLimit();
    void emptyRingStillHasTitle();
};

void AlarmBalloonTest::singleAlarmUsesReminderAsTitle()
{
    const AlarmBalloonText text = alarmBalloonText(ringWith({item(QStringLiteral("起床"), 7, 0)}));

    QCOMPARE(text.title, QStringLiteral("起床"));
    QCOMPARE(text.body, QStringLiteral("07:00"));
}

void AlarmBalloonTest::multipleAlarmsSummarize()
{
    const AlarmBalloonText text =
        alarmBalloonText(ringWith({item(QStringLiteral("起床"), 7, 0),
                                   item(QStringLiteral("吃药"), 8, 30),
                                   item(QStringLiteral("开会"), 9, 0),
                                   item(QStringLiteral("出门"), 9, 30)}));

    QCOMPARE(text.title, QStringLiteral("起床 等 4 条"));
    QCOMPARE(text.body, QStringLiteral("07:00、08:30、09:00、09:30"));
}

void AlarmBalloonTest::sameMinuteListedOnce()
{
    const AlarmBalloonText text =
        alarmBalloonText(ringWith({item(QStringLiteral("起床"), 7, 0),
                                   item(QStringLiteral("吃药"), 7, 0)}));

    QCOMPARE(text.title, QStringLiteral("起床 等 2 条"));
    QCOMPARE(text.body, QStringLiteral("07:00"));
}

void AlarmBalloonTest::crossMinuteKeepsBothTimes()
{
    const AlarmBalloonText text =
        alarmBalloonText(ringWith({item(QStringLiteral("起床"), 6, 59),
                                   item(QStringLiteral("开会"), 7, 0)}));

    QCOMPARE(text.title, QStringLiteral("起床 等 2 条"));
    QCOMPARE(text.body, QStringLiteral("06:59、07:00"));
}

void AlarmBalloonTest::blankLabelFallsBack()
{
    const AlarmBalloonText text =
        alarmBalloonText(ringWith({item(QStringLiteral("   "), 7, 0)}));

    QCOMPARE(text.title, QStringLiteral("未命名闹钟"));
    QCOMPARE(text.body, QStringLiteral("07:00"));
}

void AlarmBalloonTest::soundOffDoesNotAddText()
{
    const AlarmBalloonText on =
        alarmBalloonText(ringWith({item(QStringLiteral("起床"), 7, 0)}, true));
    const AlarmBalloonText off =
        alarmBalloonText(ringWith({item(QStringLiteral("起床"), 7, 0)}, false));

    // 气泡本身静音；提示音总开关是声音那一路的事，不往正文里写状态。
    QCOMPARE(off.title, on.title);
    QCOMPARE(off.body, on.body);
    QCOMPARE(off.body, QStringLiteral("07:00"));
}

void AlarmBalloonTest::truncatesTitleToNativeLimit()
{
    const QString longLabel(120, QLatin1Char('x'));
    const AlarmBalloonText text =
        alarmBalloonText(ringWith({item(longLabel, 7, 0)}));

    // NOTIFYICONDATAW::szInfoTitle 64（含结尾 NUL）；正文只有一个时间，不会触发上限。
    QCOMPARE(text.title.size(), qsizetype(63));
    QVERIFY(text.title.endsWith(QStringLiteral("…")));
    QCOMPARE(text.body, QStringLiteral("07:00"));
}

void AlarmBalloonTest::emptyRingStillHasTitle()
{
    const AlarmBalloonText text = alarmBalloonText(AlarmRing{});

    QCOMPARE(text.title, QStringLiteral("闹钟"));
    QVERIFY(text.body.isEmpty());
}

QTEST_MAIN(AlarmBalloonTest)
#include "AlarmBalloonTest.moc"
