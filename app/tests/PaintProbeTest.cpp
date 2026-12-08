// 探针仪表接缝（架构审查候选 06）：重绘计数只在探针里装。
//
// 为什么值得单测：`jiweiFileRowPaints` / `jiweiVideoThumbPaints` 以前在控件的构造函数里
// 就挂上、`paintEvent` 每帧 `setProperty`。生产里没有任何读者，但每一行、每一帧都在付
// 一次 QVariant 写（还多一张动态属性表）。改成"属性存在才计数"之后，生产的 `paintEvent`
// 必须**连属性都不创建**——这一条只有真画一遍才验得到，所以这里用 `grab()` 逼出真实绘制。
//
// 探针那一半也钉住：第一次读到某个控件时 `arm*Paints()` 打标记并画一次（屏幕外的行本来
// 没画过，不逼这一下 `painted=0` 是假阴性），此后每次真实绘制 +1。
#include "probes/ProbeReport.h"
#include "windows/AttachmentFileFacts.h"
#include "windows/AttachmentFileRow.h"
#include "windows/ThumbnailWidgets.h"

#include <QFile>
#include <QImage>
#include <QLabel>
#include <QTemporaryDir>
#include <QtTest>

using namespace jiwei;

namespace
{

QString makeFile(const QTemporaryDir &dir)
{
    const QString path = dir.filePath(QStringLiteral("附件.txt"));
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write("probe");
    }
    return path;
}

} // namespace

class PaintProbeTest : public QObject
{
    Q_OBJECT

private slots:
    /// 生产路径：画一次不会凭空长出一个只有探针读的计数属性。
    void fileRowDoesNotCountUntilProbeAttaches()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        attachment_file_row::AttachmentFileRow row(
            makeFile(dir), attachment_file_facts::Facts{true, 5});

        QVERIFY(!row.property("jiweiFileRowPaints").isValid());
        row.grab();
        QVERIFY2(!row.property("jiweiFileRowPaints").isValid(),
                 "生产路径的 paintEvent 不该创建 jiweiFileRowPaints");
    }

    /// 探针路径：装上之后计数从 1 开始（装上时已经逼了一次），每次绘制 +1。
    void fileRowCountsAfterProbeAttaches()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        attachment_file_row::AttachmentFileRow row(
            makeFile(dir), attachment_file_facts::Facts{true, 5});

        QCOMPARE(fileRowPaints(&row), 1); // 装 + 一次真实绘制
        row.grab();
        QCOMPARE(fileRowPaints(&row), 2);
    }

    /// 附件行的**文件事实是注入的**（架构审查候选 05）：行控件不再自己 `QFileInfo`。
    /// 这里用一个**不存在**的路径 + 注入的 `{exists=true, size=1536}`——旧实现会写 `--`，
    /// 新实现写 `1.5 KB`。屏幕上的字与点开的判定都只读这份事实。
    void fileRowRendersInjectedFactsWithoutTouchingDisk()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("磁盘上没有这个文件.docx"));
        QVERIFY(!QFileInfo::exists(path));

        attachment_file_row::AttachmentFileRow row(
            path, attachment_file_facts::present(1536));
        auto *size = row.findChild<QLabel *>(QStringLiteral("jiweiFileSize"));
        auto *missing = row.findChild<QLabel *>(QStringLiteral("jiweiFileMissing"));
        QVERIFY(size != nullptr);
        QVERIFY(missing != nullptr);
        QCOMPARE(size->text(), QStringLiteral("1.5 KB"));
        QVERIFY(missing->isHidden());
        QVERIFY(row.property("jiweiFileRowExists").toBool());

        // 点开那一支也读同一份事实：注入"在"时不会因为磁盘上没有这个文件就落进 fileMissing。
        row.debugSetSuppressSystemActions(true);
        row.debugTriggerOpen();
        QCOMPARE(row.property("jiweiFileRowFeedback").toString(),
                 QStringLiteral("noAssociatedProgram"));
    }

    /// 反向也钉住：注入"丢失"时即使磁盘上真有这个文件，行也写 `--` + "文件找不到了"，
    /// 点开走 fileMissing——证明没有在控件内部偷偷回落成 `QFileInfo::exists`。
    void fileRowTrustsInjectedMissingFactOverDisk()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = makeFile(dir);
        QVERIFY(QFileInfo::exists(path));

        attachment_file_row::AttachmentFileRow row(
            path, attachment_file_facts::missing());
        auto *size = row.findChild<QLabel *>(QStringLiteral("jiweiFileSize"));
        auto *missing = row.findChild<QLabel *>(QStringLiteral("jiweiFileMissing"));
        QVERIFY(size != nullptr);
        QVERIFY(missing != nullptr);
        QCOMPARE(size->text(), QStringLiteral("--"));
        QVERIFY(!missing->isHidden());
        QVERIFY(!row.property("jiweiFileRowExists").toBool());

        row.debugSetSuppressSystemActions(true);
        row.debugTriggerOpen();
        QCOMPARE(row.property("jiweiFileRowFeedback").toString(),
                 QStringLiteral("fileMissing"));
    }

    /// 视频缩略图同一份口径（两个构造函数都走同一个 paintEvent）。
    void videoThumbDoesNotCountUntilProbeAttaches()
    {
        QImage frame(64, 36, QImage::Format_RGB32);
        frame.fill(Qt::red);
        thumbnail_widgets::VideoThumb thumb(frame, 6000, 320, 180);

        QVERIFY(!thumb.property("jiweiVideoThumbPaints").isValid());
        thumb.grab();
        QVERIFY2(!thumb.property("jiweiVideoThumbPaints").isValid(),
                 "生产路径的 paintEvent 不该创建 jiweiVideoThumbPaints");

        QCOMPARE(videoThumbPaints(&thumb), 1);
        thumb.grab();
        QCOMPARE(videoThumbPaints(&thumb), 2);
    }
};

QTEST_MAIN(PaintProbeTest)
#include "PaintProbeTest.moc"
