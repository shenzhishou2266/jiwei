// **附件待存管道**（票 12）：一批文件（或一张位图）从"用户手上"到"能落盘的那份附件列表"
// 之间的全部口径，收在一个模块里。
//
// 为什么要有它：这条路上原本只有**一个**入口（时间线的"添加"面板与行内编辑卡共用窗口里那几段
// 私有方法），票 12 把快速记录窗也接进来——而快速记录窗接进来的方式有两种：抄一份（本仓反复
// 踩过的"同一口径两份实现"，两种呈现会各漂各的），或者共用同一份。这里选后者，于是：
//
//   - **归类**（扩展名 → 图片 / 视频 / 其它文件）只有 `attachment_kinds::kindForPath` 一处；
//   - **挂不挂得上**只有 `attachment_drop` 那一份判定（文件夹 / 零字节 / 读不了 / 不在 / 解不开）；
//   - **落盘**只有一处（图片在这一刻才写进数据目录 `images/`，引用型原样带过去、**永不复制**）；
//   - **什么算"有内容"**（需求第 10 条：正文非空 **或** 挂了附件）只有一处——两个窗口的空条目
//     判定都读它；
//   - **移除一项待存项**（自产且已落盘的先问一句、随后把文件删掉）只有一处。
//
// 与界面无关：本模块**不碰控件、不弹框**。`confirm` 是调用方传进来的一个回调（弹不弹框、
// 探针里抑不抑制模态，都是调用方的事），"文件在不在""读不读得了"由 `AttachmentDrop.h` 的
// `fileFactsFor` 量好——不纯的那几步各只有一处，判定本身因此测得到（与 `AttachmentDrop.h`、
// `MissingAttachment.h` 同一条做法）。
#pragma once

#include "windows/AttachmentDrop.h"
#include "windows/AttachmentKinds.h"
#include "windows/TimelineRows.h"
#include "windows/AttachmentStore.h" // saveImage：图片落盘那一条口径（唯一一份）

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace jiwei
{
namespace attachment_pipeline
{

/// 什么算"有内容"（需求第 10 条 / 票 12 清单第 3、4 条）：**正文非空 或 至少挂着一项附件**。
///
/// 这是"保存"这条路唯一的那条判据，两个窗口都读它：
///   - **有**内容 → 写这条记录（哪怕正文一个字都没有，只挂了一段语音也算）；
///   - **没有** → 保存等同关闭，**不留下空条目**（时间线上不出现空行）。
///
/// 空白正文（只有空格 / 换行）按**空**算：那是"用户什么都没写"，存下来只会在时间线上留一行
/// 看不见的东西。
inline bool hasAnythingToSave(const QString &content, int attachmentCount)
{
    return !content.trimmed().isEmpty() || attachmentCount > 0;
}

/// 一批文件 → 待存附件（收下的）+ 被拒的那些（票 07 的判定 + 票 12 的共用）。
struct PickedFiles
{
    QList<PendingAttachment> pending;                // 收下的（顺序 = 用户给的顺序）
    QVector<attachment_drop::RejectedFile> rejected; // 被拒的：一个字节都不进条目，但要说清
};

/// "这个视频的帧与时长"不在这一步取（实现票 03）。添加/拖入只做归类、拦截与**文件头**检查——
/// **一个视频都不在 UI 线程上开解码器**，**一张图也不在 UI 线程上解全图**。预览建出来之后由
/// 控件的异步档去请求那一帧（`VideoThumb` + `VideoThumbnailMemo::asyncProvider()`），图片的小图
/// 由 `windows/AttachmentImageLoader.h` 在工作线程解，回来只补那一格。

/// 一批文件 → 待存附件与被拒名单。**一条候选一条结果**，收下的与被拒的两边顺序都还是用户给的
/// 顺序（他拖进来 / 挑进来的那个顺序）——用户看到的那句话里因此也是那个顺序。
///
/// 判定只有 `attachment_drop` 那一份：文件夹 / 零字节 / 读不了 / 拖进来时已经不在了在"事实"
/// 那一关被拦下；"扩展名是图片却解不开"先用**只读文件头**（`QImageReader::size()`）拦一道，
/// 像素是否真的解得开由后台预览解码再确认一次（截断 / 坏块只有解像素才知道）。
///
/// **图片文件在这一步不全解码**：只记原路径 + 文件头尺寸 + 占位图。用户一次拖几十张 24MP
/// 照片时，UI 线程只做几十次文件头读取（毫秒级），不再逐张 `reader.read()` 几百毫秒。
///
/// 分隔符在这一步**统一成系统原生写法**（这条尾是"拖"与"挑"共用的，所以两条路都覆盖到）：
/// 拖放那条路交出来的是正斜杠（`QUrl::toLocalFile()`），文件对话框给的是反斜杠——同一个文件
/// 从两条路进来，记录里不该长得不一样。
inline PickedFiles pendingFromFiles(const QStringList &files)
{
    struct Gathered
    {
        attachment_drop::CandidateFile candidate;
        QSize sourceSize; // 图片候选：文件头尺寸（读不出就是无效）
    };
    QVector<Gathered> gathered;
    gathered.reserve(files.size());
    for (const QString &file : files) {
        Gathered item;
        item.candidate.path = QDir::toNativeSeparators(file);
        item.candidate.facts = attachment_drop::fileFactsFor(item.candidate.path);
        // 只对"事实那一关收下、而且扩展名是图片"的候选读文件头：别的候选不必读内容
        // （视频与其它文件是引用型，应用永远只记原路径、不复制、也不读它们，ADR-0032）。
        if (attachment_drop::acceptable(attachment_drop::verdictFor(item.candidate.facts))
            && attachment_kinds::kindForPath(item.candidate.path) == AttachmentKind::kImage) {
            QImageReader reader(item.candidate.path);
            reader.setAutoTransform(true);
            item.candidate.decodable = reader.canRead();
            item.sourceSize = reader.size();
            if (!item.sourceSize.isValid() || item.sourceSize.isEmpty()) {
                // 有些格式头里没有尺寸 / 头本身损坏：`canRead()` 仍可能说可以，交给后台
                // 真正解一次再决定；占位格按 4:3 兜底。
                item.sourceSize = QSize();
            }
        }
        gathered.append(item);
    }

    PickedFiles result;
    for (const Gathered &item : std::as_const(gathered)) {
        const attachment_drop::DropVerdict verdict = attachment_drop::verdictFor(item.candidate);
        if (!attachment_drop::acceptable(verdict)) {
            result.rejected.append(attachment_drop::RejectedFile{item.candidate.path, verdict});
            continue;
        }
        switch (attachment_kinds::kindForPath(item.candidate.path)) {
        case AttachmentKind::kImage:
            // 图片是**自产**，但此刻还只是磁盘上的来源文件：只记原路径 + 占位图，原图保存时
            // 才解、才写进数据目录（`resolvePending`）。
            result.pending.append(pendingImageFile(item.candidate.path, item.sourceSize));
            break;
        case AttachmentKind::kVideo:
            // 视频**不复制**：记的是用户磁盘上那个原路径（引用型）。帧与时长不再在添加这一步
            // 同步抽（实现票 03：那会让"添加一个 1080p / mkv"把 UI 停住）；预览建出来之后由
            // `VideoThumb` 的异步档去请求，帧回来只补那一格。
            result.pending.append(pendingReference(AttachmentKind::kVideo, item.candidate.path));
            break;
        default:
            // 其它文件（含从磁盘挑来的音频）**只记原路径**（引用型，ADR-0032），卡片上是
            // "图标 + 文件名 + 大小"那一行（票 06）。认不出的扩展名走兜底图标——它照样挂得上。
            result.pending.append(pendingReference(AttachmentKind::kOther, item.candidate.path));
            break;
        }
    }
    return result;
}

/// 待存项 → **可落盘的**附件列表 + 失败名单。
///
/// 图片在这一刻才写进数据目录（PNG、`images/`，与今天逐字一样）。磁盘来源的图片
/// （`path` 非空、`image` 为空）在这里**才解原图**——它不在挂上来的那一刻占内存；解不开 /
/// 写不进去时进 `failedImages`，**绝不静默少一项**。
///
/// 引用型（视频 / 其它文件）原样带过去——**视频一份都不复制**（规格第 5 条 / ADR-0032）；
/// 录音是自产但**早就落盘了**，所以它的相对路径原样带过去（不再写一次）。
///
/// 顺序不变（顺序 = 添加顺序，规格第 15 条）。调用方拿到 `failedImages` 非空时必须保留待存列表
/// 并给用户一句解释；`writtenImages` 是**这一次新写出来的**图片相对路径，落盘记录写失败时
/// 用它把孤儿文件清掉（`discardWrittenImages`）。
struct ResolveResult
{
    QList<TimelineAttachment> attachments;
    QStringList failedImages; // 给用户看的名字（原路径；粘贴的位图是固定的一句）
    QStringList writtenImages; // 相对数据目录的 `images/<uuid>.png`
    /// 被取消（窗口关了 / 任务作废）：`writtenImages` 已经由本函数清掉，调用方什么都不用做。
    bool cancelled = false;
};

/// 上面那个结构在用之前先声明一次：取消路径要在函数中间调用它（定义在下面）。
inline void discardWrittenImages(const QString &dataPath, const QStringList &writtenImages);

/// `cancelled` 由工作线程的调用方传进来（例如 `AttachmentSaveJob` 的共享取消位）：
/// 每张图解码/写盘前后各问一次。**大图正在解码时不能中断**，但回来之后会停止继续处理，
/// 并把这一次已经写出的文件全部删掉——窗口关闭时数据目录里不会留下没人引用的 PNG。
inline ResolveResult resolvePendingDetailed(
    const QString &dataPath, const QList<PendingAttachment> &pending,
    const std::function<bool()> &cancelled = {},
    const std::function<void(int done, int total)> &progress = {})
{
    ResolveResult result;
    result.attachments.reserve(pending.size());
    int imageTotal = 0;
    for (const PendingAttachment &item : pending) {
        if (item.kind == AttachmentKind::kImage) {
            ++imageTotal;
        }
    }
    int imageDone = 0;
    if (progress) {
        progress(0, imageTotal);
    }
    const auto stopIfCancelled = [&result, &dataPath, &cancelled]() {
        if (cancelled && cancelled()) {
            discardWrittenImages(dataPath, result.writtenImages);
            result.writtenImages.clear();
            result.attachments.clear();
            result.failedImages.clear();
            result.cancelled = true;
            return true;
        }
        return false;
    };
    for (const PendingAttachment &item : pending) {
        if (stopIfCancelled()) {
            return result;
        }
        if (item.kind == AttachmentKind::kImage) {
            QImage image = item.image;
            if (image.isNull() && !item.path.isEmpty()) {
                // 文件来源：原图在保存这一刻才解（只解这一张，前一张的像素已经交出去）。
                // 路径形状按核心那条口径解析：绝对路径原样，相对路径相对数据目录。
                image = attachment_store::loadImageOriginal(
                    attachment_store::attachmentFullPath(dataPath, item.path));
            }
            if (image.isNull()) {
                result.failedImages.append(item.path.isEmpty() ? QStringLiteral("粘贴的图片")
                                                               : item.path);
                ++imageDone;
                if (progress) {
                    progress(imageDone, imageTotal);
                }
                continue;
            }
            const QString relative = attachment_store::saveImage(image, dataPath);
            if (relative.isEmpty()) {
                result.failedImages.append(item.path.isEmpty() ? QStringLiteral("粘贴的图片")
                                                               : item.path);
                ++imageDone;
                if (progress) {
                    progress(imageDone, imageTotal);
                }
                continue;
            }
            result.writtenImages.append(relative);
            result.attachments.append(TimelineAttachment{AttachmentKind::kImage, relative});
            ++imageDone;
            if (progress) {
                progress(imageDone, imageTotal);
            }
        } else {
            // 引用型（视频 / 其它文件）与录音（自产但已落盘）：只记路径，**一个字节都不复制**。
            result.attachments.append(TimelineAttachment{item.kind, item.path});
        }
    }
    // 最后一张刚写完就关闭窗口：同样不能把那批文件留给下一次启动去清。
    stopIfCancelled();
    return result;
}

/// 兼容入口：只关心附件列表的调用方（单测 / 探针）走它；失败信息由 `Detailed` 给。
inline QList<TimelineAttachment> resolvePending(const QString &dataPath,
                                               const QList<PendingAttachment> &pending)
{
    return resolvePendingDetailed(dataPath, pending).attachments;
}

/// 落盘记录写失败（或用户中途取消）时，把**这一次刚写出来的**图片删掉：记录没写成，
/// 这些文件就是没人引用的孤儿。只删 `writtenImages`（引用型与录音一个都不碰）。
inline void discardWrittenImages(const QString &dataPath, const QStringList &writtenImages)
{
    for (const QString &relative : writtenImages) {
        if (!relative.isEmpty()) {
            QFile::remove(attachment_store::dataFileFullPath(dataPath, relative));
        }
    }
}

/// 保存失败时给用户看的那句话（图片解不开 / 写不进去）。只在 `failedImages` 非空时调用。
inline QString imageSaveFailureText(const QStringList &failedImages)
{
    if (failedImages.isEmpty()) {
        return QString();
    }
    QStringList lines;
    lines << QStringLiteral("这些图片没能保存，记录没有写：");
    for (const QString &name : failedImages) {
        lines << QStringLiteral("·「%1」").arg(attachment_display::attachmentDisplayName(name));
    }
    lines << QStringLiteral("请检查文件是否还在、磁盘是否还有空间，或先把它们从待存区移除。");
    return lines.join(QLatin1Char('\n'));
}

/// 丢掉待存项里的**录音文件**（用户取消了这一条记录 / 关掉了面板 / 关掉了窗口）：数据目录里
/// 不该多出一个没人引用的 m4a。
///
/// **保存那条路不调它**——那时录音已经被条目引用了，删了就成"存下来的记录点开是空的"。
inline void discardPendingVoiceFiles(const QString &dataPath, const QList<PendingAttachment> &pending)
{
    for (const PendingAttachment &item : pending) {
        if (item.kind != AttachmentKind::kVoice || item.path.isEmpty()) {
            continue;
        }
        QFile::remove(attachment_store::dataFileFullPath(dataPath, item.path));
    }
}

/// 从待存列表里删掉一项（缩略图上的 ✕ 与右键"从条目移除"都走它）——只改手上那份列表，
/// 重建由调用方做（与"改完手上那份列表再重建"这条既有写法一致）。
///
/// 待存项里只有**录音**是自产而且**已经落在磁盘上**的（图片还没落盘、引用型住数据目录
/// 之外），所以只有它要问一句——而且这一问是有实质的：不问就是**当场**删掉一个用户刚录的文件。
/// `confirm` 返回 false（用户取消）= **一项都不动**、一个文件都不碰，返回 false。
inline bool removePendingFromList(const QString &dataPath, QList<PendingAttachment> &pending, int index,
                                  const std::function<bool()> &confirm)
{
    if (index < 0 || index >= pending.size()) {
        return false;
    }
    const PendingAttachment item = pending.at(index);
    if (pendingRemovalNeedsConfirmation(item)) {
        if (confirm && !confirm()) {
            return false;
        }
        QFile::remove(attachment_store::dataFileFullPath(dataPath, item.path));
    }
    pending.removeAt(index);
    return true;
}

} // namespace attachment_pipeline
} // namespace jiwei
