// 闹钟页的派生显示值（ADR-0137）：选中页回落、页签、空页、三层开关、上限、
// 行文案 / tone、坏文件横幅与响铃卡的静态内容。
//
// 纯值：不建窗口、不读文件、不碰 Theme。页面只把这里的结果绑到控件。
#include "pages/AlarmPageView.h"

#include "alarms/alarm_decision.h"

#include "AlarmTestFixtures.h"

#include <QtTest>

using namespace jiwei;
using namespace jiwei::alarmtest;

namespace
{

AlarmPageView viewOf(const AlarmsSnapshot &snapshot, const QString &dismissedError = QString(),
                     const AlarmRing &ring = AlarmRing{})
{
    return computeAlarmPageView({snapshot, dismissedError, ring});
}

AlarmRing ringingRing(bool soundEnabled = true)
{
    AlarmRing ring;
    ring.pageId = QStringLiteral("page-1");
    ring.pageName = QStringLiteral("日常");
    ring.soundEnabled = soundEnabled;
    ring.items = {
        AlarmRingItem{QStringLiteral("a1"), QStringLiteral("起床"), QDate(2026, 11, 2),
                      QTime(7, 0)},
        AlarmRingItem{QStringLiteral("a2"), QString(), QDate(2026, 11, 2), QTime(7, 5)},
    };
    return ring;
}

} // namespace

class AlarmPageViewTest : public QObject
{
    Q_OBJECT

private slots:
    void selectedPageIsTheOnlySource()
    {
        const AlarmsSnapshot snapshot =
            snapshotOf({}, true, QStringLiteral("page-2"),
                       {page(QStringLiteral("page-2"), QStringLiteral("休闲"), {})});
        const AlarmPageView view = viewOf(snapshot);

        QCOMPARE(view.content.currentPageId, QStringLiteral("page-2"));
        QCOMPARE(view.tabs.items.size(), 2);
        QVERIFY(!view.tabs.items.at(0).checked);
        QVERIFY(view.tabs.items.at(1).checked);
        QCOMPARE(view.tabs.items.at(1).text, QStringLiteral("休闲"));
    }

    void missingSelectedPageFallsBackToTheFirstPage()
    {
        const AlarmPageView view =
            viewOf(snapshotOf({}, true, QStringLiteral("page-does-not-exist")));

        QCOMPARE(view.content.currentPageId, QStringLiteral("page-1"));
        QCOMPARE(view.tabs.items.size(), 1);
        QVERIFY(view.tabs.items.at(0).checked);
    }

    void noPagesGivesAnEmptyPageAndADisabledSwitch()
    {
        const AlarmPageView view = viewOf(AlarmsSnapshot{});

        QVERIFY(view.tabs.items.isEmpty());
        QVERIFY(view.tabs.addPageEnabled);
        QVERIFY(view.tabs.pageSwitchChecked);
        QVERIFY(!view.tabs.pageSwitchEnabled);
        QVERIFY(view.content.currentPageId.isEmpty());
        QVERIFY(view.content.empty);
        QCOMPARE(view.content.emptySubtitle,
                 QStringLiteral("所有页都还空着，先从这一页开始。"));
        QVERIFY(view.rows.isEmpty());
        QVERIFY(!view.ring.visible);
    }

    void emptySubtitleDependsOnWhetherEveryPageIsEmpty()
    {
        const AlarmPageView onlyEmptyPage = viewOf(snapshotOf({}));
        QCOMPARE(onlyEmptyPage.content.emptySubtitle,
                 QStringLiteral("所有页都还空着，先从这一页开始。"));

        const AlarmsSnapshot snapshot =
            snapshotOf({}, true, QStringLiteral("page-1"),
                       {page(QStringLiteral("page-2"), QStringLiteral("休闲"),
                             {alarm(QStringLiteral("a1"), QStringLiteral("08:00"))})});
        const AlarmPageView otherPageHasAlarms = viewOf(snapshot);
        QCOMPARE(otherPageHasAlarms.content.emptySubtitle,
                 QStringLiteral("每天按固定时刻提醒你。"));
    }

    void disabledPageMutesRowsButKeepsTheSwitches()
    {
        const AlarmPageView view =
            viewOf(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:00")),
                               alarm(QStringLiteral("a2"), QStringLiteral("07:05"))},
                              false));

        QVERIFY(view.content.offHintVisible);
        QCOMPARE(view.content.offHintText,
                 QStringLiteral("本页已关闭，页内 2 条闹钟不会响"));
        QCOMPARE(view.tabs.items.at(0).text, QStringLiteral("日常 ·"));
        QVERIFY(!view.tabs.pageSwitchChecked);
        QVERIFY(view.tabs.pageSwitchEnabled);

        for (const AlarmRowView &row : view.rows) {
            QVERIFY(row.timeTone == AlarmTone::Muted);
            QVERIFY(row.labelTone == AlarmTone::Muted);
            QVERIFY(row.subTone == AlarmTone::Muted);
            QVERIFY(row.switchEnabled);
        }
    }

    void pageAndAlarmLimitsAreDerivedOnce()
    {
        QVector<AlarmPage> pages;
        for (int index = 2; index <= 8; ++index) {
            pages.append(page(QStringLiteral("page-%1").arg(index),
                              QStringLiteral("页 %1").arg(index), {}));
        }
        const AlarmPageView eightPages = viewOf(snapshotOf({}, true, QStringLiteral("page-1"), pages));
        QVERIFY(!eightPages.tabs.addPageEnabled);
        QCOMPARE(eightPages.tabs.addPageTooltip, QStringLiteral("最多 8 个闹钟页"));

        const AlarmPageView sevenPages = viewOf(
            snapshotOf({}, true, QStringLiteral("page-1"), pages.mid(0, pages.size() - 1)));
        QVERIFY(sevenPages.tabs.addPageEnabled);
        QCOMPARE(sevenPages.tabs.addPageTooltip, QStringLiteral("新增闹钟页"));

        QVector<Alarm> alarms;
        for (int index = 0; index < 20; ++index) {
            alarms.append(alarm(QStringLiteral("a%1").arg(index), QStringLiteral("07:00")));
        }
        const AlarmPageView twentyAlarms = viewOf(snapshotOf(alarms));
        QVERIFY(!twentyAlarms.content.addAlarmEnabled);
        QCOMPARE(twentyAlarms.content.addAlarmTooltip, QStringLiteral("每页最多 20 条"));

        const AlarmPageView nineteenAlarms = viewOf(snapshotOf(alarms.mid(0, 19)));
        QVERIFY(nineteenAlarms.content.addAlarmEnabled);
        QCOMPARE(nineteenAlarms.content.addAlarmTooltip, QStringLiteral("添加闹钟"));
    }

    void rowTextAndToneFollowTheAlarmFacts()
    {
        const AlarmPageView view =
            viewOf(snapshotOf({alarm(QStringLiteral("a1"), QStringLiteral("07:05"), QString()),
                               alarm(QStringLiteral("a2"), QStringLiteral("07:06"),
                                     QStringLiteral("起床")),
                               alarm(QStringLiteral("bad"), QString(), QString(),
                                     QStringLiteral("音效一"), true, false)}));

        QCOMPARE(view.rows.size(), 3);

        const AlarmRowView &unnamed = view.rows.at(0);
        QCOMPARE(unnamed.alarmId, QStringLiteral("a1"));
        QCOMPARE(unnamed.timeText, QStringLiteral("07:05"));
        QCOMPARE(unnamed.labelText, QStringLiteral("未命名闹钟"));
        QCOMPARE(unnamed.subText, QStringLiteral("音效一"));
        QVERIFY(unnamed.timeTone == AlarmTone::Normal);
        QVERIFY(unnamed.labelTone == AlarmTone::Normal);
        QVERIFY(unnamed.subTone == AlarmTone::Muted);
        QVERIFY(unnamed.switchChecked);
        QVERIFY(unnamed.switchEnabled);
        QCOMPARE(unnamed.switchTooltip, QStringLiteral("单条启用"));

        QCOMPARE(view.rows.at(1).labelText, QStringLiteral("起床"));

        const AlarmRowView &invalid = view.rows.at(2);
        QCOMPARE(invalid.timeText, QStringLiteral("--:--"));
        QCOMPARE(invalid.subText, QStringLiteral("时间无效"));
        QVERIFY(invalid.timeTone == AlarmTone::Error);
        QVERIFY(invalid.subTone == AlarmTone::Error);
        QVERIFY(!invalid.switchEnabled);
        QCOMPARE(invalid.switchTooltip, QStringLiteral("先修正时间"));
    }

    void rowsKeepTheSnapshotOrder()
    {
        const AlarmPageView view =
            viewOf(snapshotOf({alarm(QStringLiteral("c"), QStringLiteral("09:00")),
                               alarm(QStringLiteral("a"), QStringLiteral("07:00")),
                               alarm(QStringLiteral("b"), QStringLiteral("08:00"))}));

        QCOMPARE(view.rows.size(), 3);
        QCOMPARE(view.rows.at(0).alarmId, QStringLiteral("c"));
        QCOMPARE(view.rows.at(1).alarmId, QStringLiteral("a"));
        QCOMPARE(view.rows.at(2).alarmId, QStringLiteral("b"));
    }

    void bannerIsHiddenOnlyForTheDismissedError()
    {
        AlarmsSnapshot snapshot = snapshotOf({});
        snapshot.loadError = QStringLiteral("bad json");

        const AlarmPageView shown = viewOf(snapshot);
        QVERIFY(shown.content.bannerVisible);
        QVERIFY(shown.content.bannerText.contains(QStringLiteral("bad json")));

        const AlarmPageView dismissed = viewOf(snapshot, QStringLiteral("bad json"));
        QVERIFY(!dismissed.content.bannerVisible);
        QVERIFY(dismissed.content.bannerText.isEmpty());

        const AlarmPageView different = viewOf(snapshot, QStringLiteral("an older error"));
        QVERIFY(different.content.bannerVisible);

        snapshot.loadError.clear();
        const AlarmPageView healthy = viewOf(snapshot, QStringLiteral("bad json"));
        QVERIFY(!healthy.content.bannerVisible);
    }

    void ringCardCarriesStaticContentButNotProgress()
    {
        const AlarmPageView idle = viewOf(snapshotOf({}), QString(), AlarmRing{});
        QVERIFY(!idle.ring.visible);

        const AlarmPageView muted = viewOf(snapshotOf({}), QString(), ringingRing(false));
        QVERIFY(muted.ring.visible);
        QCOMPARE(muted.ring.title, QStringLiteral("日常 · 2 个闹钟"));
        QCOMPARE(muted.ring.items.size(), 2);
        QCOMPARE(muted.ring.items.at(0), QStringLiteral("07:00 · 起床"));
        QCOMPARE(muted.ring.items.at(1), QStringLiteral("07:05 · 未命名闹钟"));
        QVERIFY(muted.ring.soundOffVisible);

        const AlarmPageView audible = viewOf(snapshotOf({}), QString(), ringingRing(true));
        QVERIFY(!audible.ring.soundOffVisible);
    }
};

QTEST_APPLESS_MAIN(AlarmPageViewTest)
#include "AlarmPageViewTest.moc"
