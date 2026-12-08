// 停播 / 切走的视频卡面：优先画“最后看到的那一帧”（poster），而不是最初的抽帧缩略图。
//
// 这张图不是装饰：用户切去另一个视频时，原来那张卡必须停在自己停下的画面上；
// 只画缩略图会让人以为“切走就重置了”。这里直接把 poster 染成纯红，画一遍卡面后
// 在媒体本体里取样——只要回落到抽帧 / 兜底图标，这个像素就不可能是红。
#include "data/TimelineAttachments.h"
#include "windows/BoardCardItem.h"
#include "windows/BoardScene.h"
#include "windows/BoardView.h"
#include "windows/MediaCaches.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsView>
#include <QImage>
#include <QPainter>
#include <QSignalSpy>
#include <QStyleOptionGraphicsItem>
#include <QTemporaryDir>
#include <QTest>

#include <functional>

namespace jiwei
{
namespace
{

BoardCard videoCard()
{
    BoardCard card;
    card.id = QStringLiteral("video");
    card.kind = BoardCardKind::Attachment;
    card.sourceKind = AttachmentKind::kVideo;
    card.sourcePath = QStringLiteral("videos/a.mp4");
    card.snapshot.title = QStringLiteral("a.mp4");
    card.snapshot.meta = QStringLiteral("视频 · 0:04");
    card.rect = QRectF(0, 0, 220, 120);
    return card;
}

BoardCard imageCard(const QString &absolutePath)
{
    BoardCard card;
    card.id = QStringLiteral("image");
    card.kind = BoardCardKind::Attachment;
    card.sourceKind = AttachmentKind::kImage;
    card.sourcePath = absolutePath;
    card.sourceState = BoardSourceState::Live;
    card.snapshot.title = QStringLiteral("photo.png");
    card.rect = QRectF(0, 0, 220, 160);
    return card;
}

BoardCard otherFileCard(const QString &absolutePath)
{
    BoardCard card;
    card.id = QStringLiteral("other");
    card.kind = BoardCardKind::Attachment;
    card.sourceKind = AttachmentKind::kOther;
    card.sourcePath = absolutePath;
    card.sourceState = BoardSourceState::Live;
    card.snapshot.title = QStringLiteral("notes.md");
    card.snapshot.meta = QStringLiteral("附件");
    card.rect = QRectF(0, 0, 220, 120);
    return card;
}

QString writePng(const QString &dir, const QSize &size)
{
    const QString path = dir + QStringLiteral("/photo.png");
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::blue);
    return image.save(path, "PNG") ? path : QString();
}

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeoutMs) {
        QTest::qWait(5);
    }
    return predicate();
}

} // namespace

class BoardCardPosterTest : public QObject
{
    Q_OBJECT

private slots:
    void posterFrameIsPaintedOnTheCard()
    {
        BoardCardItem item(videoCard(), nullptr, QString());
        QImage poster(320, 180, QImage::Format_ARGB32_Premultiplied);
        poster.fill(Qt::red);
        item.setLastVideoFrame(poster, 1200);
        QVERIFY(item.hasLastVideoFrame());

        const QRectF body = item.thumbnailBodyRect();
        const QSize canvasSize = item.boundingRect().size().toSize();
        QImage canvas(canvasSize, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        item.paint(&painter, nullptr, nullptr);
        painter.end();

        // 避开正中播放三角、右上时长角标与底部续播线：取本体右侧偏中的一点。
        const QPoint sample(int(body.left() + body.width() * 0.72),
                            int(body.center().y()));
        QVERIFY(canvas.rect().contains(sample));
        const QColor pixel = canvas.pixelColor(sample);
        QVERIFY2(pixel.red() > 180 && pixel.green() < 80 && pixel.blue() < 80,
                 qPrintable(QStringLiteral("poster pixel=%1,%2,%3")
                                .arg(pixel.red())
                                .arg(pixel.green())
                                .arg(pixel.blue())));
    }

    void playButtonSitsInTheCornerNotOverTheCentre()
    {
        // 暂停/切走时用户常常是在看这一帧：播放钮只占右上角一小块，不许压住画面正中。
        BoardCardItem item(videoCard(), nullptr, QString());
        const QRectF body = item.thumbnailBodyRect();
        const QRectF play = item.debugVideoPlayButtonRect();
        QVERIFY(body.contains(play));
        QVERIFY(play.center().x() > body.center().x());
        QVERIFY(play.center().y() < body.center().y());
        QVERIFY(play.width() <= body.width() * 0.30);
        QVERIFY(!play.contains(body.center()));
    }

    /// 候选 09：图片卡第一次绘制**只发异步请求**，不在 paint 里同步解码；帧回来后下一帧
    /// 才画出来。判据直接读 `ImageThumbnailMemo` 的同步/异步计数。
    void imageThumbnailIsRequestedNotDecodedWhilePainting()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writePng(dir.path(), QSize(1200, 800));
        QVERIFY(!path.isEmpty());

        MediaCaches caches;
        BoardCardItem item(imageCard(path), &caches, QString());
        QImage canvas(item.boundingRect().size().toSize(), QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        item.paint(&painter, nullptr, nullptr);
        painter.end();

        QCOMPARE(caches.images.syncDecodes(), 0);
        QCOMPARE(caches.images.requestedCount(), 1);
        QVERIFY2(waitUntil([&]() { return !caches.images.busy(); }),
                 "异步解码没有收尾");
        QCOMPARE(caches.images.decodes(), 1);
        QCOMPARE(caches.images.entryCount(), 1);

        // 下一帧：帧已经装进卡面（取本体中心，图片是纯蓝）。
        QImage second(canvas.size(), QImage::Format_ARGB32_Premultiplied);
        second.fill(Qt::transparent);
        QPainter secondPainter(&second);
        item.paint(&secondPainter, nullptr, nullptr);
        secondPainter.end();
        const QPoint sample = item.thumbnailBodyRect().center().toPoint();
        QVERIFY(second.rect().contains(sample));
        const QColor pixel = second.pixelColor(sample);
        QVERIFY2(pixel.blue() > 180 && pixel.red() < 80 && pixel.green() < 80,
                 qPrintable(QStringLiteral("thumbnail pixel=%1,%2,%3")
                                .arg(pixel.red())
                                .arg(pixel.green())
                                .arg(pixel.blue())));
    }

    /// 图片卡双击要能打开原图：走与右键「查看原图」同一个 `openRequested` 信号。
    void imageCardDoubleClickRequestsTheOriginal()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writePng(dir.path(), QSize(640, 480));
        QVERIFY(!path.isEmpty());

        BoardCard card = imageCard(path);
        BoardDocument document;
        document.cards = {card};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(480, 360);
        view.show();
        QTest::qWait(20);
        view.centerOn(card.rect.center());

        BoardCardItem *item = scene.cardItem(card.id);
        QVERIFY(item != nullptr);
        QSignalSpy openSpy(item, &BoardCardItem::openRequested);
        const QPoint at = view.mapFromScene(item->sceneBoundingRect().center());
        QTest::mouseDClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, at);
        QCOMPARE(openSpy.count(), 1);
    }

    /// 其它格式的附件双击也要打开（与时间线里那一行一致）：走 `openRequested`。
    void otherFileCardDoubleClickRequestsOpen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/notes.md");
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("# note\n");
        }

        BoardCard card = otherFileCard(path);
        BoardDocument document;
        document.cards = {card};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(480, 360);
        view.show();
        QTest::qWait(20);
        view.centerOn(card.rect.center());

        BoardCardItem *item = scene.cardItem(card.id);
        QVERIFY(item != nullptr);
        QSignalSpy openSpy(item, &BoardCardItem::openRequested);
        const QPoint at = view.mapFromScene(item->sceneBoundingRect().center());
        QTest::mouseDClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, at);
        QCOMPARE(openSpy.count(), 1);
    }

    /// 25% 全览的“只画色块”档也必须保留圆角：角落不能是卡片底色/方角。
    void lowZoomCardStillHasRoundedCorners()
    {
        BoardCard card;
        card.id = QStringLiteral("note");
        card.kind = BoardCardKind::Note;
        card.rect = QRectF(0, 0, 220, 80);
        card.fixedSize = true;
        card.text = QStringLiteral("正文");
        BoardCardItem item(card, nullptr, QString());

        const QSize size = item.boundingRect().size().toSize();
        QImage canvas(size, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        painter.scale(0.25, 0.25);
        QStyleOptionGraphicsItem option;
        item.paint(&painter, &option, nullptr);
        painter.end();

        QVERIFY2(canvas.pixelColor(0, 0).alpha() < 128,
                 "25% 卡片的左上角应当被圆角切掉");
        QVERIFY2(canvas.pixelColor(qRound(110 * 0.25), qRound(40 * 0.25)).alpha() > 200,
                 "卡面中心仍应是不透明底色");
    }

    /// 卡片销毁时取消在途图片请求：结果回来也不会回填已析构的 item（回调捕获 QPointer）。
    void destroyingCardCancelsPendingImageDecode()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writePng(dir.path(), QSize(3200, 2400));
        QVERIFY(!path.isEmpty());

        MediaCaches caches;
        {
            BoardCardItem item(imageCard(path), &caches, QString());
            QImage canvas(item.boundingRect().size().toSize(),
                          QImage::Format_ARGB32_Premultiplied);
            canvas.fill(Qt::transparent);
            QPainter painter(&canvas);
            item.paint(&painter, nullptr, nullptr);
            painter.end();
            QCOMPARE(caches.images.requestedCount(), 1);
        }
        QCOMPARE(caches.images.cancelledCount(), 1);
        QVERIFY(waitUntil([&]() { return !caches.images.busy(); }));
    }
};

} // namespace jiwei

QTEST_MAIN(jiwei::BoardCardPosterTest)
#include "BoardCardPosterTest.moc"
