// 分析板几何：中心归属、吸附、内容包围盒、边锚点、连线路径、适应缩放。
#include "windows/BoardGeometry.h"

#include <QTest>

namespace jiwei
{

class BoardGeometryTest : public QObject
{
    Q_OBJECT

private slots:
    void resizeFromCornerSnapsAndClamps()
    {
        const QRectF start(100, 200, 240, 80);
        // 往右下拖 33×23：宽高各自吸到 8px 网格
        const QRectF bigger = boardResizedFromCorner(start, QPointF(37, 23),
                                                     kBoardCardMinWidth, kBoardCardMinHeight);
        QCOMPARE(bigger.topLeft(), start.topLeft());
        QCOMPARE(bigger.width(), 280.0);
        QCOMPARE(bigger.height(), 104.0);
        // 拖回去也不动左上角；小于下限时停在下限
        const QRectF tiny = boardResizedFromCorner(start, QPointF(-400, -400),
                                                   kBoardCardMinWidth, kBoardCardMinHeight);
        QCOMPARE(tiny.topLeft(), start.topLeft());
        QCOMPARE(tiny.width(), kBoardCardMinWidth);
        QCOMPARE(tiny.height(), kBoardCardMinHeight);
        // grid = 0 时不吸附，只夹下限
        const QRectF free = boardResizedFromCorner(start, QPointF(3, 5),
                                                   kBoardCardMinWidth, kBoardCardMinHeight, 0.0);
        QCOMPARE(free.width(), 243.0);
        QCOMPARE(free.height(), 85.0);
    }

    void resizeHandleStaysInsideTheBounds()
    {
        const QRectF bounds(0, 0, 240, 80);
        const QRectF handle = boardResizeHandleRect(bounds);
        QCOMPARE(handle.width(), 16.0);
        QCOMPARE(handle.height(), 16.0);
        QCOMPARE(handle.right(), bounds.right());
        QCOMPARE(handle.bottom(), bounds.bottom());
        QVERIFY(bounds.contains(handle));
    }

    void centerInFrameUsesTheCenterNotOverlap()
    {
        const QRectF frame(0, 0, 300, 500);
        QVERIFY(boardCenterInFrame(QRectF(100, 100, 100, 60), frame));
        // 大部分在区域外、中心在区域外——即使有相交也不算
        QVERIFY(!boardCenterInFrame(QRectF(280, 100, 100, 60), frame));
        // 中心正好在边界上：contains 含左上不含右下，按 Qt 的口径来
        QVERIFY(boardCenterInFrame(QRectF(120, 220, 60, 60), frame));
    }

    void snapToGridRoundsBothAxes()
    {
        const QPointF snapped = boardSnapToGrid(QPointF(11, 13), 8.0);
        QCOMPARE(snapped.x(), 8.0);
        QCOMPARE(snapped.y(), 16.0);
        const QPointF negative = boardSnapToGrid(QPointF(-3, -13), 8.0);
        QCOMPARE(negative.x(), 0.0);
        QCOMPARE(negative.y(), -16.0);
        QCOMPARE(boardSnapToGrid(QPointF(4, 4), 0.0), QPointF(4, 4));
    }

    void contentBoundsUnionsFramesAndCards()
    {
        QVector<BoardFrame> frames;
        BoardFrame frame;
        frame.rect = QRectF(50, 140, 290, 620);
        frames.append(frame);

        QVector<BoardCard> cards;
        BoardCard card;
        card.rect = QRectF(700, 440, 280, 320);
        cards.append(card);

        const QRectF bounds = boardContentBounds(frames, cards);
        QCOMPARE(bounds.left(), 50.0);
        QCOMPARE(bounds.top(), 140.0);
        QCOMPARE(bounds.right(), 980.0);
        QCOMPARE(bounds.bottom(), 760.0);

        QVERIFY(boardContentBounds({}, {}).isEmpty());
    }

    void edgeAnchorLandsOnTheSourceBorder()
    {
        const QRectF from(0, 0, 100, 100);
        const QRectF right(150, 20, 100, 60);
        const QPointF anchor = boardEdgeAnchor(from, right);
        QVERIFY2(qAbs(anchor.x() - 105.0) < 0.001, "向右的锚点应落在右边外 5px");
        QVERIFY2(qAbs(anchor.y() - 50.0) < 0.01, "水平连线应保持源中心高度");

        const QRectF below(20, 150, 60, 100);
        const QPointF down = boardEdgeAnchor(from, below);
        QVERIFY(qAbs(down.y() - 105.0) < 0.001);
        QVERIFY(qAbs(down.x() - 50.0) < 0.01);

        // 完全重合：返回中心，不产生 NaN
        QCOMPARE(boardEdgeAnchor(from, from), from.center());
    }

    void linkPathStartsAndEndsAtTheAnchorPoints()
    {
        const QPointF from(10, 20);
        const QPointF to(300, 220);
        const QPainterPath path = boardLinkPath(from, to);
        QVERIFY(!path.isEmpty());
        QVERIFY(qAbs(path.pointAtPercent(0).x() - from.x()) < 0.001);
        QVERIFY(qAbs(path.pointAtPercent(0).y() - from.y()) < 0.001);
        QVERIFY(qAbs(path.pointAtPercent(1).x() - to.x()) < 0.001);
        QVERIFY(qAbs(path.pointAtPercent(1).y() - to.y()) < 0.001);
    }

    void linkPathHonoursStraightAndManualShapes()
    {
        const QPointF from(10, 20);
        const QPointF to(310, 220);
        const QPointF middle = (from + to) / 2.0;

        const QPainterPath straight = boardLinkPath(from, to, BoardLinkShape::Straight);
        QVERIFY((straight.pointAtPercent(0.5) - middle).manhattanLength() < 0.001);

        // 手动弯折：曲线在 t=0.5 正好经过“中点 + bend”。
        const QPointF bend(0, -60);
        const QPainterPath manual = boardLinkPath(from, to, BoardLinkShape::Manual, bend);
        QVERIFY((manual.pointAtPercent(0.5) - (middle + bend)).manhattanLength() < 0.01);
        // 两端仍然落在锚点上。
        QVERIFY((manual.pointAtPercent(0) - from).manhattanLength() < 0.001);
        QVERIFY((manual.pointAtPercent(1) - to).manhattanLength() < 0.001);

        // 默认 bend = 自动曲线的中点：切到手动时线不会先跳成一条直线。
        const QPointF autoMiddle = boardLinkPath(from, to).pointAtPercent(0.5);
        const QPointF defaultBend = boardLinkDefaultBend(from, to);
        const QPainterPath manualDefault =
            boardLinkPath(from, to, BoardLinkShape::Manual, defaultBend);
        QVERIFY((manualDefault.pointAtPercent(0.5) - autoMiddle).manhattanLength() < 0.01);
    }

    void fitZoomKeepsPaddingAndCapsAmplification()
    {
        const QRectF content(0, 0, 500, 400);
        const QSizeF viewport(1000, 800);
        // 800/500=1.6、600/400=1.5，但默认不放大超过 1.15
        QVERIFY(qAbs(boardFitZoom(viewport, content, 100.0) - 1.15) < 0.001);
        QVERIFY(qAbs(boardFitZoom(QSizeF(600, 500), content, 50.0) - 1.0) < 0.001);
        QCOMPARE(boardFitZoom(QSizeF(), content), 1.0);
        QCOMPARE(boardFitZoom(viewport, QRectF()), 1.0);
    }

    void fitZoomHonoursTheOpenFloor()
    {
        // 真实「测试」板的跨度：默认“适应”会落到约 29%，打开时抬到 75%。
        const QRectF content(0, 0, 1700, 2168);
        const QSizeF viewport(880, 784);
        const qreal fit = boardFitZoom(viewport, content, 80.0);
        QVERIFY2(fit < kBoardOpenMinZoom, "这张板的全览应低于打开下限");
        QVERIFY2(qAbs(boardFitZoom(viewport, content, 80.0, 1.15, kBoardOpenMinZoom)
                       - kBoardOpenMinZoom)
                     < 0.001,
                 "打开视角应停在下限");
        // 小板本来就能在 75% 以上放下：下限不改变它。
        const QRectF small(0, 0, 500, 360);
        QCOMPARE(boardFitZoom(QSizeF(1000, 800), small, 80.0, 1.15, kBoardOpenMinZoom),
                 boardFitZoom(QSizeF(1000, 800), small, 80.0));
    }

    void pannableBoundsLeaveHalfAViewportAroundContent()
    {
        // 500 卡夹具的内容跨度：右下角都在旧 sceneRect 之外。
        const QRectF content(-30, -170, 6250, 6630);
        const QSizeF viewport(880, 784);
        const QRectF pannable = boardPannableBounds(content, viewport, kBoardMinZoom);
        QVERIFY(pannable.contains(content));
        // 内容任一点都能放到视口中心：四边至少留半个视口（按最小缩放换算）。
        const qreal halfWidth = viewport.width() / (2.0 * kBoardMinZoom);
        const qreal halfHeight = viewport.height() / (2.0 * kBoardMinZoom);
        QVERIFY(content.left() - pannable.left() >= halfWidth);
        QVERIFY(pannable.right() - content.right() >= halfWidth);
        QVERIFY(content.top() - pannable.top() >= halfHeight);
        QVERIFY(pannable.bottom() - content.bottom() >= halfHeight);

        // 大视口也按同一口径：不能只够 1400×840 这一档。
        const QSizeF wide(3840, 2160);
        const QRectF wideBounds = boardPannableBounds(content, wide, kBoardMinZoom);
        QVERIFY(content.left() - wideBounds.left() >= wide.width() / (2.0 * kBoardMinZoom));
        QVERIFY(content.top() - wideBounds.top() >= wide.height() / (2.0 * kBoardMinZoom));

        // 空内容不扩大画布；视口还没布局时只留 padding。
        QVERIFY(boardPannableBounds(QRectF(), viewport).isEmpty());
        QCOMPARE(boardPannableBounds(content, QSizeF(), kBoardMinZoom, 48.0),
                 content.adjusted(-48.0, -48.0, 48.0, 48.0));
    }

    void arrowHeadPointsAlongTheIncomingDirection()
    {
        const QPointF tip(100, 50);
        const QPolygonF right = boardArrowHead(tip, 0.0, 10.0);
        QCOMPARE(right.size(), 3);
        QCOMPARE(right.at(0), tip);
        // 从左边进来（angle = 0 表示尾在左、尖在右）：两个底角都在尖的左侧
        QVERIFY(right.at(1).x() < tip.x());
        QVERIFY(right.at(2).x() < tip.x());
        QVERIFY(qAbs((right.at(1).y() + right.at(2).y()) / 2.0 - tip.y()) < 0.001);

        const QPolygonF up = boardArrowHead(tip, -1.5707963267948966, 8.0);
        QVERIFY(up.at(1).y() > tip.y()); // 从下往上：底边在尖的下方
        QVERIFY(up.at(2).y() > tip.y());
    }

    void viewportTopLeftCentersTheWorldPoint()
    {
        const QSizeF viewport(1000, 800);
        QCOMPARE(boardViewportTopLeft(viewport, QPointF(500, 400), 1.0), QPointF(0, 0));
        QCOMPARE(boardViewportTopLeft(viewport, QPointF(500, 400), 2.0), QPointF(-500, -400));
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardGeometryTest)

#include "BoardGeometryTest.moc"
