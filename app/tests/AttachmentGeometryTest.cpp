// `windows/AttachmentGeometry.h` 的测试：钉住 P1-5 的三档几何与"占位盒必须保守"。
//
// 这一层的错误是**静默**的：窗口外的行少估几像素，滚动范围就会短于内容；占位盒比真实尺寸
// 矮，可见行精确化之后容器高度会跳（`--timeline-window-probe` 的 `containerH` 才会逮到）。
// 所以这里断言的是口径本身，不是"再算一遍"：
//   - `Deferred`（还没解析）一律用整盒 180x120——它是任何 `KeepAspectRatio` 本体的上界；
//   - `Known` 用真实尺寸（含只缩不放之外的那些边界）；
//   - `Unavailable`（坏视频 / mkv / avi）用固定 16:9 兜底；
//   - 几何指纹随状态与尺寸变化，用于让精确行高缓存失效。
#include "windows/AttachmentGeometry.h"

#include <QtTest>

using namespace jiwei;

class AttachmentGeometryTest : public QObject
{
    Q_OBJECT

private slots:
    /// 还没解析：图片与视频都按**保守整盒**占位（不是视频的 16:9——16:9 比 4:3 矮，
    /// 用它占位会让可见行精确化之后把容器撑高）。
    void deferredUsesTheConservativeBox()
    {
        const QSize box(180, 120);
        attachment_geometry::Item image;
        image.kind = AttachmentKind::kImage;
        image.state = attachment_geometry::State::Deferred;
        attachment_geometry::Item video = image;
        video.kind = AttachmentKind::kVideo;

        QCOMPARE(attachment_geometry::estimatedBody(image, box), box);
        QCOMPARE(attachment_geometry::estimatedBody(video, box), box);
    }

    /// 已解析：用真实本体尺寸；只缩不放这件事由来源那一层负责（这里只转发）。
    void knownUsesTheMeasuredBody()
    {
        const QSize box(180, 120);
        attachment_geometry::Item item;
        item.kind = AttachmentKind::kImage;
        item.state = attachment_geometry::State::Known;
        item.body = QSize(160, 120);
        QCOMPARE(attachment_geometry::estimatedBody(item, box), QSize(160, 120));

        item.kind = AttachmentKind::kVideo;
        item.body = QSize(180, 101);
        QCOMPARE(attachment_geometry::estimatedBody(item, box), QSize(180, 101));
    }

    /// 读不出几何（mkv / avi / 坏文件）：视频按固定 16:9 兜底，其它按整盒。
    void unavailableUsesTheFixedFallback()
    {
        const QSize box(180, 120);
        attachment_geometry::Item video;
        video.kind = AttachmentKind::kVideo;
        video.state = attachment_geometry::State::Unavailable;
        QCOMPARE(attachment_geometry::estimatedBody(video, box), QSize(180, 101));

        attachment_geometry::Item image = video;
        image.kind = AttachmentKind::kImage;
        QCOMPARE(attachment_geometry::estimatedBody(image, box), box);
    }

    /// 指纹：状态、类别、宽高任一变化都要变；同一组输入必须稳定。
    void signatureTracksGeometryChanges()
    {
        attachment_geometry::Item item;
        item.kind = AttachmentKind::kVideo;
        item.state = attachment_geometry::State::Deferred;
        const QList<attachment_geometry::Item> deferred{item};
        const auto deferredHash = attachment_geometry::signature(deferred);
        QCOMPARE(attachment_geometry::signature(deferred), deferredHash);

        attachment_geometry::Item known = item;
        known.state = attachment_geometry::State::Known;
        known.body = QSize(160, 120);
        const auto knownHash = attachment_geometry::signature({known});
        QVERIFY(knownHash != deferredHash);

        attachment_geometry::Item resized = known;
        resized.body = QSize(180, 101);
        QVERIFY(attachment_geometry::signature({resized}) != knownHash);

        attachment_geometry::Item unavailable = item;
        unavailable.state = attachment_geometry::State::Unavailable;
        QVERIFY(attachment_geometry::signature({unavailable}) != deferredHash);

        // 空计划的指纹也是一个稳定值（缓存比较用它，不特殊处理）。
        QCOMPARE(attachment_geometry::signature({}), attachment_geometry::signature({}));
    }

    /// 兜底盒与卡片的 `VideoThumb` 同一算式：宽 180、16:9 取整后 101；窄盒仍按宽走。
    void fallbackBodyMatchesTheCardFormula()
    {
        QCOMPARE(attachment_geometry::videoFallbackBody(QSize(180, 120)), QSize(180, 101));
        QCOMPARE(attachment_geometry::videoFallbackBody(QSize(100, 100)), QSize(100, 56));
        QVERIFY(!attachment_geometry::videoFallbackBody(QSize()).isValid());
    }
};

QTEST_MAIN(AttachmentGeometryTest)
#include "AttachmentGeometryTest.moc"
