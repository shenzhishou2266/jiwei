// `thumbnail_widgets::VideoThumb` 的**异步抽帧档**（架构审查候选 3 / ADR-0084）。
//
// 这一条钉住两件事，都是"绘制函数里不再有解码器"的直接判据：
//
//   1. **第一次绘制只发请求、不等帧**：`grab()` 立刻返回，画的是"图标 + 时长"占位
//      （时长来自容器头）；帧由异步来源稍后交回，属性变真、下一次绘制才画 pixmap。
//   2. **控件销毁会取消那一笔请求**：行退役 / 卡片重建时，回调不能再碰已经没了的控件。
//
// 假来源是注入的（`video_thumbs::AsyncFrameLoader`），所以这里不必链真解码器，也不必等
// 3 秒的时限——与 `VideoThumbnailMemoTest` 注入假 `Decoder` 同一条做法。
#include "windows/ThumbnailWidgets.h"
#include "windows/video_thumb_paint.h"

#include <QElapsedTimer>
#include <QImage>
#include <QPushButton>
#include <QSize>
#include <QtTest>

using namespace jiwei;

class VideoThumbnailAsyncTest : public QObject
{
    Q_OBJECT

private slots:
    /// 第一次绘制：只发请求、画占位，绝不等解码器。
    void firstPaintRequestsWithoutWaiting()
    {
        QImage deliveredFrame(64, 36, QImage::Format_RGB32);
        deliveredFrame.fill(Qt::red);
        video_thumbs::FrameReady deliver;
        bool requested = false;
        video_thumbs::AsyncFrameLoader loader = [&](video_thumbs::FrameReady ready) {
            requested = true;
            deliver = std::move(ready);
            return video_thumbs::FrameCancel{}; // 这个假来源立刻"排上了"，没有可取消的
        };

        thumbnail_widgets::VideoThumb thumb(QSize(160, 90), 6000, loader, ThemeColor::HoverColor);
        QElapsedTimer timer;
        timer.start();
        thumb.grab(); // 第一次绘制：只发请求
        const qint64 paintMicros = timer.nsecsElapsed() / 1000;

        QVERIFY2(requested, "第一次绘制必须发出取帧请求");
        QVERIFY2(paintMicros < 100000, "paintEvent 不得等解码器（这里给 100ms 余量）");
        QVERIFY2(!thumb.property("jiweiVideoFrameOk").toBool(), "帧还没回来时画的是占位");
        QCOMPARE(thumb.property("jiweiVideoBadge").toString(), QStringLiteral("0:06"));
        QCOMPARE(thumb.property("jiweiVideoDurationMs").toLongLong(), qint64(6000));

        QVERIFY(deliver != nullptr);
        video_thumbs::VideoThumbnail thumbnail;
        thumbnail.frame = deliveredFrame;
        thumbnail.durationMs = 6000;
        thumbnail.skipReason = video_thumbs::SkipReason::Ok;
        deliver(thumbnail); // 抽帧线程的结果回来了（测试线程上模拟同一条回调）
        QVERIFY2(thumb.property("jiweiVideoFrameOk").toBool(), "帧回来之后属性变真");
        QCOMPARE(thumb.property("jiweiVideoSkipReason").toString(), QStringLiteral("ok"));
        thumb.grab(); // 下一帧画 pixmap
        QVERIFY(thumb.property("jiweiVideoFrameOk").toBool());
    }

    /// `displaySize` 读不出时用固定 16:9 兜底盒：帧回来**不改控件尺寸**（列表不重排）。
    void fallbackBodyKeepsItsSizeWhenFrameArrives()
    {
        const QSize fallback = video_thumb_paint::videoThumbFallbackBody(QSize(180, 120));
        QCOMPARE(fallback, QSize(180, 101));
        video_thumbs::FrameReady deliver;
        video_thumbs::AsyncFrameLoader loader = [&](video_thumbs::FrameReady ready) {
            deliver = std::move(ready);
            return video_thumbs::FrameCancel{};
        };
        thumbnail_widgets::VideoThumb thumb(fallback, -1, loader, ThemeColor::HoverColor);
        const QSize before = thumb.size();
        QCOMPARE(thumb.property("jiweiVideoSkipReason").toString(), QStringLiteral("pending"));
        thumb.grab();

        QImage frame(640, 480, QImage::Format_RGB32); // 4:3：与兜底盒比例不同
        frame.fill(Qt::green);
        video_thumbs::VideoThumbnail thumbnail;
        thumbnail.frame = frame;
        thumbnail.durationMs = 3000;
        deliver(thumbnail);

        QCOMPARE(thumb.size(), before); // 盒子不因帧的比例变化
        QCOMPARE(thumb.property("jiweiVideoBadge").toString(), QStringLiteral("0:03"));
    }

    /// 抽不出帧也把结论交回来（`failed`），控件照旧保持兜底尺寸。
    void failedResultReportsSkipReason()
    {
        video_thumbs::FrameReady deliver;
        video_thumbs::AsyncFrameLoader loader = [&](video_thumbs::FrameReady ready) {
            deliver = std::move(ready);
            return video_thumbs::FrameCancel{};
        };
        thumbnail_widgets::VideoThumb thumb(QSize(160, 90), 3000, loader, ThemeColor::HoverColor);
        thumb.grab();
        video_thumbs::VideoThumbnail failed;
        failed.skipReason = video_thumbs::SkipReason::Failed;
        failed.durationMs = 3000;
        deliver(failed);
        QVERIFY(!thumb.property("jiweiVideoFrameOk").toBool());
        QCOMPARE(thumb.property("jiweiVideoSkipReason").toString(), QStringLiteral("failed"));
    }

    /// 可删档（编辑卡 / 待存预览）的异步档（实现票 03）：`sync=0`、先画占位、挂得上 ×；
    /// 条目被移除时调 `cancelPendingFrame()` 当场摘掉还没送达的请求。
    void removableThumbUsesAsyncAndCancelsOnRemoval()
    {
        bool cancelled = false;
        video_thumbs::FrameReady deliver;
        video_thumbs::AsyncFrameLoader loader = [&](video_thumbs::FrameReady ready) {
            deliver = std::move(ready);
            return video_thumbs::FrameCancel([&cancelled]() { cancelled = true; });
        };

        thumbnail_widgets::VideoThumb thumb(QSize(160, 90), 4000, loader, ThemeColor::Gray100);
        thumb.enableRemoveButton(24, 3, 16);
        QCOMPARE(thumb.property("jiweiVideoSync").toBool(), false);
        QCOMPARE(thumb.property("jiweiVideoBadge").toString(), QStringLiteral("0:04"));
        QVERIFY2(thumb.findChild<QPushButton *>() != nullptr, "可删档那一格要有 ×");
        QCOMPARE(thumb.size(), QSize(160, 90)); // 16:9 占位盒

        thumb.grab(); // 第一次绘制：只发请求、画占位
        QVERIFY(deliver != nullptr);
        QVERIFY(!cancelled);
        QCOMPARE(thumb.property("jiweiVideoFrameOk").toBool(), false);

        // 移除/取消这一项：不等析构，当场摘掉请求。
        thumb.cancelPendingFrame();
        QVERIFY2(cancelled, "移除时要把还没送达的取帧请求摘掉");
    }

    /// 控件销毁：把还没送达的请求从队列里摘掉（回调里捕获的是 QPointer，但取消也必须有）。
    void destructionCancelsThePendingFrame()
    {
        bool cancelled = false;
        video_thumbs::FrameReady deliver;
        video_thumbs::AsyncFrameLoader loader = [&](video_thumbs::FrameReady ready) {
            deliver = std::move(ready);
            return video_thumbs::FrameCancel([&cancelled]() { cancelled = true; });
        };
        {
            thumbnail_widgets::VideoThumb thumb(QSize(160, 90), 6000, loader,
                                              ThemeColor::HoverColor);
            thumb.grab();
            QVERIFY(deliver != nullptr);
            QVERIFY(!cancelled);
        }
        QVERIFY2(cancelled, "析构必须把还没送达的请求摘掉");
    }
};

QTEST_MAIN(VideoThumbnailAsyncTest)
#include "VideoThumbnailAsyncTest.moc"
