// 视频抽帧的**唯一闸门**：只按容器头像素数，上限 1920×1080（决定票 03）。
//
// 这条判据是给一次真实卡死兜底的：3200×2000 / 120fps / 99 MB 的录屏在分析板上抽帧时，
// Qt Multimedia 后端把 GUI 线程一起拖住了。现在判据只看像素（文件大小不再是理由），
// 而且只在 `grabVideoThumbnail` 里问一次。判据本身是纯函数，不打开解码器。
#include "windows/VideoThumbnailPolicy.h"

#include <QSize>
#include <QTest>

using namespace jiwei;

class VideoThumbnailPolicyTest : public QObject
{
    Q_OBJECT

private slots:
    void upTo1080pIsWorthDecoding()
    {
        QVERIFY(video_thumbnail_policy::worthDecoding(QSize(1920, 1080))); // 恰好上限
        QVERIFY(video_thumbnail_policy::worthDecoding(QSize(1280, 720)));
        QVERIFY(video_thumbnail_policy::worthDecoding(QSize(640, 360)));
        // 容器头读不出尺寸（非 MP4 / 坏头 / 无视频轨）：放行，由解码器自己试。
        QVERIFY(video_thumbnail_policy::worthDecoding(QSize()));
        QVERIFY(video_thumbnail_policy::worthDecoding(QSize(-1, -1)));
    }

    void above1080pIsSkipped()
    {
        // 这次的实测样本：3200×2000、4K、2560×1440（都比 1080p 大一档）。
        QVERIFY(!video_thumbnail_policy::worthDecoding(QSize(3200, 2000)));
        QVERIFY(!video_thumbnail_policy::worthDecoding(QSize(3840, 2160)));
        QVERIFY(!video_thumbnail_policy::worthDecoding(QSize(2560, 1440)));
        // 只超一个像素也跳过：判据是面积，不是"宽或高"。
        QVERIFY(!video_thumbnail_policy::worthDecoding(QSize(1920, 1081)));
    }
};

QTEST_APPLESS_MAIN(VideoThumbnailPolicyTest)

#include "VideoThumbnailPolicyTest.moc"
