// 分析板“适应”的目标范围（2026-11）：只框**当前看得见**的区域/卡片；
// 被搜索或类型筛选隐藏的卡不算，但可平移范围仍保留整块板（取消筛选后能找回来）。
#include "windows/BoardScene.h"

#include <QTest>

#include "windows/BoardCardItem.h"
#include "windows/BoardFrameItem.h"

namespace jiwei
{

namespace
{

BoardFrame frame(const QString &id, const QRectF &rect)
{
    BoardFrame value;
    value.id = id;
    value.rect = rect;
    return value;
}

BoardCard card(const QString &id, const QRectF &rect)
{
    BoardCard value;
    value.id = id;
    value.kind = BoardCardKind::Note;
    value.rect = rect;
    value.fixedSize = true;
    value.text = QStringLiteral("正文");
    return value;
}

BoardDocument documentWith(const QVector<BoardFrame> &frames, const QVector<BoardCard> &cards)
{
    BoardDocument document;
    document.frames = frames;
    document.cards = cards;
    return document;
}

} // namespace

class BoardSceneContentBoundsTest : public QObject
{
    Q_OBJECT

private slots:
    void visibleBoundsFollowFilterVisibility()
    {
        BoardScene scene(nullptr, QString());
        scene.setDocument(documentWith(
            {frame(QStringLiteral("f"), QRectF(0, 0, 100, 100))},
            {card(QStringLiteral("near"), QRectF(10, 10, 50, 50)),
             card(QStringLiteral("far"), QRectF(1000, 0, 220, 80))}));

        // 全部可见：区域 + 远近两张卡。
        QCOMPARE(scene.visibleContentBounds(), QRectF(0, 0, 1220, 100));

        // 搜索把远处的卡藏掉：适应只框区域 + 近处这张卡。
        scene.cardItem(QStringLiteral("far"))->setVisible(false);
        QCOMPARE(scene.visibleContentBounds(), QRectF(0, 0, 100, 100));

        // 连区域也藏掉（测试/将来其它视图态）：只剩可见卡。
        scene.frameItem(QStringLiteral("f"))->setVisible(false);
        QCOMPARE(scene.visibleContentBounds(), QRectF(10, 10, 50, 50));

        scene.cardItem(QStringLiteral("near"))->setVisible(false);
        QVERIFY(scene.visibleContentBounds().isEmpty());
    }

    void panningRangeKeepsHiddenCards()
    {
        BoardScene scene(nullptr, QString());
        scene.setDocument(documentWith(
            {},
            {card(QStringLiteral("near"), QRectF(0, 0, 220, 80)),
             card(QStringLiteral("far"), QRectF(1000, 0, 220, 80))}));

        // “适应”只看可见卡。
        scene.cardItem(QStringLiteral("far"))->setVisible(false);
        QCOMPARE(scene.visibleContentBounds(), QRectF(0, 0, 220, 80));

        // 场景的可平移范围/内容 bbox 仍包含被藏起来的卡：取消筛选时它还在原来的
        // 滚动范围里，不会被缩小的 sceneRect 推成不可达。
        QCOMPARE(scene.contentBounds(), QRectF(0, 0, 1220, 80));
    }

    /// 内容 revision 的判据（ADR-0117 的延伸）：结构 / 几何 / 持久播放面变化才涨；
    /// 纯 update()（动画）和播放位置 tick 不涨。视图的空闲快照只认这一个数。
    void contentRevisionIgnoresAnimationUpdates()
    {
        BoardScene scene(nullptr, QString());
        scene.setDocument(documentWith({}, {card(QStringLiteral("a"), QRectF(0, 0, 220, 80))}));
        BoardCardItem *item = scene.cardItem(QStringLiteral("a"));
        QVERIFY(item != nullptr);

        const quint64 afterDocument = scene.contentRevision();
        QVERIFY(afterDocument > 1); // setDocument 自己会推进 rev

        // 动画帧：只有 update()，不是内容变化。
        item->update();
        QCOMPARE(scene.contentRevision(), afterDocument);

        // 起播是持久播放面变化：徽标/续播线会变，推 rev。
        item->setPlaybackState(true, true, 0, 1000);
        QVERIFY(scene.contentRevision() > afterDocument);
        const quint64 afterStart = scene.contentRevision();

        // 画面可见时的位置 tick 不改变卡面像素（位置归浮层控制条），不推 rev。
        item->setPlaybackState(true, true, 250, 1000);
        QCOMPARE(scene.contentRevision(), afterStart);

        // 停播又回到卡面续播点：推 rev。
        item->setPlaybackState(false, false, 250, 1000);
        QVERIFY(scene.contentRevision() > afterStart);
    }
};

} // namespace jiwei

QTEST_MAIN(jiwei::BoardSceneContentBoundsTest)
#include "BoardSceneContentBoundsTest.moc"
