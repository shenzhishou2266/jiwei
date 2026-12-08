// 卡面排版（候选 9）：同一份内容/宽度/展开/固定尺寸只排一次；
// 展开态拖手柄时，一次 move 也只量一遍正文。
#include "windows/BoardCardItem.h"

#include <QApplication>
#include <QMouseEvent>
#include <QTest>

#include "windows/BoardGeometry.h"
#include "windows/BoardScene.h"
#include "windows/BoardView.h"

namespace jiwei
{

namespace
{

BoardCard note(const QString &text = QStringLiteral("正文"))
{
    BoardCard card;
    card.id = QStringLiteral("card");
    card.kind = BoardCardKind::Note;
    card.rect = QRectF(0, 0, 220, 120);
    card.fixedSize = true;
    card.text = text;
    return card;
}

void moveMouse(QWidget *viewport, const QPoint &pos)
{
    QMouseEvent move(QEvent::MouseMove, QPointF(pos),
                     QPointF(viewport->mapToGlobal(pos)), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(viewport, &move);
}

} // namespace

class BoardCardLayoutTest : public QObject
{
    Q_OBJECT

private slots:
    void setCardWithSameLayoutDoesNotRelayout()
    {
        const BoardCard original = note();
        BoardCardItem item(original, nullptr, QString());
        BoardCardItem::debugResetLayoutComputeCount();

        // 同一份卡（位置/色调等不参与排版的字段即使被重新赋值）不该重排。
        item.setCard(original);
        item.setCard(original);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 0);
    }

    void setCardRelayoutsOnlyForLayoutInputs()
    {
        BoardCard card = note();
        BoardCardItem item(card, nullptr, QString());
        BoardCardItem::debugResetLayoutComputeCount();

        // 只改一个不影响高度的字段：日期只画在卡头，不参与正文排版。
        card.snapshot.date = QStringLiteral("12-31");
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 0);

        // 正文 / 宽度 / 展开 / 固定尺寸各重排一次。
        card.text = QStringLiteral("改过的正文");
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 1);

        card.rect.setWidth(card.rect.width() + 40.0);
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 2);

        card.expanded = true;
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 3);

        card.fixedSize = false;
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 4);
    }

    void textStyleRelayoutsOnlyForLayoutInputs()
    {
        BoardCard card = note();
        BoardCardItem item(card, nullptr, QString());
        BoardCardItem::debugResetLayoutComputeCount();

        // 颜色只改像素，不进排版指纹。
        card.textColor = QStringLiteral("#ef4444");
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 0);

        card.textSize = 16;
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 1);

        card.textBold = true;
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 2);

        card.textItalic = true;
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 3);

        card.textAlign = BoardTextAlign::Right;
        item.setCard(card);
        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 4);
    }

    void largerTextSizeMakesAnAutoCardTaller()
    {
        BoardCard card = note(QStringLiteral("一句需要换行的正文，用来量字号对卡高的影响。"));
        card.fixedSize = false;
        BoardCardItem item(card, nullptr, QString());

        const qreal base = item.boundingRect().height();
        card.textSize = 18;
        item.setCard(card);
        QVERIFY2(item.boundingRect().height() > base, "18px 正文应比默认 12px 占更多行高");
    }

    void expandedResizeLaysOutOncePerMove()
    {
        BoardCard card = note(QStringLiteral("这是一条很长的正文，用来让展开态比手柄起始高度更高。").repeated(12));
        card.fixedSize = true;
        card.expanded = true;

        BoardDocument document;
        document.cards = {card};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);

        BoardCardItem *item = scene.cardItem(QStringLiteral("card"));
        QVERIFY(item != nullptr);
        const QRectF handle = boardResizeHandleRect(item->boundingRect());
        const QPoint start = view.mapFromScene(item->mapToScene(handle.center()));

        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        BoardCardItem::debugResetLayoutComputeCount();

        // 每次只把右下角往下拖一点：高度始终 >= 展开态完整正文，走“保持展开”分支。
        moveMouse(view.viewport(), start + QPoint(0, 16));
        moveMouse(view.viewport(), start + QPoint(0, 32));
        moveMouse(view.viewport(), start + QPoint(0, 48));

        QCOMPARE(BoardCardItem::debugLayoutComputeCount(), 3);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                            start + QPoint(0, 48));
    }
};

} // namespace jiwei

QTEST_MAIN(jiwei::BoardCardLayoutTest)
#include "BoardCardLayoutTest.moc"
