// 分析板模板：默认「从复盘到下一步」有四个区域和一张问题卡；空白板真的空。
#include "windows/BoardTemplates.h"

#include <QTest>

namespace jiwei
{

class BoardTemplateTest : public QObject
{
    Q_OBJECT

private slots:
    void blankBoardIsEmptyButKeepsTheGoal()
    {
        const BoardDocument document = makeBlankBoard(QStringLiteral("goal-1"));
        QCOMPARE(document.goalId, QStringLiteral("goal-1"));
        QCOMPARE(document.version, 1);
        QVERIFY(document.isEmpty());
    }

    void retroTemplateHasFourFramesAndOneQuestion()
    {
        const BoardDocument document = makeRetroTemplate(QStringLiteral("goal-1"));
        QCOMPARE(document.goalId, QStringLiteral("goal-1"));
        QCOMPARE(document.frames.size(), 4);
        QCOMPARE(document.cards.size(), 1);
        QVERIFY(document.links.isEmpty());

        QCOMPARE(document.frames.at(0).title, QStringLiteral("发生了什么"));
        QCOMPARE(document.frames.at(1).title, QStringLiteral("为什么"));
        QCOMPARE(document.frames.at(2).title, QStringLiteral("所以呢"));
        QCOMPARE(document.frames.at(3).title, QStringLiteral("接下来"));
        QCOMPARE(static_cast<int>(document.frames.at(0).tone),
                 static_cast<int>(BoardFrameTone::Blue));
        QCOMPARE(static_cast<int>(document.frames.at(3).tone),
                 static_cast<int>(BoardFrameTone::Green));

        const BoardCard &question = document.cards.at(0);
        QCOMPARE(static_cast<int>(question.kind), static_cast<int>(BoardCardKind::Note));
        QCOMPARE(static_cast<int>(question.role), static_cast<int>(BoardCardRole::Question));
        QCOMPARE(question.text, QStringLiteral("这次想回答什么？"));
        QCOMPARE(question.frameId, QStringLiteral("frame-why"));
        QVERIFY(!question.id.isEmpty());
    }

    void templateIsJustDataAndCanRoundTrip()
    {
        const BoardDocument original = makeRetroTemplate(QStringLiteral("goal-1"));
        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(original.toJson(), &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(parsed.frames.size(), original.frames.size());
        QCOMPARE(parsed.cards.size(), original.cards.size());
        QCOMPARE(parsed.cards.at(0).id, original.cards.at(0).id);
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardTemplateTest)

#include "BoardTemplateTest.moc"
