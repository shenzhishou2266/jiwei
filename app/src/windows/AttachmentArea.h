// **附件区的组装**（架构审查候选 5 / ADR-0042）：一条记录（或一份待存列表）的附件在界面上
// 摆成的那一片——**缩略图排 + 行**——三个落点共用的一套口径。
//
// 为什么要有它：附件区此前有三个渲染点、四份还没并的路（见 ADR-0037 的后果节与 ADR-0042 的
// 背景）：时间线卡片、行内编辑卡、待存预览（时间线"添加"面板与快速记录窗）。管道（归类 /
// 拦截 / 落盘 / 录音）早已收成一份，但"摆"这一步各写各的循环，而漂移是静默的——卡片把行排成
// "先所有文件行、再所有播放条"，编辑卡却是按添加顺序混排，同一张卡片与它的编辑态对混挂
// [语音, docx] 的记录给出两种行序（规格第 15 条与 GLOSSARY 都写着"组内顺序 = 添加顺序"）。
//
// 这个文件是那一套口径的**纯的一半**（不碰控件、不读磁盘；能被单测钉住，进 `jiwei_app_common`）：
//
//   - **出处只有两个**：`Origin::Stored`（条目里已有的）与 `Origin::Pending`（手上还没落盘的）。
//     **"文件在不在 + 多大"是事实**（`Entry::file`），不是第三种出处——ADR-0037 里"三种来源"那句话
//     按这里读；
//   - **`plan()` 只回答"哪一项去哪一组"**：文件还在、头也读得出的图片/视频进缩略图排，
//     其余（语音、其它文件、**一切丢了的**、**文件在但图片头读不出的坏图**）进行；
//     **坏视频**容器头读不出时仍留在缩略图排（固定 16:9 兜底，ADR-0059）；
//     **组内顺序 = 输入顺序**（= 添加顺序）；判据本体在 `windows/AttachmentRows.h`；
//   - **动作归每一项自己**：`onRemove` / `onRelocate` 是调用方装上的回调（没装 = 界面上没有那一项）；
//     "点开一项"三处本来就一样，收在装配那一侧（`attachment_area_view::openEntry`）。
//
// 与界面无关：本文件只碰列表、字符串与位图。装配（建控件）在 `controls/AttachmentAreaView.h`
// 那一侧（app 侧、探针守），溢出机制（卡片收起成「展开更多」/ 编辑卡与预览在自身那块里滚）
// 归调用方——两条都是用户点名的方言，不属于"摆一排什么"这件事。
#pragma once

#include "windows/AttachmentFileFacts.h" // 文件事实（exists + size）：调用方量好、行控件只呈现
#include "windows/AttachmentRows.h" // 哪些成为行：唯一判据（架构审查候选 03）
#include "windows/TimelineRows.h" // AttachmentKind / TimelineAttachment / PendingAttachment / isThumbnailAttachmentKind

#include <QImage>
#include <QList>
#include <QString>

#include <functional>
#include <utility>

namespace jiwei
{
namespace attachment_area
{

/// 一项附件**从哪来**（"出处"）：条目里已经有的（Stored）与窗口手上还没落盘的（Pending）。
///
/// **它不是"附件来源"**（那是自产 / 引用，见 GLOSSARY 与 ADR-0032）：来源决定"应用能不能删
/// 这个文件"，出处决定"这一项在界面上从哪来"——两件事都要有名字，别拿一个词说两样。
enum class Origin
{
    Stored,
    Pending,
};

/// 附件区里的一项：形态需要的数据 + 出处 + 存在事实 + 这一项自己的两个动作。
struct Entry
{
    int kind = AttachmentKind::kImage;
    Origin origin = Origin::Stored;
    /// **已存**：条目里的路径（可相对——按形状解析是装配那一侧的事，见 `attachmentFullPath`）；
    /// **待存引用型**（视频 / 其它文件）：磁盘上的原路径。
    QString path;
    /// **待存图片**：还没落盘的位图（保存那一刻才写进 `images/`）。
    QImage image;
    /// **待存图片的预览小图**（候选 05）：收下时缩好、随待存项带着。为空 = 退回原图
    /// （例如旧代码/测试直接构造的项）。查看器仍读 `image`，不读这一份。
    QImage preview;
    /// **稳定键**（候选 05b）：这一项在缩略图排里的身份。待存项来自
    /// `pendingAttachmentKey()`（进程内 token），插入 / 删除别项不会移位；已存项留空 =
    /// 装配侧按它在 `plan.thumbnails` 里的下标兜底（既有行为不变）。
    QString key;
    /// **已存**：文件此刻的事实（exists + size，调用方量好——本层不碰磁盘）。
    /// 待存的声音/其它文件也是**磁盘上的引用**：装配那一侧建行之前显式量一次，
    /// 不把"刚挑进来"当成"大小未知"。
    attachment_file_facts::Facts file;
    /// **缩略图几何问过没有**（与卡片计划同源，架构审查候选 03）：已存项由调用方量好
    /// （卡片读计划里的 `AttachmentRows`、编辑卡建行前问一次）；待存项还没量 = `false`
    /// （待存预览仍按缩略图占位）。
    ///
    /// `true` 且 `body` 无效 = **文件在、但图片头 / 视频容器头读不出**：坏图片成行
    /// （`ImageStrip` 建不出它）；坏视频仍留在缩略图排，用固定 16:9 兜底（ADR-0059）。
    /// 从前 `plan()` 只看 `file.exists`，坏图片被放进缩略图组，于是整张附件静默消失。
    bool geometryMeasured = false;
    /// `geometryMeasured` 且读得出时的本体尺寸；其余状态无效。
    QSize body;
    /// 这一项的"从条目移除"（空 = 界面上没有那一项）。落点由调用方定：卡片上是真的写盘、
    /// 编辑卡是改手上那份列表、待存区是丢掉一个待存项。
    std::function<void()> onRemove;
    /// 这一项的"重新定位"（空 = 没有那一项——只有**丢失的已存项**给得出）。
    std::function<void()> onRelocate;
};

/// 已存附件 → 一项。`file` 是调用方量好的事实（一轮里同一位置只量一次）；`onRemove` /
/// `onRelocate` 各按落点给。
inline Entry entryOfAttachment(const TimelineAttachment &attachment,
                               const attachment_file_facts::Facts &file,
                               std::function<void()> onRemove = {},
                               std::function<void()> onRelocate = {},
                               bool geometryMeasured = false, const QSize &body = QSize())
{
    Entry entry;
    entry.kind = attachment.kind;
    entry.origin = Origin::Stored;
    entry.path = attachment.path;
    entry.file = file;
    entry.geometryMeasured = geometryMeasured;
    entry.body = body;
    entry.onRemove = std::move(onRemove);
    entry.onRelocate = std::move(onRelocate);
    return entry;
}

/// 待存附件 → 一项（出处 = 待存；位图随项带着；`onRemove` 由落点给）。
inline Entry entryOfPending(const PendingAttachment &pending, std::function<void()> onRemove = {})
{
    Entry entry;
    entry.kind = pending.kind;
    entry.origin = Origin::Pending;
    entry.path = pending.path;
    entry.image = pending.image;
    entry.preview = pending.preview;
    // 稳定身份（候选 05b）：待存项在预览里按 token 认项，不随插入 / 删除移位。
    entry.key = pendingAttachmentKey(pending);
    // 待存恒"在"（刚挑进来 / 刚录完）；大小先空着（-1），建行之前由装配那一侧量一次。
    entry.file = attachment_file_facts::Facts{true, -1};
    entry.onRemove = std::move(onRemove);
    return entry;
}

/// 一批项分好组之后的样子：**只分两组**（缩略图排与行区）。
///
/// 语音与其它文件不各占一组：它们在界面上是同一块（行区）里的两种行控件，而"哪一种行控件"
/// 是装配那一侧的判据（`isVoicePlaybackKind` / `isFileRowAttachmentKind`）——分组本身只关心
/// "有画面可画的（缩略图）"与"成行的"。
struct Plan
{
    QList<Entry> thumbnails;
    QList<Entry> rows;
};

/// 一项 `Entry` 的附件事实 → `attachment_rows` 的输入（**唯一判据的搬运**）：
/// 存在性 + 可读性。没量过几何的项是 `Unmeasured`（仍按缩略图占位，待存预览走这一档）。
inline attachment_rows::Facts factsOf(const Entry &entry)
{
    attachment_rows::Facts facts;
    facts.exists = entry.file.exists;
    if (entry.geometryMeasured) {
        facts.readiness = entry.body.isValid() ? attachment_rows::Readiness::Readable
                                               : attachment_rows::Readiness::Unreadable;
        facts.body = entry.body;
    }
    return facts;
}

/// 哪一项去哪一组。**组内顺序 = 输入顺序**（规格第 15 条：顺序 = 添加顺序）。
///
/// 判据只有一份：`attachment_rows::becomesRow()`（`windows/AttachmentRows.h`，
/// 架构审查候选 03）。卡片那一侧直接把计划里那份结果传进来，编辑卡 / 待存预览走这里；
/// 三处不会各写一份"文件在不在 + 头读不读得出"。
inline Plan plan(const QList<Entry> &entries)
{
    Plan result;
    for (const Entry &entry : entries) {
        if (attachment_rows::becomesRow(entry.kind, factsOf(entry))) {
            result.rows.append(entry);
        } else {
            result.thumbnails.append(entry);
        }
    }
    return result;
}

} // namespace attachment_area
} // namespace jiwei
