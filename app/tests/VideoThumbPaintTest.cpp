// 视频缩略图**视觉原语**的测试（票 01）：兜底盒、按帧定尺寸、图标与时长角标。
//
// 为什么值得单测：这一层是时间线控件（QWidget）与分析板卡（QGraphicsItem 自绘）**唯一**
// 共用的那一份。尺寸算式漂 1 px，同一条流式布局里的图片与视频基线就会错开；兜底盒与
// 计划估高不一致，可见行精确化时容器高度会跳。所以这里钉的是口径本身，不是"再算一遍"。
#include "windows/AttachmentGeometry.h"
#include "windows/video_thumb_paint.h"

#include <QImage>
#include <QPainter>
#include <QtTest>

using namespace jiwei;

namespace
{

/// 这一块位图上有多少个像素真的被画到了（alpha > 0）。
int paintedPixels(const QImage &image)
{
    int painted = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) > 0) {
                ++painted;
            }
        }
    }
    return painted;
}

} // namespace

class VideoThumbPaintTest : public QObject
{
    Q_OBJECT

private slots:
    /// 16:9 兜底盒：宽 180 的框里高 101（不是 120），窄框按宽走；无效框仍是无效。
    void fallbackBodyIsTheSameForTimelineAndBoard()
    {
        QCOMPARE(video_thumb_paint::videoThumbFallbackBody(QSize(180, 120)), QSize(180, 101));
        QCOMPARE(video_thumb_paint::videoThumbFallbackBody(QSize(100, 100)), QSize(100, 56));
        QVERIFY(!video_thumb_paint::videoThumbFallbackBody(QSize()).isValid());

        // 计划估高（AttachmentGeometry）转调的必须是同一份算式——两处分家，行高就会跳。
        QCOMPARE(attachment_geometry::videoFallbackBody(QSize(180, 120)),
                 video_thumb_paint::videoThumbFallbackBody(QSize(180, 120)));
        QCOMPARE(attachment_geometry::videoFallbackBody(QSize(180, 96)),
                 video_thumb_paint::videoThumbFallbackBody(QSize(180, 96)));
    }

    /// 有帧时本体按比例放进框：与 `QPixmap::scaled(..., KeepAspectRatio)` 同一条规则。
    void frameBodyKeepsAspectInsideTheBox()
    {
        const QSize box(180, 120);
        QCOMPARE(video_thumb_paint::videoThumbBodyForFrame(QSize(320, 240), box), QSize(160, 120));
        QCOMPARE(video_thumb_paint::videoThumbBodyForFrame(QSize(100, 300), box), QSize(40, 120));
        QCOMPARE(video_thumb_paint::videoThumbBodyForFrame(QSize(180, 96), box), QSize(180, 96));
        QVERIFY(!video_thumb_paint::videoThumbBodyForFrame(QSize(), box).isValid());
        QVERIFY(!video_thumb_paint::videoThumbBodyForFrame(QSize(320, 240), QSize()).isValid());
    }

    /// 兜底图标真的落在给定本体里（而不是画到框外/什么都没画）。
    void fallbackIconPaintsInsideTheBody()
    {
        QImage canvas(120, 80, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        video_thumb_paint::paintVideoFallbackIcon(painter, QRect(0, 0, 120, 80));
        painter.end();

        QVERIFY(paintedPixels(canvas) > 0);
        // 本体外面一律不碰：角上四个小方块仍应是透明。
        QCOMPARE(qAlpha(canvas.pixel(0, 0)), 0);
        QCOMPARE(qAlpha(canvas.pixel(119, 0)), 0);
        QCOMPARE(qAlpha(canvas.pixel(0, 79)), 0);
        QCOMPARE(qAlpha(canvas.pixel(119, 79)), 0);
    }

    /// 时长角标画在右下角，`--:--`（时长未知）也照画；太小的本体宁可不画。
    void timeBadgeSitsInTheBottomRight()
    {
        QImage canvas(180, 120, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        {
            QPainter painter(&canvas);
            video_thumb_paint::paintMediaTimeBadge(painter, QRect(0, 0, 180, 120), 65000);
        }
        QVERIFY(paintedPixels(canvas) > 0);
        QCOMPARE(qAlpha(canvas.pixel(4, 4)), 0); // 左上角没有角标

        QImage unknown(180, 120, QImage::Format_ARGB32_Premultiplied);
        unknown.fill(Qt::transparent);
        {
            QPainter painter(&unknown);
            video_thumb_paint::paintMediaTimeBadge(painter, QRect(0, 0, 180, 120), -1);
        }
        QVERIFY(paintedPixels(unknown) > 0);

        QImage tiny(8, 8, QImage::Format_ARGB32_Premultiplied);
        tiny.fill(Qt::transparent);
        {
            QPainter painter(&tiny);
            video_thumb_paint::paintMediaTimeBadge(painter, QRect(0, 0, 8, 8), 65000);
        }
        QCOMPARE(paintedPixels(tiny), 0); // 太小：角标会把内容全挡住
    }
};

QTEST_MAIN(VideoThumbPaintTest)
#include "VideoThumbPaintTest.moc"
