// 来源栏模型（ADR-0103）：三个 tab 的行数、过滤、已在板上、拖放载荷。
#include "windows/BoardSourceModel.h"

#include <QMimeData>
#include <QSignalSpy>
#include <QTest>

#include "windows/BoardSource.h"
#include "windows/TimelineRows.h"

namespace jiwei
{

namespace
{

TimelineEntrySnapshot entry(const QString &id, const QString &content, int type)
{
    TimelineEntrySnapshot row;
    row.id = id;
    row.content = content;
    row.type = type;
    row.timestamp = 1760000000000;
    return row;
}

GoalRow goal(const QString &id, const QString &title, int depth)
{
    GoalRow row;
    row.id = id;
    row.title = title;
    row.depth = depth;
    return row;
}

} // namespace

class BoardSourceModelTest : public QObject
{
    Q_OBJECT

private slots:
    void countsSkipEntriesWithoutIdAndDedupeAttachments()
    {
        TimelineEntrySnapshot first = entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), 1);
        first.attachments.append({AttachmentKind::kImage, QStringLiteral("C:/a.png")});
        first.attachments.append({AttachmentKind::kImage, QStringLiteral("C:/a.png")});
        first.attachments.append({AttachmentKind::kOther, QStringLiteral("C:/b.pdf")});
        TimelineEntrySnapshot withoutId = entry(QString(), QStringLiteral("Beta"), 2);
        TimelineEntrySnapshot third = entry(QStringLiteral("entry-3"), QStringLiteral("Gamma"), 3);

        const QVector<GoalRow> goals = {
            goal(QStringLiteral("goal"), QStringLiteral("Board"), 0),
            goal(QStringLiteral("child-1"), QStringLiteral("Child 1"), 1),
            goal(QStringLiteral("grandchild"), QStringLiteral("Grandchild"), 2),
            goal(QStringLiteral("child-2"), QStringLiteral("Child 2"), 1),
            goal(QStringLiteral("other"), QStringLiteral("Other"), 0),
        };

        BoardSourceModel model;
        model.setSources({first, withoutId, third}, goals, QStringLiteral("goal"));

        QCOMPARE(model.tabCount(BoardSourceModel::TimelineTab), 2);
        QCOMPARE(model.tabCount(BoardSourceModel::AttachmentTab), 2);
        QCOMPARE(model.tabCount(BoardSourceModel::GoalTab), 2);

        model.setTab(BoardSourceModel::TimelineTab);
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.data(model.index(0, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("Alpha"));

        model.setTab(BoardSourceModel::AttachmentTab);
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.data(model.index(0, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("a.png"));
        QCOMPARE(model.data(model.index(1, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("b.pdf"));

        model.setTab(BoardSourceModel::GoalTab);
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.data(model.index(0, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("Child 1"));
        QCOMPARE(model.data(model.index(1, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("Child 2"));
    }

    void refAtCarriesTheSourceIdentity()
    {
        TimelineEntrySnapshot first = entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), 1);
        first.attachments.append({AttachmentKind::kImage, QStringLiteral("C:/a.png")});

        BoardSourceModel model;
        model.setSources({first},
                         {goal(QStringLiteral("goal"), QStringLiteral("Board"), 0),
                          goal(QStringLiteral("child"), QStringLiteral("Child"), 1)},
                         QStringLiteral("goal"));

        model.setTab(BoardSourceModel::TimelineTab);
        BoardSourceRef timeline = model.refAt(0);
        QVERIFY(timeline.kind == BoardCardKind::Entry);
        QCOMPARE(timeline.goalId, QStringLiteral("goal"));
        QCOMPARE(timeline.entryId, QStringLiteral("entry-1"));

        model.setTab(BoardSourceModel::AttachmentTab);
        BoardSourceRef attachment = model.refAt(0);
        QVERIFY(attachment.kind == BoardCardKind::Attachment);
        QCOMPARE(attachment.path, QStringLiteral("C:/a.png"));
        QCOMPARE(attachment.sourceKind, AttachmentKind::kImage);

        model.setTab(BoardSourceModel::GoalTab);
        BoardSourceRef child = model.refAt(0);
        QVERIFY(child.kind == BoardCardKind::Goal);
        QCOMPARE(child.goalId, QStringLiteral("child"));
    }

    void searchFiltersTheActiveTabOnly()
    {
        TimelineEntrySnapshot first = entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), 1);
        first.attachments.append({AttachmentKind::kImage, QStringLiteral("C:/a.png")});
        TimelineEntrySnapshot second = entry(QStringLiteral("entry-2"), QStringLiteral("Beta"), 2);
        second.attachments.append({AttachmentKind::kOther, QStringLiteral("C:/report.pdf")});

        BoardSourceModel model;
        model.setSources({first, second},
                         {goal(QStringLiteral("goal"), QStringLiteral("Board"), 0),
                          goal(QStringLiteral("child"), QStringLiteral("Child Alpha"), 1)},
                         QStringLiteral("goal"));

        model.setTab(BoardSourceModel::TimelineTab);
        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        model.setSearch(QStringLiteral("ALPHA"));
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("Alpha"));
        QVERIFY(resetSpy.count() > 0);

        // 同一个词不重建。
        resetSpy.clear();
        model.setSearch(QStringLiteral("ALPHA"));
        QCOMPARE(resetSpy.count(), 0);

        model.setTab(BoardSourceModel::AttachmentTab);
        QCOMPARE(model.rowCount(), 0); // 搜索词跨 tab 保留：附件里没有 Alpha
        model.setSearch(QStringLiteral("report.pdf"));
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("report.pdf"));

        model.setTab(BoardSourceModel::GoalTab);
        QCOMPARE(model.rowCount(), 0);
        model.setSearch(QStringLiteral("child"));
        QCOMPARE(model.rowCount(), 1);

        model.setSearch(QString());
        QCOMPARE(model.rowCount(), 1);
    }

    void searchCacheFollowsTheNewSourceSnapshot()
    {
        const QVector<GoalRow> goals = {goal(QStringLiteral("goal"), QStringLiteral("Board"), 0)};
        BoardSourceModel model;
        model.setSources({entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), 1)}, goals,
                         QStringLiteral("goal"));
        model.setTab(BoardSourceModel::TimelineTab);
        model.setSearch(QStringLiteral("alpha"));
        QCOMPARE(model.rowCount(), 1);

        // 来源换了一份：行缓存必须跟着新快照失效，不能让旧标题继续命中。
        model.setSources({entry(QStringLiteral("entry-1"), QStringLiteral("Gamma"), 1)}, goals,
                         QStringLiteral("goal"));
        QCOMPARE(model.rowCount(), 0);
        model.setSearch(QStringLiteral("gamma"));
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("Gamma"));
    }

    void kindFilterNarrowsTheTimelineTabOnly()
    {
        TimelineEntrySnapshot record =
            entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), TimelineKind::kRecord);
        record.attachments.append({AttachmentKind::kImage, QStringLiteral("C:/a.png")});
        TimelineEntrySnapshot thought =
            entry(QStringLiteral("entry-2"), QStringLiteral("Beta"), TimelineKind::kThought);
        thought.attachments.append({AttachmentKind::kOther, QStringLiteral("C:/b.pdf")});
        TimelineEntrySnapshot thoughtAgain =
            entry(QStringLiteral("entry-3"), QStringLiteral("Gamma"), TimelineKind::kThought);
        TimelineEntrySnapshot decision =
            entry(QStringLiteral("entry-4"), QStringLiteral("Delta"), TimelineKind::kDecision);
        TimelineEntrySnapshot system =
            entry(QStringLiteral("entry-5"), QStringLiteral("Epsilon"), TimelineKind::kSystem);

        BoardSourceModel model;
        model.setSources({record, thought, thoughtAgain, decision, system},
                         {goal(QStringLiteral("goal"), QStringLiteral("Board"), 0)},
                         QStringLiteral("goal"));
        model.setTab(BoardSourceModel::TimelineTab);
        QCOMPARE(model.rowCount(), 5);

        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        model.setEntryKindFilter(TimelineKind::kThought);
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.data(model.index(0, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("Beta"));
        QCOMPARE(model.data(model.index(1, 0), BoardSourceModel::TitleRole).toString(),
                 QStringLiteral("Gamma"));
        QVERIFY(resetSpy.count() > 0);
        // 分类筛选是“看哪一类”，不改变 tab 上那个总量。
        QCOMPARE(model.tabCount(BoardSourceModel::TimelineTab), 5);

        // 同一个分类不再重建。
        resetSpy.clear();
        model.setEntryKindFilter(TimelineKind::kThought);
        QCOMPARE(resetSpy.count(), 0);

        // 附件 / 子目标不受分类筛选影响；切回时间线时那一档还在。
        model.setTab(BoardSourceModel::AttachmentTab);
        QCOMPARE(model.rowCount(), 2);
        model.setTab(BoardSourceModel::TimelineTab);
        QCOMPARE(model.rowCount(), 2);

        model.setEntryKindFilter(kAllKinds);
        QCOMPARE(model.rowCount(), 5);
    }

    void onBoardRoleFollowsTheKeysWithoutRebuilding()
    {
        TimelineEntrySnapshot first = entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), 1);
        BoardSourceModel model;
        model.setSources({first},
                         {goal(QStringLiteral("goal"), QStringLiteral("Board"), 0)},
                         QStringLiteral("goal"));
        model.setTab(BoardSourceModel::TimelineTab);

        QVERIFY(!model.data(model.index(0, 0), BoardSourceModel::OnBoardRole).toBool());
        const int rows = model.rowCount();
        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        QVERIFY(model.setOnBoardKeys({boardSourceKey(model.refAt(0))}));
        QVERIFY(model.data(model.index(0, 0), BoardSourceModel::OnBoardRole).toBool());
        QCOMPARE(model.rowCount(), rows);
        QCOMPARE(resetSpy.count(), 0);
        // 同一组 key 不再重排。
        QVERIFY(!model.setOnBoardKeys({boardSourceKey(model.refAt(0))}));
    }

    void onBoardKeysOnlyNotifyChangedRows()
    {
        TimelineEntrySnapshot first = entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), 1);
        TimelineEntrySnapshot second = entry(QStringLiteral("entry-2"), QStringLiteral("Beta"), 1);
        BoardSourceModel model;
        model.setSources({first, second},
                         {goal(QStringLiteral("goal"), QStringLiteral("Board"), 0)},
                         QStringLiteral("goal"));
        model.setTab(BoardSourceModel::TimelineTab);
        const QString firstKey = boardSourceKey(model.refAt(0));
        const QString secondKey = boardSourceKey(model.refAt(1));

        QSignalSpy dataSpy(&model, &QAbstractItemModel::dataChanged);
        QVERIFY(model.setOnBoardKeys({firstKey}));
        QCOMPARE(dataSpy.count(), 1);
        QCOMPARE(dataSpy.at(0).at(0).toModelIndex().row(), 0);
        QVERIFY(model.data(model.index(0, 0), BoardSourceModel::OnBoardRole).toBool());
        QVERIFY(!model.data(model.index(1, 0), BoardSourceModel::OnBoardRole).toBool());

        // 同一组 key 不再发信号。
        dataSpy.clear();
        QVERIFY(!model.setOnBoardKeys({firstKey}));
        QCOMPARE(dataSpy.count(), 0);

        // 新加一行上板：只通知新变的那一行。
        QVERIFY(model.setOnBoardKeys({firstKey, secondKey}));
        QCOMPARE(dataSpy.count(), 1);
        QCOMPARE(dataSpy.at(0).at(0).toModelIndex().row(), 1);
    }

    void mimeDataCarriesTheDragReference()
    {
        TimelineEntrySnapshot first = entry(QStringLiteral("entry-1"), QStringLiteral("Alpha"), 1);
        BoardSourceModel model;
        model.setSources({first},
                         {goal(QStringLiteral("goal"), QStringLiteral("Board"), 0)},
                         QStringLiteral("goal"));
        model.setTab(BoardSourceModel::TimelineTab);

        QScopedPointer<QMimeData> mime(model.mimeData({model.index(0, 0)}));
        QVERIFY(!mime.isNull());
        QVERIFY(mime->hasFormat(boardSourceMimeType()));
        BoardSourceRef ref;
        QVERIFY(boardSourceFromDragData(mime->data(boardSourceMimeType()), &ref));
        QCOMPARE(ref.kind, BoardCardKind::Entry);
        QCOMPARE(ref.entryId, QStringLiteral("entry-1"));
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardSourceModelTest)

#include "BoardSourceModelTest.moc"
