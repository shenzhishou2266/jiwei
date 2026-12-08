// 附件存取模块（`windows/AttachmentStore.h`）的接缝测试。
//
// 它守的是三条**静默**错误：
//   - 路径形状判错：绝对路径被拼在数据目录后面（`数据目录/C:/x.png`），文件明明在却打不开；
//   - 落盘位置判错：图片没有落在 `images/` 下，条目里写的相对路径与磁盘上的位置对不上；
//   - 从 MIME 里捞错：把 `https://` 当成本地文件，或者位图与本地文件两条路只走了一条。
//
// 这些都不会抛异常，只会在界面上表现成"图片是空的""点了没反应"。所以这里直接断言
// **位置**与**值**，而不是"调用成功"。
#include "windows/AttachmentStore.h"

#include <QFileInfo>
#include <QImage>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

using namespace jiwei;
using namespace jiwei::attachment_store;

class AttachmentStoreTest : public QObject
{
    Q_OBJECT

private slots:
    /// 绝对路径**原样返回**：路径形状的判据在核心，这里只验证没有二次拼接。
    void attachmentFullPathKeepsAbsolutePaths()
    {
        const QString absolute = QStringLiteral("C:/pictures/report.png");
        QCOMPARE(attachmentFullPath(QStringLiteral("D:/data"), absolute), absolute);
    }

    /// 相对路径相对**数据目录**解析（自产附件住 `images/`、`recordings/`）。
    void attachmentFullPathResolvesRelativeAgainstDataDirectory()
    {
        QCOMPARE(attachmentFullPath(QStringLiteral("D:/data"), QStringLiteral("images/a.png")),
                 QStringLiteral("D:/data/images/a.png"));
        // `../outside/x.png` 的形状仍是相对，位置也仍是"数据目录 + 这段"：
        // 它是不是引用、能不能删是**来源**那一侧的事，与位置无关（ADR-0032 / 票 08）。
        QCOMPARE(attachmentFullPath(QStringLiteral("D:/data"), QStringLiteral("../outside/x.png")),
                 QStringLiteral("D:/data/../outside/x.png"));
    }

    /// `dataFileFullPath` 只做拼接：不判绝对、不归一化——调用方按需选择。
    void dataFileFullPathAlwaysJoins()
    {
        QCOMPARE(dataFileFullPath(QStringLiteral("D:/data"), QStringLiteral("recordings/a.m4a")),
                 QStringLiteral("D:/data/recordings/a.m4a"));
        QCOMPARE(dataFileFullPath(QStringLiteral("D:/data"), QStringLiteral("C:/x.png")),
                 QStringLiteral("D:/data/C:/x.png"));
    }

    /// 落盘：写到 `<数据目录>/images/`，返回的**相对路径**必须能指回那个文件。
    void saveImageWritesUnderImagesAndReturnsRelativePath()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());

        QImage image(8, 6, QImage::Format_ARGB32);
        image.fill(Qt::red);
        const QString relative = saveImage(image, temp.path());

        QVERIFY2(relative.startsWith(QStringLiteral("images/")), qPrintable(relative));
        QVERIFY(relative.endsWith(QStringLiteral(".png")));

        const QString absolute = attachmentFullPath(temp.path(), relative);
        QVERIFY2(QFileInfo::exists(absolute), qPrintable(absolute));

        const QImage written(absolute);
        QCOMPARE(written.size(), QSize(8, 6));
        QCOMPARE(written.pixelColor(0, 0), QColor(Qt::red));
    }

    /// 写不进去（空位图 / 位图非法）时返回空串：调用方据此保住待存列表，不写坏附件。
    void saveImageRejectsNullOrUnwritableBitmap()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(saveImage(QImage(), temp.path()).isEmpty());
    }

    /// 图片小图按框解（只缩不放）：400x300 → 180x120 框内是 160x120；原图仍能按全尺寸解。
    void loadImagePreviewFitsBoxAndOriginalKeepsFullSize()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString path = temp.filePath(QStringLiteral("large.png"));
        QImage image(400, 300, QImage::Format_ARGB32);
        image.fill(QColor(0x10, 0xB9, 0x81));
        QVERIFY(image.save(path, "PNG"));

        QCOMPARE(imageHeaderSize(path), QSize(400, 300));
        const QImage preview = loadImagePreview(path, QSize(180, 120));
        QCOMPARE(preview.size(), QSize(160, 120));
        const QImage original = loadImageOriginal(path);
        QCOMPARE(original.size(), QSize(400, 300));

        // 比框小的图不放大
        const QString small = temp.filePath(QStringLiteral("small.png"));
        QImage smallImage(64, 48, QImage::Format_ARGB32);
        smallImage.fill(Qt::red);
        QVERIFY(smallImage.save(small, "PNG"));
        QCOMPARE(loadImagePreview(small, QSize(180, 120)).size(), QSize(64, 48));

        // 文件不在 / 头读不出：无效尺寸 + 空位图（调用方据此拒绝，不崩）
        QVERIFY(!imageHeaderSize(temp.filePath(QStringLiteral("nope.png"))).isValid());
        QVERIFY(loadImagePreview(temp.filePath(QStringLiteral("nope.png")), QSize(180, 120)).isNull());
        QVERIFY(loadImageOriginal(temp.filePath(QStringLiteral("nope.png"))).isNull());
    }

    /// 读回：相对路径按数据目录解析；文件不在时是**空位图**，不是错误。
    void loadAttachmentImageReadsRelativeAndMissing()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QImage image(12, 4, QImage::Format_ARGB32);
        image.fill(Qt::blue);
        const QString relative = saveImage(image, temp.path());

        const QImage loaded = loadAttachmentImage(temp.path(), relative);
        QCOMPARE(loaded.size(), QSize(12, 4));

        const QImage missing = loadAttachmentImage(temp.path(), QStringLiteral("images/nope.png"));
        QVERIFY(missing.isNull());
    }

    /// MIME：只收本地文件 URL（http 之类给空串，不能当成附件路径）。
    void localFilesFromMimeKeepsOnlyLocalUrls()
    {
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(QStringLiteral("C:/a.docx")),
                      QUrl(QStringLiteral("https://example.com/b.png")),
                      QUrl::fromLocalFile(QStringLiteral("C:/dir"))});

        const QStringList files = localFilesFromMime(&mime);
        QCOMPARE(files.size(), 2);
        QCOMPARE(files.at(0), QStringLiteral("C:/a.docx"));
        QCOMPARE(files.at(1), QStringLiteral("C:/dir"));
        QVERIFY(localFilesFromMime(nullptr).isEmpty());
    }

    /// 位图优先：MIME 同时带位图与文件 URL 时，位图那条路先返回（与粘贴顺序一致）。
    void imagesFromMimePrefersBitmap()
    {
        QMimeData mime;
        QImage bitmap(3, 2, QImage::Format_ARGB32);
        bitmap.fill(Qt::green);
        mime.setImageData(bitmap);
        mime.setUrls({QUrl::fromLocalFile(QStringLiteral("C:/a.png"))});

        const QList<QImage> images = imagesFromMime(&mime);
        QCOMPARE(images.size(), 1);
        QCOMPARE(images.constFirst().size(), QSize(3, 2));
        QCOMPARE(images.constFirst().pixelColor(0, 0), QColor(Qt::green));
        QVERIFY(imagesFromMime(nullptr).isEmpty());
    }
};

QTEST_APPLESS_MAIN(AttachmentStoreTest)

#include "AttachmentStoreTest.moc"
