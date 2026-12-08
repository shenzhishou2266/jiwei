// 分析板写回：准入、落点、凭据与「写回后正文又改过」的判据。
//
// 写回真正的 FFI 调用在端口后面（生产 = GoalRepositoryWriteSink），这里用一份
// 内存里的假端口钉住 module 的行为：不建板窗、不读 goals.json。
#include "windows/BoardWriteBack.h"

#include <QDate>
#include <QDateTime>
#include <QTest>
#include <QTime>

namespace jiwei
{

namespace
{

qint64 march18()
{
    return QDateTime(QDate(2026, 3, 18), QTime(9, 0)).toSecsSinceEpoch();
}

BoardCard conclusionCard(const QString &text)
{
    BoardCard card;
    card.kind = BoardCardKind::Note;
    card.role = BoardCardRole::Conclusion;
    card.text = text;
    return card;
}

class FakeSink : public BoardWriteSink
{
public:
    BoardWriteOutcome reply;
    int calls = 0;
    BoardWriteBackKind lastKind = BoardWriteBackKind::None;
    QString lastGoalId;
    QString lastText;

    BoardWriteOutcome write(BoardWriteBackKind kind, const QString &goalId,
                            const QString &text) override
    {
        ++calls;
        lastKind = kind;
        lastGoalId = goalId;
        lastText = text;
        return reply;
    }
};

} // namespace

class BoardWriteBackTest : public QObject
{
    Q_OBJECT

private slots:
    void readyRejectsNonNoteCard()
    {
        BoardCard card = conclusionCard(QStringLiteral("先补作品集"));
        card.kind = BoardCardKind::Entry;
        QVERIFY(boardWriteBackReady(card, BoardWriteBackKind::Decision)
                == BoardWriteBackResult::Status::NotCallable);
    }

    void readyRejectsRoleMismatch()
    {
        BoardCard card = conclusionCard(QStringLiteral("先补作品集"));
        QVERIFY(boardWriteBackReady(card, BoardWriteBackKind::SubGoal)
                == BoardWriteBackResult::Status::NotCallable);

        card.role = BoardCardRole::Action;
        QVERIFY(boardWriteBackReady(card, BoardWriteBackKind::Decision)
                == BoardWriteBackResult::Status::NotCallable);
    }

    void readyRejectsBlankText()
    {
        BoardCard card = conclusionCard(QStringLiteral("   \n  "));
        QVERIFY(boardWriteBackReady(card, BoardWriteBackKind::Decision)
                == BoardWriteBackResult::Status::EmptyText);
    }

    void readyAcceptsConclusionForDecision()
    {
        const BoardCard card = conclusionCard(QStringLiteral("先补作品集"));
        QVERIFY(boardWriteBackReady(card, BoardWriteBackKind::Decision)
                == BoardWriteBackResult::Status::Ready);
    }

    void writeSendsTrimmedTextAndBuildsCredential()
    {
        FakeSink sink;
        sink.reply.status = BoardWriteSinkStatus::Written;
        sink.reply.target.id = QStringLiteral("entry-1");
        sink.reply.target.at = march18();

        const BoardCard card = conclusionCard(QStringLiteral("  先补作品集 \n"));
        const BoardWriteBackResult result =
            boardWriteBack(card, BoardWriteBackKind::Decision, QStringLiteral("goal-1"), sink);

        QVERIFY(result.written());
        QCOMPARE(sink.calls, 1);
        QVERIFY(sink.lastKind == BoardWriteBackKind::Decision);
        QCOMPARE(sink.lastGoalId, QStringLiteral("goal-1"));
        QCOMPARE(sink.lastText, QStringLiteral("先补作品集"));
        QVERIFY(result.writeBack.kind == BoardWriteBackKind::Decision);
        QCOMPARE(result.writeBack.text, QStringLiteral("先补作品集"));
        QCOMPARE(result.writeBack.targetId, QStringLiteral("entry-1"));
        QCOMPARE(result.writeBack.label, QStringLiteral("决策 · 03-18"));
    }

    void subGoalCredentialKeepsTheNewGoalId()
    {
        FakeSink sink;
        sink.reply.status = BoardWriteSinkStatus::Written;
        sink.reply.target.id = QStringLiteral("goal-9");
        sink.reply.target.at = march18();

        BoardCard card = conclusionCard(QStringLiteral("补两个案例"));
        card.role = BoardCardRole::Action;
        const BoardWriteBackResult result =
            boardWriteBack(card, BoardWriteBackKind::SubGoal, QStringLiteral("goal-1"), sink);

        QVERIFY(result.written());
        QCOMPARE(result.writeBack.targetId, QStringLiteral("goal-9"));
        QCOMPARE(result.writeBack.label, QStringLiteral("子目标 · 03-18"));
    }

    void notCallableNeverTouchesTheSink()
    {
        FakeSink sink;
        const BoardCard card = conclusionCard(QStringLiteral("先补作品集"));
        const BoardWriteBackResult result =
            boardWriteBack(card, BoardWriteBackKind::SubGoal, QStringLiteral("goal-1"), sink);

        QVERIFY(!result.written());
        QVERIFY(result.status == BoardWriteBackResult::Status::NotCallable);
        QCOMPARE(sink.calls, 0);
    }

    void blankTextNeverTouchesTheSink()
    {
        FakeSink sink;
        const BoardCard card = conclusionCard(QStringLiteral("  "));
        const BoardWriteBackResult result =
            boardWriteBack(card, BoardWriteBackKind::Decision, QStringLiteral("goal-1"), sink);

        QVERIFY(result.status == BoardWriteBackResult::Status::EmptyText);
        QCOMPARE(sink.calls, 0);
    }

    void sessionUnavailableLeavesNoCredential()
    {
        FakeSink sink;
        sink.reply.status = BoardWriteSinkStatus::SessionUnavailable;

        const BoardCard card = conclusionCard(QStringLiteral("先补作品集"));
        const BoardWriteBackResult result =
            boardWriteBack(card, BoardWriteBackKind::Decision, QStringLiteral("goal-1"), sink);

        QVERIFY(result.status == BoardWriteBackResult::Status::SessionUnavailable);
        QCOMPARE(sink.calls, 1);
        QVERIFY(result.writeBack.kind == BoardWriteBackKind::None);
        QVERIFY(result.writeBack.targetId.isEmpty());
    }

    void rejectedCarriesTheCoreReason()
    {
        FakeSink sink;
        sink.reply.status = BoardWriteSinkStatus::Rejected;
        sink.reply.error = QStringLiteral("目标不存在");

        const BoardCard card = conclusionCard(QStringLiteral("先补作品集"));
        const BoardWriteBackResult result =
            boardWriteBack(card, BoardWriteBackKind::Decision, QStringLiteral("goal-1"), sink);

        QVERIFY(result.status == BoardWriteBackResult::Status::Rejected);
        QCOMPARE(result.error, QStringLiteral("目标不存在"));
        QVERIFY(result.writeBack.kind == BoardWriteBackKind::None);
    }

    void writeBackLabelCarriesKindAndDate()
    {
        const qint64 stamp = march18();
        QCOMPARE(boardWriteBackLabel(BoardWriteBackKind::Decision, stamp),
                 QStringLiteral("决策 · 03-18"));
        QCOMPARE(boardWriteBackLabel(BoardWriteBackKind::SubGoal, stamp),
                 QStringLiteral("子目标 · 03-18"));
        QCOMPARE(boardWriteBackLabel(BoardWriteBackKind::ProcessAnalysis, stamp),
                 QStringLiteral("过程分析 · 03-18"));
        QVERIFY(boardWriteBackLabel(BoardWriteBackKind::None, stamp).isEmpty());
    }

    void titleAndQuestionFollowTheKind()
    {
        QCOMPARE(boardWriteBackTitle(BoardWriteBackKind::Decision), QStringLiteral("存为决策"));
        QVERIFY(boardWriteBackTitle(BoardWriteBackKind::None).isEmpty());
        QVERIFY(boardWriteBackQuestion(BoardWriteBackKind::SubGoal, QStringLiteral("目标 A"))
                    .contains(QStringLiteral("目标 A")));
    }

    void unwrittenChangeIsDetectedByText()
    {
        BoardCard card;
        QVERIFY(!boardHasUnwrittenChange(card));

        card.text = QStringLiteral("先补作品集");
        card.writeBack.kind = BoardWriteBackKind::Decision;
        card.writeBack.text = card.text;
        QVERIFY(!boardHasUnwrittenChange(card));

        card.text = QStringLiteral("先补作品集，再投 5 家");
        QVERIFY(boardHasUnwrittenChange(card));
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardWriteBackTest)

#include "BoardWriteBackTest.moc"
