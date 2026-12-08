// 图片查看窗显示预算（`windows/ImageViewerSizing.h`，架构审查候选 6）的测试。
//
// 这一层守的是**查看窗只留一份显示位图**这件事的前提：同一张 24MP 原图无论从路径入口还是
// 内存位图入口进来，都要先缩到同一个长边预算、宽高比不变、只缩不放；读不出来时要说得出
// "没有图"（调用方据此不打开空窗）。
//
// 解码那一半直接在真 PNG 上验：图片解码在 QtGui 里（不是 QtMultimedia），与
// ImageThumbnailMemoTest 同一条做法——写真文件、问这一层，不需要注入假设备。
#include "windows/ImageViewerSizing.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QSize>
#include <QVector>
#include <QtTest>

#include <cmath>

using namespace jiwei;

namespace
{

QString makeTempDir(const QString &tag)
{
    const QString dir = QDir::tempPath() + QStringLiteral("/jiwei-viewer-sizing-") + tag;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    return dir;
}

QString writePng(const QString &dir, const QString &name, const QSize &size)
{
    const QString path = dir + QLatin1Char('/') + name;
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::red);
    if (!image.save(path, "PNG")) {
        return QString();
    }
    return path;
}

} // namespace

class ImageViewerSizingTest : public QObject
{
    Q_OBJECT

private slots:
    /// 大图按**长边**缩到预算：横图/竖图/正方形/预算整除四条都覆盖，宽高比保持不变。
    void largeImageShrinksToLongEdgeBudget()
    {
        struct Case
        {
            QSize source;
            QSize expected;
        };
        const QVector<Case> cases = {
            {QSize(6000, 4000), QSize(2560, 1707)}, // 24MP：长边钳到预算，短边等比
            {QSize(4000, 6000), QSize(1707, 2560)}, // 竖图：仍是长边钳
            {QSize(6000, 6000), QSize(2560, 2560)}, // 正方形
            {QSize(5120, 2880), QSize(2560, 1440)}, // 整除：不因取整多出 1 像素
        };
        for (const Case &item : cases) {
            const QSize result = image_viewer_sizing::boundedSize(item.source);
            QCOMPARE(result, item.expected);
            QCOMPARE(qMax(result.width(), result.height()),
                     image_viewer_sizing::kDisplayMaxSide);
            const double sourceRatio = double(item.source.width()) / item.source.height();
            const double resultRatio = double(result.width()) / result.height();
            QVERIFY2(std::abs(sourceRatio - resultRatio) < 0.001,
                     qPrintable(QStringLiteral("%1x%2 → %3x%4 的宽高比变了")
                                    .arg(item.source.width())
                                    .arg(item.source.height())
                                    .arg(result.width())
                                    .arg(result.height())));
        }
    }

    /// 预算内的小图原样返回（**只缩不放**），含 1x1 与正好等于预算。
    void smallImageStaysAsItIs()
    {
        const QVector<QSize> sizes = {QSize(800, 600), QSize(2560, 1440), QSize(1, 1),
                                      QSize(120, 80)};
        for (const QSize &size : sizes) {
            QCOMPARE(image_viewer_sizing::boundedSize(size), size);
        }
    }

    /// 无效尺寸 / 非正预算 → 空 QSize（调用方据此不建窗口，而不是拿一个 0x0 去解码）。
    void invalidSizesReturnEmpty()
    {
        QVERIFY(image_viewer_sizing::boundedSize(QSize()).isEmpty());
        QVERIFY(image_viewer_sizing::boundedSize(QSize(0, 100)).isEmpty());
        QVERIFY(image_viewer_sizing::boundedSize(QSize(100, 0)).isEmpty());
        QVERIFY(image_viewer_sizing::boundedSize(QSize(-1, 100)).isEmpty());
        QVERIFY(image_viewer_sizing::boundedSize(QSize(100, -1)).isEmpty());
        QVERIFY(image_viewer_sizing::boundedSize(QSize(4000, 3000), 0).isEmpty());
        QVERIFY(image_viewer_sizing::boundedSize(QSize(4000, 3000), -1).isEmpty());
    }

    /// 极端长宽比不能把短边取整成 0（那会得到一张无效位图）。
    void extremeAspectNeverCollapsesToZero()
    {
        QCOMPARE(image_viewer_sizing::boundedSize(QSize(100000, 1)), QSize(2560, 1));
        QCOMPARE(image_viewer_sizing::boundedSize(QSize(1, 100000)), QSize(1, 2560));
    }

    /// 路径入口：先按文件头算目标尺寸再解码，**不先解全图**；解出来的就是预算内那一张。
    void pathDecodeHonoursTheBudget()
    {
        const QString dir = makeTempDir(QStringLiteral("decode"));
        const QString path = writePng(dir, QStringLiteral("big.png"), QSize(400, 300));
        QVERIFY(!path.isEmpty());

        const QImage small = image_viewer_sizing::loadBounded(path, 100);
        QVERIFY(!small.isNull());
        QCOMPARE(small.size(), QSize(100, 75));

        // 比预算小：原样解出来，不放大
        const QImage full = image_viewer_sizing::loadBounded(path, 1000);
        QVERIFY(!full.isNull());
        QCOMPARE(full.size(), QSize(400, 300));

        QDir(dir).removeRecursively();
    }

    /// 文件不在 / 内容坏了：两条入口都说得出"没有图"。
    void unreadableFilesReturnEmpty()
    {
        const QString dir = makeTempDir(QStringLiteral("bad"));
        const QString broken = dir + QStringLiteral("/broken.png");
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a png");
        file.close();

        QVERIFY(image_viewer_sizing::loadBounded(broken).isNull());
        QVERIFY(image_viewer_sizing::loadOriginal(broken).isNull());
        QVERIFY(image_viewer_sizing::loadBounded(dir + QStringLiteral("/missing.png")).isNull());
        QVERIFY(image_viewer_sizing::loadBounded(QString()).isNull());
        QVERIFY(image_viewer_sizing::loadOriginal(QString()).isNull());

        QDir(dir).removeRecursively();
    }

    /// "复制原图"走的是不受预算约束的那一条（只在点按时问一次）。
    void originalLoadIgnoresTheBudget()
    {
        const QString dir = makeTempDir(QStringLiteral("original"));
        const QString path = writePng(dir, QStringLiteral("big.png"), QSize(400, 300));
        QVERIFY(!path.isEmpty());
        const QImage original = image_viewer_sizing::loadOriginal(path);
        QVERIFY(!original.isNull());
        QCOMPARE(original.size(), QSize(400, 300));
        QDir(dir).removeRecursively();
    }
};

QTEST_MAIN(ImageViewerSizingTest)
#include "ImageViewerSizingTest.moc"
