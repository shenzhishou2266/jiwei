// 场景 → 文档的卡片回写：只按 id 更新对得上的卡，O(C) 而不是 O(C²)。
#include "windows/BoardDocumentSync.h"

#include <QTest>

namespace jiwei
{

namespace
{

BoardCard card(const QString &id, const QString &text)
{
    BoardCard value;
    value.id = id;
    value.text = text;
    value.rect = QRectF(0, 0, 220, 80);
    return value;
}

} // namespace

class BoardDocumentSyncTest : public QObject
{
    Q_OBJECT

private slots:
    void updatesOnlyMatchingCards()
    {
        BoardDocument document;
        document.cards = {card(QStringLiteral("a"), QStringLiteral("A")),
                          card(QStringLiteral("b"), QStringLiteral("B")),
                          card(QStringLiteral("c"), QStringLiteral("C"))};

        BoardCard changedA = card(QStringLiteral("a"), QStringLiteral("A2"));
        BoardCard changedC = card(QStringLiteral("c"), QStringLiteral("C2"));
        changedC.rect.moveTo(300, 100);
        const BoardCard unknown = card(QStringLiteral("x"), QStringLiteral("X"));

        boardSyncCards(document, {&changedA, &unknown, &changedC});

        QCOMPARE(document.cards.size(), 3);
        QCOMPARE(document.cards.at(0).text, QStringLiteral("A2"));
        QCOMPARE(document.cards.at(1).text, QStringLiteral("B"));
        QCOMPARE(document.cards.at(2).text, QStringLiteral("C2"));
        QCOMPARE(document.cards.at(2).rect.topLeft(), QPointF(300, 100));
    }

    void emptyInputsAreNoops()
    {
        BoardDocument document;
        document.cards = {card(QStringLiteral("a"), QStringLiteral("A"))};
        boardSyncCards(document, {});
        QCOMPARE(document.cards.at(0).text, QStringLiteral("A"));

        BoardDocument empty;
        const BoardCard source = card(QStringLiteral("a"), QStringLiteral("A2"));
        boardSyncCards(empty, {&source});
        QVERIFY(empty.cards.isEmpty());
    }

    void nullPointersAreSkipped()
    {
        BoardDocument document;
        document.cards = {card(QStringLiteral("a"), QStringLiteral("A"))};
        boardSyncCards(document, {nullptr});
        QCOMPARE(document.cards.at(0).text, QStringLiteral("A"));
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardDocumentSyncTest)

#include "BoardDocumentSyncTest.moc"
