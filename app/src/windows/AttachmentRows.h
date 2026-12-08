// **附件里哪些成为行**——一个值对象，只算一次（架构审查候选 03）。
//
// 为什么要有它：同一件事此前被算了三遍，而且三处的判据并不完全相同：
//   1. `TimelineWindow::makePlanForRow()` 只看**类别**，先把图片 / 视频放进缩略图占位；
//   2. `TimelineWindow::resolvePlanAttachments()` 看存在性、读图片头 / 视频容器头，把丢了的
//      与读不出图片头的项挪进附件行——但"读不出头"那一支只把 `attachmentRows` 计数 +1，
//      没有留下"哪一项成了行"，于是估高与卡片组装各说一套；
//   3. `AttachmentArea` 的 `plan()` 同样只看存在性，不知道"头读不出"，仍把坏图片放进缩略图组。
//
// 结果是一个**已确认的静默缺陷**：文件在、但图片头读不出的损坏 PNG / JPEG 被估高算成一行
// 44px，卡片那一侧却把它交给 `ImageStrip`——后者建不出缩略图（`sizeOf` 无效）、也不懒加载，
// 于是这一项在界面上**完全不可见**，只留下那 44px 的"幽灵行"。
//
// 本文件把"哪一项去哪一组"收成**唯一一份结果**（`Plan`）：
//   - `thumbnails`：进缩略图排的项（带几何状态 / 本体尺寸，估高只用它）；
//   - `rows`：进附件行的项（**附件下标**，顺序 = 添加顺序）；
//   - `total` / `unreadable`：这一行一共几项、其中几项"文件在但头读不出"。
//
// 两档与既有的 P1-5 边界一致（ADR-0059）：
//   - `deferred()`：**计划阶段**只按类别算，不读盘。缩略图类先按 `Deferred` 占位，其余成行。
//   - `resolved()`：**只对进入窗口 / 真正要建的行**调用，按本轮文件事实重算。文件不在、
//     坏图片（头读不出）、以及原本就是非缩略图的类别，一律成行；**坏视频仍留在缩略图排**，
//     用固定 16:9 兜底盒（ADR-0033 / 0047 / 0059）。
//
// **本文件是纯口径**：只碰列表、下标与 `QSize`，不读磁盘、不建控件。文件事实由调用方量好
// 喂进来——所以"一轮只量一次"（ADR-0052）与"窗口外的行不读盘"（ADR-0059）都仍然成立。
#pragma once

#include "windows/AttachmentGeometry.h" // 缩略图的几何状态 / 占位盒 / 指纹
#include "windows/TimelineRows.h"       // TimelineAttachment / isThumbnailAttachmentKind

#include <QList>
#include <QSize>

#include <functional>

namespace jiwei
{
namespace attachment_rows
{

/// 一项缩略图附件这一刻"读不读得出几何"。`Unmeasured` = 还没问过（窗口外），
/// 这时按缩略图占位；`Unreadable` = 问过了、文件也在，但图片头 / 视频容器头读不出来。
enum class Readiness
{
    Unmeasured,
    Readable,
    Unreadable,
};

/// 一项附件这一轮的文件事实。**存在性**与**可读性**是两件事（ADR-0052 的边界）：
/// mkv / avi 的容器头读不出显示尺寸，文件却好好的；坏的图片也读不出头。混成一个判据会把
/// "读不出头的视频"错标成"文件找不到了"。
struct Facts
{
    bool exists = false;
    Readiness readiness = Readiness::Unmeasured;
    /// `Readable` 时是真实本体尺寸（已按缩略图框等比缩过）；其余状态无效。
    QSize body;
};

/// 一项附件该去**附件行**吗（唯一判据）。
///
///   - 文件不在的一律成行（任何类别，含丢了的图片 / 视频 / 语音）；
///   - 非缩略图类别（语音、其它文件）成行；
///   - **图片**头读不出（`Unreadable`）**成行**：`ImageStrip` 建不出没有尺寸的图片，
///     留在缩略图组就会整项消失——这正是本任务要修的坏图片缺陷；
///   - **视频**容器头读不出**不成行**：它仍有固定的 16:9 兜底盒、仍能异步抽帧 / 打开播放，
///     所以留在缩略图排（ADR-0033 / 0047 / 0059）；把它降级成文件行是 UX 回退；
///   - 还没量（`Unmeasured`）的缩略图类别仍按缩略图占位（窗口外不读盘的边界）。
///
/// `Readable` 但本体尺寸无效（理论上不该有）按"读不出"处理：图片成行，视频仍走兜底。
inline bool becomesRow(int kind, const Facts &facts)
{
    if (!facts.exists) {
        return true;
    }
    if (!isThumbnailAttachmentKind(kind)) {
        return true;
    }
    const bool unreadable = facts.readiness == Readiness::Unreadable
                            || (facts.readiness == Readiness::Readable && !facts.body.isValid());
    if (!unreadable) {
        return false;
    }
    // 坏图片没有可画的几何；坏视频有固定 16:9 兜底盒与播放路径，不能降级成文件行。
    return kind == AttachmentKind::kImage;
}

/// 一次算出来的分类结果。**估高、卡片组装、探针都只读这一份**。
struct Plan
{
    /// 进缩略图排的项（顺序 = 附件顺序；`attachmentIndex` 指回原始附件列表）。
    QList<attachment_geometry::Item> thumbnails;
    /// 进附件行的附件下标（顺序 = 附件顺序）。行高固定 44px（`row_height` 的口径）。
    QList<int> rows;
    /// 这一行一共挂了几项（= `thumbnails.size() + rows.size()`）。
    int total = 0;
    /// 其中"文件在、但头读不出"的项数（缩略图类别）。探针的 `thumbUnavailable` 读它：
    /// 坏图片在 `rows` 里（一条 44px 行），坏视频仍在 `thumbnails` 里（`Unavailable`，
    /// 估高按固定 16:9 兜底盒）。
    int unreadable = 0;

    int thumbnailCount() const { return int(thumbnails.size()); }
    int rowCount() const { return int(rows.size()); }
};

/// **计划阶段**：只按类别分流，不量文件、不读头。缩略图类先按保守整盒占位（`Deferred`），
/// 其余成行。窗口外的行停在这一档，因此首开不会产生 N 次文件 I/O。
inline Plan deferred(const QList<TimelineAttachment> &attachments)
{
    Plan plan;
    plan.total = int(attachments.size());
    plan.thumbnails.reserve(attachments.size());
    plan.rows.reserve(attachments.size());
    for (int i = 0; i < attachments.size(); ++i) {
        const TimelineAttachment &attachment = attachments.at(i);
        if (!isThumbnailAttachmentKind(attachment.kind)) {
            plan.rows.append(i);
            continue;
        }
        attachment_geometry::Item item;
        item.kind = attachment.kind;
        item.attachmentIndex = i;
        item.state = attachment_geometry::State::Deferred;
        plan.thumbnails.append(item);
    }
    return plan;
}

/// **解析阶段**：按本轮文件事实重算。调用方只在"这一行真的要建"时才调（ADR-0059）。
///
/// `facts` 只对缩略图类别调用（非缩略图的项不需要头信息，也就不必碰盘）；返回的事实里
/// `exists` / `readiness` / `body` 由调用方量好——本函数不碰磁盘。
inline Plan resolved(const QList<TimelineAttachment> &attachments,
                     const std::function<Facts(int, const TimelineAttachment &)> &facts)
{
    Plan plan;
    plan.total = int(attachments.size());
    plan.thumbnails.reserve(attachments.size());
    plan.rows.reserve(attachments.size());
    for (int i = 0; i < attachments.size(); ++i) {
        const TimelineAttachment &attachment = attachments.at(i);
        if (!isThumbnailAttachmentKind(attachment.kind)) {
            plan.rows.append(i);
            continue;
        }
        const Facts fact = facts ? facts(i, attachment) : Facts{};
        const bool unreadable =
            fact.exists
            && (fact.readiness == Readiness::Unreadable
                || (fact.readiness == Readiness::Readable && !fact.body.isValid()));
        if (unreadable) {
            ++plan.unreadable;
        }
        if (becomesRow(attachment.kind, fact)) {
            plan.rows.append(i);
            continue;
        }
        attachment_geometry::Item item;
        item.kind = attachment.kind;
        item.attachmentIndex = i;
        if (fact.readiness == Readiness::Readable && fact.body.isValid()) {
            item.state = attachment_geometry::State::Known;
            item.body = fact.body;
        } else if (unreadable) {
            // 坏视频：留在缩略图排，估高用 `unavailableBody()` 的固定 16:9 兜底盒。
            item.state = attachment_geometry::State::Unavailable;
        } else {
            item.state = attachment_geometry::State::Deferred;
        }
        plan.thumbnails.append(item);
    }
    return plan;
}

} // namespace attachment_rows
} // namespace jiwei
