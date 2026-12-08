// 分析板来源 → 引用卡的纯映射（Phase 3）：稳定 id、去重、快照字段、墓碑、附件丢失。
//
// 这些判定错了都是**静默**的：同一来源拖两次出现两张卡、来源编辑后板上的字还是旧的、
// 来源删了却把卡也清空、附件文件丢了却仍画一张缩略图——界面不会报错，只会慢慢不可信。
#include "windows/BoardSource.h"

#include "data/GoalRepository.h"
#include "windows/MissingAttachment.h"
#include "windows/TimelineRows.h"
#include "windows/AttachmentStore.h"

#include <QDate>
#include <QDateTime>
#include <QTest>
#include <QTime>

using namespace jiwei;

namespace
{

QRectF cardRect()
{
    return QRectF(100, 200, 240, 92);
}

qint64 sampleTimestamp()
{
    return QDateTime(QDate(2026, 5, 28), QTime(9, 0)).toSecsSinceEpoch();
}

TimelineEntrySnapshot entrySnapshot()
{
    TimelineEntrySnapshot entry;
    entry.id = QStringLiteral("entry-abc");
    entry.index = 3;
    entry.timestamp = sampleTimestamp();
    entry.content = QStringLiteral("面试反馈：岗位不匹配");
    entry.type = TimelineKind::kRecord;
    entry.attachments = {
        TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")},
        TimelineAttachment{AttachmentKind::kVideo, QStringLiteral("D:/影片/b.mp4")},
    };
    return entry;
}

GoalRow goalRow()
{
    GoalRow row;
    row.id = QStringLiteral("child-1");
    row.parentId = QStringLiteral("goal-main");
    row.title = QStringLiteral("补作品集");
    row.displayTitle = QStringLiteral("补作品集（重名）");
    row.status = 0;
    row.elapsedWithChildren = 3661;
    return row;
}

BoardSourceRef entryRef()
{
    BoardSourceRef ref;
    ref.kind = BoardCardKind::Entry;
    ref.goalId = QStringLiteral("goal-main");
    ref.entryId = QStringLiteral("entry-abc");
    return ref;
}

BoardSourceRef attachmentRef(const QString &path = QStringLiteral("images/a.png"),
                             int kind = AttachmentKind::kImage)
{
    BoardSourceRef ref;
    ref.kind = BoardCardKind::Attachment;
    ref.goalId = QStringLiteral("goal-main");
    ref.path = path;
    ref.sourceKind = kind;
    return ref;
}

} // namespace

class BoardSourceTest : public QObject
{
    Q_OBJECT

private slots:
    void entryCardKeepsStableIdAndSnapshot()
    {
        const TimelineEntrySnapshot entry = entrySnapshot();
        const BoardCard card = boardEntryCard(QStringLiteral("goal-main"), entry, cardRect());

        QCOMPARE(static_cast<int>(card.kind), static_cast<int>(BoardCardKind::Entry));
        QCOMPARE(card.sourceGoalId, QStringLiteral("goal-main"));
        QCOMPARE(card.sourceEntryId, QStringLiteral("entry-abc"));
        QCOMPARE(card.snapshot.text, entry.content);
        QCOMPARE(card.snapshot.entryType, int(TimelineKind::kRecord));
        QCOMPARE(card.snapshot.attachmentCount, 2);
        QCOMPARE(card.snapshot.date, QStringLiteral("05-28"));
        QCOMPARE(card.snapshot.meta, QStringLiteral("2 个附件"));
        QCOMPARE(static_cast<int>(card.sourceState), static_cast<int>(BoardSourceState::Live));
        QVERIFY(card.rect == cardRect());
        QVERIFY(card.id.startsWith(QStringLiteral("card-")));
    }

    void dedupeUsesStableIdentityNotPosition()
    {
        BoardDocument document;
        BoardCard entry = boardEntryCard(QStringLiteral("goal-main"), entrySnapshot(), cardRect());
        BoardCard attachment = boardAttachmentCard(QStringLiteral("goal-main"), attachmentRef(),
                                                   true, QStringLiteral("0:12"), cardRect());
        BoardCard goal = boardGoalCard(QStringLiteral("goal-main"), goalRow(),
                                       QStringLiteral("1h 1m"), cardRect());
        document.cards = {entry, attachment, goal};

        QVERIFY(boardCardForSource(document, entryRef()) == &document.cards[0]);

        BoardSourceRef otherEntry = entryRef();
        otherEntry.entryId = QStringLiteral("entry-other");
        QVERIFY(boardCardForSource(document, otherEntry) == nullptr);

        QVERIFY(boardCardForSource(document, attachmentRef()) == &document.cards[1]);
        QVERIFY(boardCardForSource(document, attachmentRef(QStringLiteral("images/a.png"),
                                                          AttachmentKind::kVideo))
                == nullptr);

        BoardSourceRef goalRef;
        goalRef.kind = BoardCardKind::Goal;
        goalRef.goalId = QStringLiteral("child-1");
        QVERIFY(boardCardForSource(document, goalRef) == &document.cards[2]);

        // 便签没有来源身份，永远不参与去重。
        BoardCard note;
        note.kind = BoardCardKind::Note;
        QVERIFY(boardCardSourceKey(note).isEmpty());
        QVERIFY(!boardCardMatchesSource(note, entryRef()));
    }

    void liveEntryUpdateChangesSnapshotOnly()
    {
        BoardCard card = boardEntryCard(QStringLiteral("goal-main"), entrySnapshot(), cardRect());
        const QString id = card.id;
        const QRectF rect = card.rect;

        TimelineEntrySnapshot edited = entrySnapshot();
        edited.content = QStringLiteral("面试反馈：岗位匹配，但薪资不合适");
        edited.attachments.removeLast();
        edited.type = TimelineKind::kThought;

        QVERIFY(boardApplyEntry(card, edited));
        QCOMPARE(card.id, id);
        QVERIFY(card.rect == rect);
        QCOMPARE(card.sourceEntryId, QStringLiteral("entry-abc"));
        QCOMPARE(card.snapshot.text, edited.content);
        QCOMPARE(card.snapshot.attachmentCount, 1);
        QCOMPARE(card.snapshot.entryType, int(TimelineKind::kThought));
        QCOMPARE(static_cast<int>(card.sourceState), static_cast<int>(BoardSourceState::Live));

        QVERIFY(!boardApplyEntry(card, edited)); // 内容没变就不再报“变了”
    }

    void deletedSourceIsATombstoneAndCanBecomeANote()
    {
        BoardCard card = boardEntryCard(QStringLiteral("goal-main"), entrySnapshot(), cardRect());
        const QString id = card.id;
        const QRectF rect = card.rect;

        boardMarkSourceState(card, BoardSourceState::Deleted);
        QCOMPARE(static_cast<int>(card.sourceState), static_cast<int>(BoardSourceState::Deleted));
        QCOMPARE(boardSourceStateText(card.sourceState), QStringLiteral("来源已删除"));
        // 墓碑仍保留最后一份快照。
        QCOMPARE(card.snapshot.text, QStringLiteral("面试反馈：岗位不匹配"));

        const BoardCard note = boardCardKeptAsNote(card);
        QCOMPARE(static_cast<int>(note.kind), static_cast<int>(BoardCardKind::Note));
        QCOMPARE(note.id, id);
        QVERIFY(note.rect == rect);
        QCOMPARE(note.text, QStringLiteral("面试反馈：岗位不匹配"));
        QVERIFY(note.sourceGoalId.isEmpty());
        QVERIFY(note.sourceEntryId.isEmpty());
        QVERIFY(note.sourcePath.isEmpty());
        QCOMPARE(static_cast<int>(note.sourceState), static_cast<int>(BoardSourceState::Live));
        QVERIFY(boardCardSourceKey(note).isEmpty());
    }

    void unreadableSourceKeepsSnapshot()
    {
        BoardCard card = boardEntryCard(QStringLiteral("goal-main"), entrySnapshot(), cardRect());
        boardMarkSourceState(card, BoardSourceState::Unavailable);
        QCOMPARE(boardSourceStateText(card.sourceState), QStringLiteral("来源暂时读不到"));
        QCOMPARE(card.snapshot.text, QStringLiteral("面试反馈：岗位不匹配"));
    }

    void missingAttachmentUsesTheExistingWording()
    {
        BoardCard card = boardAttachmentCard(QStringLiteral("goal-main"),
                                             attachmentRef(QStringLiteral("images/gone.png")),
                                             false, QString(), cardRect());
        QCOMPARE(static_cast<int>(card.sourceState),
                 static_cast<int>(BoardSourceState::MissingFile));
        QCOMPARE(card.snapshot.title, QStringLiteral("gone.png"));
        QCOMPARE(boardSourceStateText(card.sourceState), missing_attachment::missingText());
        QVERIFY(card.snapshot.meta.contains(missing_attachment::missingText()));

        QVERIFY(boardApplyAttachment(card, true, QStringLiteral("0:12")));
        QCOMPARE(static_cast<int>(card.sourceState), static_cast<int>(BoardSourceState::Live));
        QVERIFY(boardSourceStateText(card.sourceState).isEmpty());
        QVERIFY(card.snapshot.meta.contains(QStringLiteral("图片")));
        QVERIFY(card.snapshot.meta.contains(QStringLiteral("0:12")));
        QVERIFY(!card.snapshot.meta.contains(missing_attachment::missingText()));

        // 文件又不见了：回到 MissingFile，卡不删。
        QVERIFY(boardApplyAttachment(card, false, QString()));
        QCOMPARE(static_cast<int>(card.sourceState),
                 static_cast<int>(BoardSourceState::MissingFile));
    }

    /// 板内媒体（视频 / 语音）的**播放源还在不在**（票 06）：卡在 + 文件在才算；卡删了、来源成墓碑、
    /// 文件丢了都算不在。`Unavailable` 只是这一拍读不到来源，不是删除。
    void mediaSourceIsOnlyReferencedWhileItsLiveCardExists()
    {
        const QString dataPath = QStringLiteral("D:/数据");
        const QString id =
            attachment_store::attachmentFullPath(dataPath, QStringLiteral("videos/a.mp4"));
        const BoardCard card = boardAttachmentCard(
            QStringLiteral("goal-main"),
            attachmentRef(QStringLiteral("videos/a.mp4"), AttachmentKind::kVideo), true,
            QStringLiteral("0:06"), cardRect());

        QVector<BoardCard> cards;
        QVERIFY(!boardVideoSourceStillReferenced(cards, dataPath, id)); // 卡被删掉
        cards.append(card);
        QVERIFY(boardVideoSourceStillReferenced(cards, dataPath, id));

        BoardCard unreadable = card;
        unreadable.sourceState = BoardSourceState::Unavailable;
        QVERIFY(boardVideoSourceStillReferenced({unreadable}, dataPath, id));

        BoardCard missing = card;
        missing.sourceState = BoardSourceState::MissingFile;
        QVERIFY(!boardVideoSourceStillReferenced({missing}, dataPath, id));

        BoardCard deleted = card;
        deleted.sourceState = BoardSourceState::Deleted;
        QVERIFY(!boardVideoSourceStillReferenced({deleted}, dataPath, id));

        // 图片卡、别的视频、别的数据目录都不算在播的那一条
        const BoardCard image = boardAttachmentCard(
            QStringLiteral("goal-main"),
            attachmentRef(QStringLiteral("videos/a.mp4"), AttachmentKind::kImage), true,
            QString(), cardRect());
        QVERIFY(!boardVideoSourceStillReferenced({image}, dataPath, id));
        QVERIFY(!boardVideoSourceStillReferenced(cards, QStringLiteral("D:/另一个目录"), id));
        QVERIFY(!boardVideoSourceStillReferenced(cards, dataPath,
                                                 QStringLiteral("D:/数据/videos/b.mp4")));

        // 撤销把同一张 Live 卡拿回来只是"仍然引用"，恢复播放不在这一层（票 06 明确不自动恢复）
        QVERIFY(boardVideoSourceStillReferenced(cards, dataPath, id));

        // 板内语音与视频共用同一个播放模型：同一张 Live 语音卡也算"源还在"。
        const QString voiceId =
            attachment_store::attachmentFullPath(dataPath, QStringLiteral("recordings/a.m4a"));
        const BoardCard voice = boardAttachmentCard(
            QStringLiteral("goal-main"),
            attachmentRef(QStringLiteral("recordings/a.m4a"), AttachmentKind::kVoice), true,
            QStringLiteral("0:04"), cardRect());
        QVERIFY(boardVideoSourceStillReferenced({voice}, dataPath, voiceId));
        QVERIFY(!boardVideoSourceStillReferenced({voice}, dataPath, id));
    }

    void goalCardTracksStatusAndDuration()
    {
        BoardCard card = boardGoalCard(QStringLiteral("goal-main"), goalRow(),
                                       QStringLiteral("1h 1m"), cardRect());
        QCOMPARE(card.sourceGoalId, QStringLiteral("child-1"));
        QCOMPARE(card.snapshot.title, QStringLiteral("补作品集（重名）"));
        QCOMPARE(card.snapshot.status, QStringLiteral("进行中"));
        QCOMPARE(card.snapshot.duration, QStringLiteral("1h 1m"));
        QCOMPARE(card.snapshot.meta, QStringLiteral("进行中 · 1h 1m"));

        GoalRow done = goalRow();
        done.status = 1;
        done.title = QStringLiteral("作品集已补");
        done.elapsedWithChildren = 7200;
        QVERIFY(boardApplyGoal(card, done, QStringLiteral("2h")));
        QCOMPARE(card.snapshot.title, QStringLiteral("补作品集（重名）")); // displayTitle 优先
        QCOMPARE(card.snapshot.status, QStringLiteral("已完成"));
        QCOMPARE(card.snapshot.duration, QStringLiteral("2h"));
    }

    void directChildrenFollowFlattenDepthNotParentId()
    {
        // 扁平行不填 parentId（FFI 的 flatten 就是这样），只能按 DFS 序 + 相对深度取。
        QVector<GoalRow> rows;
        auto makeRow = [](const QString &id, int depth) {
            GoalRow row;
            row.id = id;
            row.title = id;
            row.depth = depth;
            return row;
        };
        rows.append(makeRow(QStringLiteral("root"), 0));
        rows.append(makeRow(QStringLiteral("child-a"), 1));
        rows.append(makeRow(QStringLiteral("grandchild"), 2));
        rows.append(makeRow(QStringLiteral("child-b"), 1));
        rows.append(makeRow(QStringLiteral("other-root"), 0));

        const QVector<GoalRow> children =
            boardDirectChildGoals(rows, QStringLiteral("root"));
        QCOMPARE(children.size(), 2);
        QCOMPARE(children.at(0).id, QStringLiteral("child-a"));
        QCOMPARE(children.at(1).id, QStringLiteral("child-b"));

        const QVector<GoalRow> grandchildren =
            boardDirectChildGoals(rows, QStringLiteral("child-a"));
        QCOMPARE(grandchildren.size(), 1);
        QCOMPARE(grandchildren.first().id, QStringLiteral("grandchild"));
        QVERIFY(boardDirectChildGoals(rows, QStringLiteral("child-b")).isEmpty());
        QVERIFY(boardDirectChildGoals(rows, QStringLiteral("missing")).isEmpty());
    }

    void linkRulesRejectDuplicatesButAllowOtherKinds()
    {
        BoardDocument document;
        BoardLink link;
        link.id = QStringLiteral("link-1");
        link.from = QStringLiteral("card-a");
        link.to = QStringLiteral("card-b");
        link.kind = BoardLinkKind::Supports;
        document.links.append(link);

        QVERIFY(boardHasLink(document, QStringLiteral("card-a"), QStringLiteral("card-b"),
                             BoardLinkKind::Supports));
        QVERIFY(!boardHasLink(document, QStringLiteral("card-b"), QStringLiteral("card-a"),
                              BoardLinkKind::Supports)); // 方向是语义的一部分
        QVERIFY(!boardHasLink(document, QStringLiteral("card-a"), QStringLiteral("card-b"),
                              BoardLinkKind::Refutes)); // 不同关系可以并存
        QVERIFY(!boardHasLink(document, QStringLiteral("card-a"), QStringLiteral("card-a"),
                              BoardLinkKind::Supports));
        QCOMPARE(boardLinkKindLabel(BoardLinkKind::Causes), QStringLiteral("导致"));
    }

    void linkTextAndUndirectedLookup()
    {
        BoardLink link;
        link.id = QStringLiteral("link-1");
        link.from = QStringLiteral("card-a");
        link.to = QStringLiteral("card-b");
        link.kind = BoardLinkKind::Supports;
        QCOMPARE(boardLinkText(link), QStringLiteral("支持"));
        QCOMPARE(boardLinkDirectionLabel(false), QStringLiteral("单向"));
        QCOMPARE(boardLinkDirectionLabel(true), QStringLiteral("双向"));

        link.text = QStringLiteral("  因为预算  ");
        QCOMPARE(boardLinkText(link), QStringLiteral("因为预算"));

        // 文本显示开关不影响 boardLinkText：文字内容还在，只是线上不画。
        link.text.clear();
        link.showText = false;
        QCOMPARE(boardLinkText(link), QStringLiteral("支持"));
        QVERIFY(boardLinkVisibleText(link).isEmpty());
        link.showText = true;
        QCOMPARE(boardLinkText(link), QStringLiteral("支持"));
        QCOMPARE(boardLinkVisibleText(link), QStringLiteral("支持"));

        BoardDocument document;
        document.links.append(link);
        QVERIFY(boardHasLinkBetween(document, QStringLiteral("card-a"), QStringLiteral("card-b")));
        QVERIFY(boardHasLinkBetween(document, QStringLiteral("card-b"), QStringLiteral("card-a")));
        QVERIFY(!boardHasLinkBetween(document, QStringLiteral("card-a"), QStringLiteral("card-c")));
        QVERIFY(!boardHasLinkBetween(document, QStringLiteral("card-a"), QStringLiteral("card-a")));
    }

    void roleAndSearchRulesFindOutcomes()
    {
        BoardCard card;
        card.kind = BoardCardKind::Note;
        card.role = BoardCardRole::Conclusion;
        card.text = QStringLiteral("先补作品集，再投 5 家");
        QVERIFY(boardCardIsOutcome(card));
        QVERIFY(boardCardMatchesSearch(card, QStringLiteral("作品集")));
        QVERIFY(boardCardMatchesSearch(card, QStringLiteral("结论")));
        QVERIFY(!boardCardMatchesSearch(card, QStringLiteral("不存在的词")));

        card.role = BoardCardRole::Action;
        card.text = QStringLiteral("本周整理 3 个项目故事");
        QVERIFY(boardCardIsOutcome(card));
        QCOMPARE(boardCardRoleLabel(card.role), QStringLiteral("行动"));

        card.role = BoardCardRole::Hypothesis;
        QVERIFY(!boardCardIsOutcome(card));

        BoardCard reference;
        reference.kind = BoardCardKind::Goal;
        reference.snapshot.title = QStringLiteral("补项目细节");
        QVERIFY(boardCardMatchesSearch(reference, QStringLiteral("补项目")));
        QVERIFY(!boardCardIsOutcome(reference));

        const BoardRoleMask conclusion = boardRoleBit(BoardCardRole::Conclusion);
        const BoardRoleMask action = boardRoleBit(BoardCardRole::Action);
        card.role = BoardCardRole::Conclusion;
        QVERIFY(boardCardMatchesRoleMask(card, conclusion));
        QVERIFY(!boardCardMatchesRoleMask(card, action));
        QVERIFY(boardCardMatchesRoleMask(card, conclusion | action));
        QVERIFY(boardCardMatchesRoleMask(card, 0));
        QVERIFY(!boardCardMatchesRoleMask(reference, conclusion));

        QCOMPARE(boardRoleFilterLabel(conclusion), QStringLiteral("结论"));
        QCOMPARE(boardRoleFilterLabel(conclusion | action), QStringLiteral("结论 · 行动"));
        QCOMPARE(boardRoleFilterLabel(kAllBoardRolesMask), QStringLiteral("全部便签"));
    }

    void dragPayloadRoundTripsEveryKind()
    {
        QVector<BoardSourceRef> refs;
        refs.append(entryRef());
        refs.append(attachmentRef());
        BoardSourceRef goalRef;
        goalRef.kind = BoardCardKind::Goal;
        goalRef.goalId = QStringLiteral("child-1");
        refs.append(goalRef);

        for (const BoardSourceRef &ref : refs) {
            const QByteArray data = boardSourceDragData(ref);
            BoardSourceRef parsed;
            QVERIFY(boardSourceFromDragData(data, &parsed));
            QVERIFY(parsed == ref);
            QVERIFY(!boardSourceKey(parsed).isEmpty());
        }

        BoardSourceRef out;
        QVERIFY(!boardSourceFromDragData(QByteArrayLiteral("not json"), &out));
        QVERIFY(!boardSourceFromDragData(QByteArrayLiteral("{\"Kind\":\"entry\"}"), &out));
    }
};

QTEST_APPLESS_MAIN(BoardSourceTest)

#include "BoardSourceTest.moc"
