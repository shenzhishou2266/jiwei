// 附件待存管道的纯口径测试（票 12）。
//
// 它守的是**两个窗口共用同一条管道**这件事：归类、拦截、落盘、空条目判定、移除一项——这几样
// 只要有第二份实现，两个入口就会各漂各的，而漂了不会报错（快速记录窗里挂上了、存下来却没有；
// 或者"空条目判定"还按着图片数算，于是"只挂了一段语音"的记录被当成空的丢掉）。
//
// 判定与文案仍然是纯口径（事实进去、结果出来），"不纯"的那几步各只有一处：
//   - 磁盘上的事实由 `AttachmentDrop.h` 的 `fileFactsFor` 量；
//   - 抽帧由调用方注入（本测试注入一个假 provider：真解码器不进单测，规格明写）。
#include "windows/AttachmentPipeline.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>
#include <QtTest>

using namespace jiwei;
using namespace jiwei::attachment_pipeline;

namespace
{
/// 落一个**真能解码**的小 PNG（图片候选在 `pendingFromFiles` 里真的会被解一次）。
QString writePng(const QString &path, int width = 64, int height = 48)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(QColor(0x10, 0xB9, 0x81));
    image.save(path, "PNG");
    return path;
}

QString writeText(const QString &path, const QByteArray &bytes = QByteArrayLiteral("hello"))
{
    QFile out(path);
    out.open(QIODevice::WriteOnly);
    out.write(bytes);
    out.close();
    return path;
}

QStringList kindsOf(const QList<PendingAttachment> &pending)
{
    QStringList kinds;
    for (const PendingAttachment &item : pending) {
        kinds << QString::fromLatin1(attachment_kinds::kindName(item.kind));
    }
    return kinds;
}
} // namespace

class AttachmentPipelineTest : public QObject
{
    Q_OBJECT

private slots:
    /// **什么算"有内容"**（需求第 10 条）：正文非空 或 挂了附件——两样都没有才算空。
    ///
    /// 这一条错了是静默的：按"正文非空"算会把"只挂了一段语音"的记录当成空的丢掉
    /// （正是票 12 要修的那件事），按"挂了附件就算"算又会在时间线上留下空行。
    void hasAnythingToSaveNeedsTextOrAttachments()
    {
        QVERIFY(hasAnythingToSave(QStringLiteral("写了一句话"), 0));
        QVERIFY(hasAnythingToSave(QString(), 1));
        QVERIFY(!hasAnythingToSave(QString(), 0));
        // 只有空白 = 什么都没写（存下来只会在时间线上留一行看不见的东西）
        QVERIFY(!hasAnythingToSave(QStringLiteral("   \n\t "), 0));
        QVERIFY(hasAnythingToSave(QStringLiteral("   \n\t "), 1));
    }

    /// 一批文件 → 待存附件：各自归到正确类别、**顺序 = 用户给的顺序**、图片解码成位图、
    /// 引用型（视频 / 其它文件）记的是原路径。视频**不在这一步抽帧**（实现票 03：添加不该
    /// 在 UI 线程等解码器），所以预览那一项先是"图标 + 时长"占位。
    void pendingFromFilesClassifiesAndKeepsOrder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString docx = writeText(dir.filePath(QStringLiteral("会议记录.docx")));
        const QString png = writePng(dir.filePath(QStringLiteral("截图.png")));
        const QString mp4 = writeText(dir.filePath(QStringLiteral("片段.mp4")), QByteArray(2048, 'x'));
        const QString mm = writeText(dir.filePath(QStringLiteral("学习计划.mm")));

        const PickedFiles picked = pendingFromFiles({docx, png, mp4, mm});

        QCOMPARE(kindsOf(picked.pending),
                 QStringList({QStringLiteral("other"), QStringLiteral("image"),
                              QStringLiteral("video"), QStringLiteral("other")}));
        QVERIFY(picked.rejected.isEmpty());
        // 引用型那几项记的就是原路径；图片这一类记的是**来源原路径**（还没有落盘），
        // 名字就是来源文件名（与 `--debug-timeline-drop` 的报告同一条口径）。
        QStringList referenceNames;
        for (const PendingAttachment &item : picked.pending) {
            if (item.kind != AttachmentKind::kImage) {
                referenceNames << attachment_display::attachmentDisplayName(item.path);
            }
        }
        QCOMPARE(referenceNames,
                 QStringList({QStringLiteral("会议记录.docx"), QStringLiteral("片段.mp4"),
                              QStringLiteral("学习计划.mm")}));
        // 图片：只读文件头 + 占位图，**原图不解**（保存那一刻才解）；原路径记在 `path` 上，
        // 小图由工作线程解（见 `AttachmentImageLoader`）。
        const PendingAttachment &image = picked.pending.at(1);
        QVERIFY(image.image.isNull()); // 不在 UI 线程解全图
        QCOMPARE(image.path, QDir::toNativeSeparators(png));
        QCOMPARE(image.sourceSize, QSize(64, 48));
        QCOMPARE(image.preview.size(), QSize(64, 48)); // 小图不放大
        QVERIFY(!image.previewReady);                  // 还只是占位
        // 引用型：只记原路径（**不复制进数据目录**）
        QCOMPARE(picked.pending.at(2).path, QDir::toNativeSeparators(mp4));
        QCOMPARE(picked.pending.at(3).path, QDir::toNativeSeparators(mm));
        // 视频那一项**没有位图**（帧还没抽，等预览的异步档去取），也没有在添加这一刻被解码。
        QVERIFY(picked.pending.at(2).image.isNull());
    }

    /// 视频照样挂得上：这一层不再要抽帧 provider（帧由预览控件的异步档去要）。
    void pendingFromFilesWithoutThumbnailProviderStillAcceptsVideo()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString mp4 = writeText(dir.filePath(QStringLiteral("片段.mp4")), QByteArray(1024, 'x'));
        const PickedFiles picked = pendingFromFiles({mp4});
        QCOMPARE(kindsOf(picked.pending), QStringList({QStringLiteral("video")}));
        QVERIFY(picked.rejected.isEmpty());
    }

    /// 挂不上的三种情形各自有理由、**顺序 = 用户给的顺序**，收下的那些顺序也不变。
    void pendingFromFilesReportsRejectionsInOrder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString empty = writeText(dir.filePath(QStringLiteral("空的.txt")), QByteArray());
        const QString folder = dir.filePath(QStringLiteral("一个文件夹"));
        QVERIFY(QDir().mkpath(folder));
        const QString missing = dir.filePath(QStringLiteral("飞了.png"));
        const QString good = writePng(dir.filePath(QStringLiteral("好的.png")));

        const PickedFiles picked = pendingFromFiles({empty, folder, missing, good});

        QCOMPARE(kindsOf(picked.pending), QStringList({QStringLiteral("image")}));
        QStringList verdicts;
        QStringList rejectedNames;
        for (const attachment_drop::RejectedFile &file : picked.rejected) {
            verdicts << QString::fromLatin1(attachment_drop::verdictName(file.verdict));
            rejectedNames << QFileInfo(file.path).fileName();
        }
        QCOMPARE(verdicts, QStringList({QStringLiteral("empty"), QStringLiteral("directory"),
                                        QStringLiteral("missing")}));
        QCOMPARE(rejectedNames, QStringList({QStringLiteral("空的.txt"),
                                             QStringLiteral("一个文件夹"),
                                             QStringLiteral("飞了.png")}));
    }

    /// "扩展名是图片却解不开"（改名的 txt / 损坏的 png）也进被拒名单——它要真的解码一次才知道，
    /// 所以它进候选自带的事实里，与文件夹 / 空文件同一份名单、同一个顺序。
    void pendingFromFilesRejectsUndecodableImage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString broken = writeText(dir.filePath(QStringLiteral("坏掉的图片.png")),
                                        QByteArrayLiteral("这不是图片"));
        const PickedFiles picked = pendingFromFiles({broken});
        QVERIFY(picked.pending.isEmpty());
        QCOMPARE(picked.rejected.size(), 1);
        QCOMPARE(picked.rejected.first().verdict, attachment_drop::DropVerdict::UndecodableImage);
    }

    /// 待存项 → 可落盘的那份附件列表：图片**这一刻**才写进数据目录（`images/<uuid>.png`，
    /// 文件真的在、真的是 PNG），引用型与录音**一个字节都不复制**、顺序不变。
    void resolvePendingWritesImagesAndKeepsReferences()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataPath = dir.filePath(QStringLiteral("数据目录"));
        QVERIFY(QDir().mkpath(dataPath));
        const QString outside = writeText(dir.filePath(QStringLiteral("报告.docx")));

        QList<PendingAttachment> pending;
        pending << pendingImage(QImage(8, 6, QImage::Format_ARGB32));
        pending << pendingReference(AttachmentKind::kVideo, outside);
        pending << pendingReference(AttachmentKind::kOther, outside);
        pending << pendingReference(AttachmentKind::kVoice, QStringLiteral("recordings/a.m4a"));

        const QList<TimelineAttachment> stored = resolvePending(dataPath, pending);

        QCOMPARE(stored.size(), 4);
        QCOMPARE(stored.at(0).kind, AttachmentKind::kImage);
        QVERIFY(stored.at(0).path.startsWith(QStringLiteral("images/")));
        QVERIFY(stored.at(0).path.endsWith(QStringLiteral(".png")));
        const QString written = dataPath + QLatin1Char('/') + stored.at(0).path;
        QVERIFY2(QFileInfo::exists(written), qPrintable(written));
        // 图片真的是 PNG（内容层面的证据，不是"扩展名是 png"）
        QFile file(written);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.read(8), QByteArrayLiteral("\x89PNG\r\n\x1a\n"));
        file.close();
        // 引用型原样带过去
        QCOMPARE(stored.at(1).kind, AttachmentKind::kVideo);
        QCOMPARE(stored.at(1).path, outside);
        QCOMPARE(stored.at(2).path, outside);
        // 录音是自产但**早就落盘了**：相对路径原样带过去，不再写一次
        QCOMPARE(stored.at(3).kind, AttachmentKind::kVoice);
        QCOMPARE(stored.at(3).path, QStringLiteral("recordings/a.m4a"));
        // 数据目录里只多了那一张图片（引用型一个副本都没有）
        QCOMPARE(QDir(dataPath + QStringLiteral("/images")).entryList(QDir::Files).size(), 1);
        QCOMPARE(QDir(dataPath).entryList(QDir::Files), QStringList()); // 根下不落任何文件
    }

    /// 位图为空的图片项跳过，但**不能静默**：失败名单里要有它，调用方据此保留待存列表并提示。
    void resolvePendingSkipsEmptyBitmapButReportsIt()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QList<PendingAttachment> pending;
        pending << pendingImage(QImage()); // 解不开的图（理论上进不来，这里兜底）
        const ResolveResult result = resolvePendingDetailed(dir.path(), pending);
        QVERIFY(result.attachments.isEmpty());
        QCOMPARE(result.failedImages.size(), 1);
        QVERIFY(result.writtenImages.isEmpty());
    }

    /// **磁盘图片是懒解码**：挂上来时不解原图；保存那一刻才解、才写 PNG。
    void resolvePendingLoadsFileImageAtSaveTime()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataPath = dir.filePath(QStringLiteral("数据目录"));
        QVERIFY(QDir().mkpath(dataPath));
        const QString png = writePng(dir.filePath(QStringLiteral("大图.png")), 400, 300);

        const PickedFiles picked = pendingFromFiles({png});
        QCOMPARE(picked.pending.size(), 1);
        QVERIFY(picked.pending.first().image.isNull());
        QCOMPARE(picked.pending.first().sourceSize, QSize(400, 300));

        const ResolveResult result = resolvePendingDetailed(dataPath, picked.pending);
        QVERIFY(result.failedImages.isEmpty());
        QCOMPARE(result.attachments.size(), 1);
        QCOMPARE(result.attachments.first().kind, AttachmentKind::kImage);
        QVERIFY(result.attachments.first().path.startsWith(QStringLiteral("images/")));
        QCOMPARE(result.writtenImages, QStringList{result.attachments.first().path});
        const QImage written = attachment_store::loadImageOriginal(
            attachment_store::attachmentFullPath(dataPath, result.attachments.first().path));
        QCOMPARE(written.size(), QSize(400, 300));
    }

    /// 保存中途取消（窗口关闭）：**已经写出的图片要删掉**，不能留成没人引用的孤儿。
    void resolvePendingCancelsAndCleansWrittenImages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataPath = dir.filePath(QStringLiteral("数据目录"));
        QVERIFY(QDir().mkpath(dataPath));
        const QString first = writePng(dir.filePath(QStringLiteral("一.png")));
        const QString second = writePng(dir.filePath(QStringLiteral("二.png")));
        const PickedFiles picked = pendingFromFiles({first, second});
        QCOMPARE(picked.pending.size(), 2);

        int checks = 0;
        const ResolveResult result =
            resolvePendingDetailed(dataPath, picked.pending, [&checks]() { return ++checks > 1; });
        QVERIFY(result.cancelled);
        QVERIFY(result.attachments.isEmpty());
        QVERIFY(result.writtenImages.isEmpty());
        QCOMPARE(QDir(dataPath + QStringLiteral("/images")).entryList(QDir::Files), QStringList());
    }

    /// 来源文件在保存前被删掉：**不写坏附件**，把那一项放进失败名单（调用方保留待存列表并提示）。
    void resolvePendingReportsMissingFileImage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString missing = dir.filePath(QStringLiteral("飞了.png"));
        QList<PendingAttachment> pending;
        pending << pendingImageFile(missing, QSize(64, 48));

        const ResolveResult result = resolvePendingDetailed(dir.path(), pending);
        QVERIFY(result.attachments.isEmpty());
        QCOMPARE(result.failedImages, QStringList{missing});
        QVERIFY(result.writtenImages.isEmpty());
    }

    /// 取消这一条记录时，待存项里的**录音文件**真的被丢掉；别的待存项（引用型）一个都不碰。
    void discardPendingVoiceFilesOnlyTouchesRecordings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataPath = dir.filePath(QStringLiteral("数据目录"));
        QVERIFY(QDir().mkpath(dataPath + QStringLiteral("/recordings")));
        QVERIFY(QDir().mkpath(dataPath + QStringLiteral("/images")));
        const QString voiceRelative = QStringLiteral("recordings/x.m4a");
        writeText(dataPath + QLatin1Char('/') + voiceRelative, QByteArrayLiteral("m4a"));
        const QString outside = writeText(dir.filePath(QStringLiteral("报告.docx")));

        QList<PendingAttachment> pending;
        pending << pendingReference(AttachmentKind::kVoice, voiceRelative);
        pending << pendingReference(AttachmentKind::kOther, outside);
        pending << pendingImage(QImage(4, 4, QImage::Format_ARGB32));

        discardPendingVoiceFiles(dataPath, pending);

        QVERIFY(!QFileInfo::exists(dataPath + QLatin1Char('/') + voiceRelative));
        QVERIFY(QFileInfo::exists(outside)); // 引用型住在数据目录之外，谁也不许动它
    }

    /// 移除一项待存项（票 12 清单第 6 条那条规矩对待存项的延伸）：
    ///   - 图片还没落盘 → **不问**，直接从列表里去掉；
    ///   - 引用型 → **不问**（只是从列表里摘掉，磁盘上那个文件不动）；
    ///   - 录音（自产且已落盘）→ **先问一句**：取消 = 一项都不动、文件留着；确认 = 去掉 + 删文件。
    void removePendingFromListAsksOnlyForRecordedVoice()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dataPath = dir.filePath(QStringLiteral("数据目录"));
        QVERIFY(QDir().mkpath(dataPath + QStringLiteral("/recordings")));
        const QString voiceRelative = QStringLiteral("recordings/y.m4a");
        const QString voiceFull = dataPath + QLatin1Char('/') + voiceRelative;
        writeText(voiceFull, QByteArrayLiteral("m4a"));
        const QString outside = writeText(dir.filePath(QStringLiteral("报告.docx")));

        int asked = 0;
        const auto neverConfirm = [&asked]() {
            ++asked;
            return false;
        };
        const auto alwaysConfirm = [&asked]() {
            ++asked;
            return true;
        };

        // 越界：什么都不做
        QList<PendingAttachment> pending;
        QVERIFY(!removePendingFromList(dataPath, pending, 0, alwaysConfirm));

        // 引用型：不问、不碰磁盘
        pending << pendingReference(AttachmentKind::kOther, outside);
        QVERIFY(removePendingFromList(dataPath, pending, 0, neverConfirm));
        QCOMPARE(asked, 0);
        QVERIFY(pending.isEmpty());
        QVERIFY(QFileInfo::exists(outside));

        // 录音 + 用户取消：列表与文件都不动
        pending << pendingReference(AttachmentKind::kVoice, voiceRelative);
        QVERIFY(!removePendingFromList(dataPath, pending, 0, neverConfirm));
        QCOMPARE(asked, 1);
        QCOMPARE(pending.size(), 1);
        QVERIFY(QFileInfo::exists(voiceFull));

        // 录音 + 用户确认：列表里没了，文件当场没了
        QVERIFY(removePendingFromList(dataPath, pending, 0, alwaysConfirm));
        QCOMPARE(asked, 2);
        QVERIFY(pending.isEmpty());
        QVERIFY(!QFileInfo::exists(voiceFull));

        // 图片（还没落盘）：不问
        pending << pendingImage(QImage(4, 4, QImage::Format_ARGB32));
        QVERIFY(removePendingFromList(dataPath, pending, 0, neverConfirm));
        QCOMPARE(asked, 2);
        QVERIFY(pending.isEmpty());
    }

    /// 移除之前问的那句话**只有一份字面量**（`TimelineRows.h`：待存项与已存附件、两个窗口都
    /// 读它）。这条钉住"它还是同一条口径"，别在某个窗口里又长出一份近似副本。
    void removalQuestionIsShared()
    {
        QVERIFY(selfProducedRemovalQuestion().contains(QStringLiteral("文件会一起删掉")));
        QVERIFY(removalConfirmTitle().contains(QStringLiteral("移除")));
    }
};

QTEST_APPLESS_MAIN(AttachmentPipelineTest)

#include "AttachmentPipelineTest.moc"
