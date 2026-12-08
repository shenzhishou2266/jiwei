// 时间线条目行 + 筛选/排序口径。
//
// 这个头文件的存在理由：筛选与排序此前嵌在 `TimelineWindow::rebuildList()` 里——一个
// 先销毁并重建整棵控件树的函数，判定又直接读窗口的 5 个成员（m_search / m_filterType /
// m_startDate / m_endDate / m_descending）。结果是这四条判定与一个比较器**没有任何测试**，
// 而它们出错是静默的（条目该显示却不显示），只能把窗口挂起来拍照核对。
//
// 现在它们是一个纯函数：行进去、行出来，不碰控件、不读成员。窗口只负责把结果挂成控件。
// `TimelineRow` 从 `TimelineWindow` 的 private 嵌套里提到这里——不提出来就没法给它写测试。
#pragma once

#include <QColor>
#include <QDate>
#include <QImage>
#include <QList>
#include <QSet>
#include <QSize>
#include <QString>
#include <QStringList>

#include <atomic>
#include <charconv>
#include <functional>

#include "data/TimelineAttachments.h" // 附件的形状与编码（本册按原样转出，调用点不变，ADR-0039）

namespace jiwei
{

/// 时间线条目的**四类分类**，数值与 Rust 核心 `TimelineEntryType` 的磁盘编号一一对应
/// （见 GLOSSARY.md 与 ADR-0018）。**编号只增不改**：磁盘上的数字是跨版本的身份，
/// 已经发出去的编号永远不再换含义。
///
/// 原先这里写的是"0=操作 1=想法 2=问题"，而且这个含义在四五个文件里各写了一遍
/// （窗口的筛选表、圆点色、两个下拉、核心的映射）——现在口径收在这一处。
namespace TimelineKind
{
inline constexpr int kSystem = 0;   // 核心自动写（计时记录、目标状态镜像），用户不能手选
inline constexpr int kRecord = 1;   // 用户手写的最普通一条
inline constexpr int kThought = 2;  // 推演 / 分析 / 疑问
inline constexpr int kDecision = 3; // 已经拿定的结论

/// **用户能手工创建的三类**（不含系统）。
///
/// 系统条目是核心自动写的时间线（一次完成的计时、目标状态变更镜像），它记录的是"目标身上
/// 发生过什么"，不该由用户手工挑——旧版同样如此（旧下拉只有"想法/问题"，"操作"只由核心写）。
/// 类型下拉的**下标 → 分类编号**就是这张表，两窗共用。
inline constexpr int kWritable[3] = {kRecord, kThought, kDecision};
inline constexpr int kWritableCount = 3;
} // namespace TimelineKind

/// "全部"这一档的筛选值：它不是一个分类，所以取分类编号之外的 -1。
inline constexpr int kAllKinds = -1;

/// 筛选 tab 的档位顺序（下标 → 分类编号），**界面上的五档就是它**。
/// 含"全部"（`kAllKinds`）与四个分类；颜色与反查都读它。
inline constexpr int kFilterKinds[5] = {kAllKinds, TimelineKind::kRecord, TimelineKind::kThought,
                                        TimelineKind::kDecision, TimelineKind::kSystem};
inline constexpr int kFilterKindCount = 5;

/// 分类的界面名。**筛选 tab 与类型下拉共用这一份文字**：此前两处各写一遍字面量，
/// 改一个分类名要同时改两个窗口，漏一处就会出现"tab 叫记录、下拉叫笔记"这种分裂。
inline QString timelineKindLabel(int kind)
{
    switch (kind) {
    case TimelineKind::kSystem: return QStringLiteral("系统");
    case TimelineKind::kRecord: return QStringLiteral("记录");
    case TimelineKind::kThought: return QStringLiteral("思考");
    case TimelineKind::kDecision: return QStringLiteral("决策");
    case kAllKinds: return QStringLiteral("全部");
    default: return QString();
    }
}

/// 类型下拉的选项文字，与 `TimelineKind::kWritable` 同序（记录/思考/决策，**没有系统**）。
/// 两个窗口都调它填下拉——"用户能创建哪些分类"因此只有一个出处，也才测得到。
inline QStringList timelineComboLabels()
{
    QStringList labels;
    for (int kind : TimelineKind::kWritable) {
        labels << timelineKindLabel(kind);
    }
    return labels;
}

// 附件那一套（类别 / `类别号,路径` 编码与解码 / `TimelineAttachment` / `attachmentArg`）
// 已搬到 `data/TimelineAttachments.h`——时间线条目写入收进写会话（ADR-0039）后，数据层
// 也要认它们；本册从那里转出这些名字，既有调用点不变。

/// 附件的**来源**（GLOSSARY 的"附件来源"）：由**路径形状**推出，判不准时按引用处理（ADR-0032）。
///
/// 来源决定**应用能不能删它的文件**：自产且已无人引用可以清掉；引用型**永远不删**
/// ——磁盘上那是用户自己的文件，条目删了也不删。
enum class AttachmentSource
{
    SelfProduced, // 数据目录内的相对路径：应用自己产出的文件（导入的图片、应用内录的语音）
    Referenced,   // 绝对路径（或判不准）：只记原路径的文件，住在数据目录之外
};

/// 路径 → 来源。**判据只有一份实现**，在 Rust 核心（`jiwei-core` 的 `attachments` 模块）；
/// 这里只是把那个答案端到界面上来，所以它不是"又一份判定"，而是那条判据的一个入口。
///
/// 界面问它的地方：**移除这个附件要不要确认**——自产的会连带删掉文件，所以要问一句；
/// 引用型只是从条目里摘掉引用、不碰磁盘上的文件，所以不问（规格第 7 条）。
AttachmentSource attachmentSourceOf(const QString &path);

/// 附件路径的**形状**是不是绝对（盘符开头 / 根开头 / UNC）。
///
/// 与 `attachmentSourceOf` **不是同一个问题**（票 08 把这两件事分开）：
///   - **形状**回答"文件在哪"——绝对路径原样用，相对路径相对**数据目录**解析；
///   - **来源**回答"应用能不能删"——`../outside/x.png` 的形状是相对的（要拼数据目录才找得到），
///     但它的来源是引用（**永远不删**：磁盘上那是用户自己的文件）。
/// 混成一个判据就会在两种情形上出错：把 `../outside/x.png` 当绝对路径用（找不到文件）、
/// 或者把绝对路径拼在数据目录后面（`数据目录/D:/x.png`，同样找不到）。
///
/// 判据同样只有一份实现（核心的 `attachments::is_absolute_shape`，经
/// `jiwei_attachment_is_absolute_path` 端过来），这里不写第二份。
bool attachmentPathIsAbsolute(const QString &path);

/// 移除一个附件之前问的那句话（自产的：它的文件会一起被删）。
///
/// **只有这一份字面量**：待存项（`attachment_pipeline::removePendingFromList` 的调用方）与
/// **已存**附件（缩略图的 ✕、播放条的右键、附件行的右键）都读它——同一件事在界面上有几种说法，
/// 用户就得猜它们是不是一回事（票 12 之前它有五份近似副本，措辞各不相同）。
inline QString removalConfirmTitle()
{
    return QStringLiteral("确认移除");
}

inline QString selfProducedRemovalQuestion()
{
    return QStringLiteral("这个附件是应用自己产出的，移除后文件会一起删掉。确定要移除吗？");
}

/// 从条目里**移除一个已存附件**之后**留下的那些**（编辑会话 `EditSession` 的 kept 列表的下一份）。
///
/// 规则（规格第 7 条 / ADR-0032）：**自产**的移除会连带删掉数据目录里那个文件，所以先问一句
/// ——`confirm` 返回 false（用户取消）= **两样都不动**，返回原样的列表（这一项留着，磁盘上的
/// 文件也留着）；**引用型**只是从条目里摘掉引用、磁盘上那个文件不动，所以**不问**
/// （`confirm` 一次都不调），直接去掉这一项。
///
/// `fileExists` 是**这个附件的文件此刻在不在**（票 08）：自产但**已经丢了**的附件没有文件可删，
/// 所以**不问**——问一句"移除后文件会一起删掉"是假话，而"丢失的附件移除时一个文件都不碰"正是
/// 这一票的验收。事实由调用方量好喂进来（本函数是纯口径，不碰磁盘，与
/// `attachment_drop::FileFacts` 同一条做法）。
///
/// 判来源用的是**路径**（"这个附件住在哪"），所以视频（引用型）与图片（自产）走的是同一条
/// 规则，不必按类别分叉：类别只说它是什么，来源才说"应用能不能动它的文件"。
///
/// 窗口只负责把"弹一次确认框"作为 `confirm` 传进来、把结果装回成员：判定与"取消就什么都不动"
/// 这条语义留在这里才测得到（模态框在离屏探针里点不了，而这条规则错了是静默的——文件已经删了）。
inline QList<TimelineAttachment> keptAttachmentsAfterRemoval(
    const QList<TimelineAttachment> &kept, const TimelineAttachment &removed, bool fileExists,
    const std::function<bool()> &confirm)
{
    const bool willDeleteFile =
        attachmentSourceOf(removed.path) == AttachmentSource::SelfProduced && fileExists;
    if (willDeleteFile && !confirm()) {
        return kept; // 取消：一项都不动
    }
    QList<TimelineAttachment> remaining = kept;
    // 只摘掉**一项**：同一个位置可以挂着两项（手写数据或复制出来的条目），
    // 删一项就只剩一项——`removeAll` 会把两项一起抹掉，那是"删一张图丢两张"。
    const int index = remaining.indexOf(removed);
    if (index >= 0) {
        remaining.removeAt(index);
    }
    return remaining;
}

/// 图片路径列表 → 附件列表（类别=图片）。
inline QList<TimelineAttachment> imageAttachments(const QStringList &paths)
{
    QList<TimelineAttachment> attachments;
    attachments.reserve(paths.size());
    for (const QString &path : paths) {
        attachments.append(TimelineAttachment{AttachmentKind::kImage, path});
    }
    return attachments;
}

/// 附件列表里"类别=图片"的那些路径（渲染、编辑卡、以及"该删哪些文件"用）。
inline QStringList imagePathsOf(const QList<TimelineAttachment> &attachments)
{
    QStringList paths;
    paths.reserve(attachments.size());
    for (const TimelineAttachment &attachment : attachments) {
        if (attachment.kind == AttachmentKind::kImage) {
            paths << attachment.path;
        }
    }
    return paths;
}

/// 这个类别在卡片/预览里**按缩略图呈现**吗（图片与视频；规格第 14 条同排混排）。
///
/// 单独一条判据的理由：它有两个用户——`thumbnailAttachments`（按类别挑）与
/// `attachment_area::plan`（挑缩略图时还要看文件在不在）。各写一份
/// `kind == kImage || kind == kVideo` 就会出现"加一类缩略图只改了一处"的分家。
inline bool isThumbnailAttachmentKind(int kind)
{
    return kind == AttachmentKind::kImage || kind == AttachmentKind::kVideo;
}

/// 卡片/预览里**按缩略图呈现**的那些附件：图片与视频（规格第 14 条，同排混排、顺序即添加顺序）。
///
/// 剩下的两类按别的形态呈现——语音是一条内联播放条（票 10）、其它文件是一行
/// "图标 + 文件名 + 大小"（票 06）——所以它们**不该**混进这一排缩略图里。
/// 这条判定是"卡片上到底画了哪些附件"的口径，界面只调它，不自己按 kind 过滤。
///
/// **它只按类别挑**：文件在不在是另一件事（票 08 的 `attachment_area::plan`
/// 在这条之上再筛掉丢了的那些），两件事分开才说得清"丢了一张图"与"这是一段语音"。
inline QList<TimelineAttachment> thumbnailAttachments(const QList<TimelineAttachment> &attachments)
{
    QList<TimelineAttachment> thumbnails;
    for (const TimelineAttachment &attachment : attachments) {
        if (isThumbnailAttachmentKind(attachment.kind)) {
            thumbnails.append(attachment);
        }
    }
    return thumbnails;
}

/// 卡片/预览里按"**图标 + 文件名 + 大小**"那一行呈现的**其它文件**（票 06），
/// 包括从磁盘挑来的音频文件（那不算语音，见 `attachment_kinds::kindForPath`）。
///
/// **名字里带 `other` 是要紧的**：它问的是"类别是不是其它文件"，不是"卡片上成不成一行"。
/// 后者是 `isFileRowAttachmentKind()`（其它文件 + **丢失的**语音）。两个问题分开问的理由：
/// 票 10 起"文件还在的语音"成的是**内联播放条**（`VoicePlayerRow`），而"哪些是其它文件"没变
/// （`--debug-file-actions` 报的附件总数读的就是这一个，它不该跟着播放条一起变）。
inline QList<TimelineAttachment> otherFileAttachments(const QList<TimelineAttachment> &attachments)
{
    QList<TimelineAttachment> files;
    for (const TimelineAttachment &attachment : attachments) {
        if (attachment.kind == AttachmentKind::kOther) {
            files.append(attachment);
        }
    }
    return files;
}

/// 这个类别在卡片/预览里**文件还在时**按"内联播放条"呈现吗（票 10：语音）。
///
/// 与 `isFileRowAttachmentKind` 分开两问，是因为"文件在不在"这件事在这两类上落点不同：
///   - **语音**：文件在 → 播放条（`VoicePlayerRow`，票 10）；文件不在 → 一行"文件找不到了"
///     （没有东西可放，票 08）；
///   - **其它文件**：永远是那一行（应用一律不内置预览，需求第 19 条）。
///
/// 判据只有一处，三个调用点（卡片分流、编辑卡、添加面板预览）不会各写一份 `kind == kVoice`。
inline bool isVoicePlaybackKind(int kind)
{
    return kind == AttachmentKind::kVoice;
}

/// 这个类别在卡片/预览里**按一行"图标 + 文件名 + 大小"呈现**吗（`其它文件`）。
///
/// **它只答"类别是不是其它文件"**——"文件在不在""成不成一行"都不是它的事：
///   - 语音（票 10 起）走 `isVoicePlaybackKind`（文件在时是播放条）；
///   - 丢了的附件（**任何类别**）由 `attachment_area::plan`（`windows/AttachmentArea.h`）分到"行"那一处。
/// 这样"哪些是其它文件"这条口径不会跟着别的票的呈现形态一起变
/// （`--debug-file-actions` 报的附件总数读的就是它）。
inline bool isFileRowAttachmentKind(int kind)
{
    return kind == AttachmentKind::kOther;
}

/// 附件列表 → "把图片换一批"之后的附件列表：
///   - **留下的已存附件都留在原位**（顺序即添加顺序，规格第 15 条）；
///   - **新加的接在末尾**——它们的添加顺序本来就在最后；
///   - 不在 `keptAttachments` 里的已存项被丢掉（用户点了 ✕）。
///
/// 这条规则有**两个**用户，而它们必须一致：
///   - `saveEdit()`：落盘前把"留下的 + 刚保存出来的新附件"拼成最终的附件列表；
///   - `previewAttachments()`：算编辑卡的身份键时拼"正在预览的样子"。
/// 各自实现一遍的话，改了顺序只改一处，编辑卡显示的顺序与落盘顺序就会分家。
///
/// **为什么是"留在原位"而不是"图片统一排到后面"**：后者会在每次保存时把混排的条目重排一遍，
/// 与"顺序 = 添加顺序"（规格第 15 条）相抵。
///
/// **同位置重复两项时按"一项抵一项"地比**（`indexOf` + `removeAt`）：手写数据或复制出来的
/// 条目可以挂着两个一模一样的附件，用户删掉其中一个之后必须真的只剩一个——用 `contains`
/// 过一遍会把两项都留下，"点了 ✕ 保存后它还在"。
inline QList<TimelineAttachment> attachmentsAfterEdit(const QList<TimelineAttachment> &stored,
                                                      const QList<TimelineAttachment> &keptAttachments,
                                                      const QList<TimelineAttachment> &added)
{
    QList<TimelineAttachment> remaining = keptAttachments;
    QList<TimelineAttachment> result;
    result.reserve(stored.size() + added.size());
    for (const TimelineAttachment &attachment : stored) {
        const int index = remaining.indexOf(attachment);
        if (index < 0) {
            continue; // 这一项被删掉了（不在"留下的"里面）
        }
        remaining.removeAt(index);
        result.append(attachment);
    }
    result += added;
    return result;
}

/// 快照中的一条时间线记录。
struct TimelineRow
{
    int index = -1;       // 目标 timeline 中的原始下标
    qint64 timestamp = 0; // epoch 秒
    QString content;
    int type = TimelineKind::kRecord; // 见 TimelineKind（磁盘编号）
    /// 全部附件（不只图片）：界面渲染图片与视频，其余类别原样带回去
    /// （编辑一条记录时它身上别的附件必须一项不少，见 `timelineAttachmentsFromText`）。
    QList<TimelineAttachment> attachments;
    /// 稳定身份（分析板活引用用）。**不参与** `timelineRowKey`：
    /// 行控件仍按内容复用，编辑后才会更新；板引用走 id，两者不混。
    QString id;

    /// 搜索用的**按行 lowercase 缓存**（架构审查候选 07）。
    ///
    /// 惰性算：第一次需要判断这一行是否命中搜索时把正文 `toLower()` 一次并留在这里，之后同一行
    /// 的搜索直接在这份小写正文上做**大小写敏感**的 `contains`。语义与改前的
    /// `content.toLower().contains(search.toLower())` 逐字一致（两边都走 `toLower()`），
    /// 只是不再每轮搜索为每行重新复制一遍整段正文。
    ///
    /// **不是另一份行快照**：这里只有 lowercase 的正文与附件名，没有时间戳/分类/附件结构；
    /// 它随这一行存在，`m_rows` 被替换（重载 / 单行改写）时自然释放。正文与附件在行构造之后
    /// **不原地修改**——窗口改内容都换整行（`buildRows()` / `applyMutationResult()`），
    /// 所以缓存不需要逐次比对摘要。若将来有人原地改 `content` / `attachments`，必须同时清掉
    /// 这两份缓存（否则搜索会按旧正文命中）。
    mutable QString contentLower;
    /// 各附件的 lowercase **文件名**（不是路径），与 `attachments` 同序；同样是惰性缓存。
    mutable QStringList attachmentNamesLower;
};

/// 便宜估高的跨计划缓存键：内容 + 时间戳 + 分类 + 附件（顺序、类别、路径）。
///
/// **不含行下标与 id**：增删一条会让下标整批移位，带上它就等于每改一行让整份缓存失效；
/// id 只服务分析板活引用，不参与行高。两个内容完全相同的条目会得到同一个键、共用一条高度
/// ——它们的便宜估高本来就一样。
///
/// 时间线窗口按 `m_rows` 位置**惰性缓存**这一份摘要（搜索/切筛选时不重算），所以它必须
/// **随内容变化而变化**：`TimelineRowsTest::cheapHeightDigestTracksTheInputs` 钉住正文、
/// 时间戳、分类、附件类别/路径/顺序任一变化都会换键。
inline quint64 timelineCheapHeightDigest(const TimelineRow &row)
{
    quint64 digest = qHash(row.content);
    digest = digest * 1099511628211ULL ^ quint64(row.timestamp);
    digest = digest * 1099511628211ULL ^ quint64(row.type);
    for (const TimelineAttachment &attachment : row.attachments) {
        digest = digest * 1099511628211ULL ^ quint64(attachment.kind);
        digest = digest * 1099511628211ULL ^ qHash(attachment.path);
    }
    return digest;
}

/// 行的**稳定身份**：跨刷新不变，用来决定"这一行还是不是原来那一行控件"。
///
/// 由四样拼成：时间戳 + 条目分类 + 内容 + **附件**。
///
/// - `index` 不能当身份：增删一条就会让后面的行整批移位（而它是核心给的位置下标，
///   删除后连含义都变了）。
/// - `timestamp + type + content` 在真实数据里唯一——同一秒里两条内容也相同的记录，
///   核心那边本来也区分不开。
/// - **附件必须在里面**：附件变了而内容没变时（编辑卡里插一张图、点缩略图上的 ✕），
///   身份不含附件就完全看不出变化，行控件会被当成"还是原来那一行"直接复用——界面于是
///   不更新（实测：插图之后缩略图一个都不出现、点了 ✕ 图片不消失，而数据其实是对的）。
///   此前靠一个布尔补丁（`m_editImagesDirty`）兜着，那是 ADR-0013 §8.5.1 那个缺陷的余波；
///   附件类型一多就撑不住（ADR-0031），所以现在让判据自己看得出来。
///
/// 串的形状：`时间戳 \n 分类 \n 附件条数 \n 附件项… \n 内容`。
/// **附件条数与"内容放最后"都是为了无歧义**：内容可以带换行（用户可以写多行），而附件路径
/// 不能（换行已经是项与项的分隔符）。先写死条数，"内容里恰好有一行长得像附件项"就不会与
/// "内容短一点 + 真有那个附件"撞成同一个键——撞了就会把另一行的控件拿来用。反过来，从键
/// 也能唯一还原出这四样。
///
/// 这个键是**逐行增量更新**的前提：有了它，`RowHost` 才能在"加一条记录"时只建那一条，
/// 而不是把整张列表推倒重来（实测 400 行全量重建 ≈ 198ms，见 ADR-0013）。
///
/// **直接拼串，不经 `QStringList` + `join`**（架构审查候选 05）：形状逐字不变（见上面的
/// `时间戳 \n 分类 \n 附件条数 \n 附件项… \n 内容`），但少了两趟分配——每行真正要用身份时
/// 只算这一把（`RowPlan::ensurePlanKeys`），别处不再重算（实测见
/// 内部性能记录）。
inline QString timelineRowKey(const TimelineRow &row)
{
    // 预留一个保守容量：四个数字的十进制位 + 换行 + 内容 + 每项附件的类别号与路径。
    // 估大不碍事（QString 只多留一点容量），估小也只是多一两次增长。
    qsizetype reserve = row.content.size() + 32;
    for (const TimelineAttachment &attachment : row.attachments) {
        reserve += attachment.path.size() + 16;
    }
    QString key;
    key.reserve(reserve);
    // 数字直接写进栈上的小缓冲（`QString::number` 每次都会造一个临时 QString）。整段头部
    // 先在 char 缓冲里拼好，再**一次**转进 QString——没有附件时整把键只剩"头部 + 内容"
    // 两次 append（20k 行都要算一次，少几次 append 就是这条线上看得见的钱）。
    char header[64];
    char *cursor = header;
    const auto appendIntToHeader = [&header, &cursor](qint64 value) {
        const auto converted =
            std::to_chars(cursor, header + sizeof(header), value);
        cursor = converted.ptr;
    };
    appendIntToHeader(row.timestamp);
    *cursor++ = '\n';
    appendIntToHeader(row.type);
    *cursor++ = '\n';
    appendIntToHeader(row.attachments.size());
    *cursor++ = '\n';
    key.append(QLatin1StringView(header, int(cursor - header)));
    for (const TimelineAttachment &attachment : row.attachments) {
        char itemHeader[24];
        const auto converted =
            std::to_chars(itemHeader, itemHeader + sizeof(itemHeader), attachment.kind);
        key.append(QLatin1StringView(itemHeader, int(converted.ptr - itemHeader)));
        key += QLatin1Char('\n');
        key += attachment.path;
        key += QLatin1Char('\n');
    }
    key += row.content; // 内容放最后：它自己可以带换行
    return key;
}

/// 待存图片的**预览小图**（架构审查候选 05）：收下那一刻缩一次，预览重建时复用它。
///
/// 待存图片的**原图**必须留给保存与查看器（落盘字节 / 打开看到的都是它），所以小图是**另带
/// 一份**，不替换 `PendingAttachment::image`。收下时的缩放只做一次；预览重建只拿这份小图去
/// 量缩略图，不再把原图整张转成 `QPixmap` 再 `scaled`（12 MP 照片那一笔约 48 MB）。
///
/// 这里只有计数器与缩放函数（`pendingImage()` 在同一个头里用），不持有任何缓存：
/// 小图跟着 `PendingAttachment` / `Entry` 走，生命周期就是窗口手上那份待存列表。
namespace pending_preview
{

/// 预览小图的框：编辑卡 180x120 是三个落点里最大的那一档，待存预览（120x80）再按这个框
/// 等比缩一次即可。只缩不放的语义与 `ImageThumbnailMemo::sizeOf` 一致。
inline constexpr int kMaxWidth = 180;
inline constexpr int kMaxHeight = 120;

/// 进程内计数（只服务探针，与 `video_thumbs::decoderCalls()` 同一条约定）：
/// 收下时真缩了几张原图。
inline int g_scales = 0;
/// 预览重建时**用原图**造缩略图的次数（改前每重建一次、每张 +1；O(N²) 就长在这里）。
inline int g_originalUses = 0;
/// 预览重建时复用收下时那张小图的次数。
inline int g_thumbnailUses = 0;

inline int scales() { return g_scales; }
inline int originalUses() { return g_originalUses; }
inline int thumbnailUses() { return g_thumbnailUses; }

/// 原图 → 预览小图（按 `kMaxWidth x kMaxHeight` 等比缩）。空图原样返回，不计一次。
inline QImage scaled(const QImage &image)
{
    if (image.isNull()) {
        return QImage();
    }
    ++g_scales;
    if (image.width() <= kMaxWidth && image.height() <= kMaxHeight) {
        return image;
    }
    return image.scaled(kMaxWidth, kMaxHeight, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

/// 待存格在"小图还没解出来"时先摆的占位图：按文件头尺寸等比落进 `kMaxWidth x kMaxHeight`
/// （只缩不放）。它只是**几何**——像素回来之后由 `AttachmentPreviewArea::setPendingPreview()`
/// 换掉，所以颜色取中性、不画图标。
inline QImage placeholder(const QSize &sourceSize)
{
    QSize body = sourceSize;
    if (!body.isValid() || body.isEmpty()) {
        body = QSize(kMaxWidth, kMaxHeight);
    } else if (body.width() > kMaxWidth || body.height() > kMaxHeight) {
        body = body.scaled(kMaxWidth, kMaxHeight, Qt::KeepAspectRatio);
    }
    QImage image(qMax(1, body.width()), qMax(1, body.height()),
                 QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(0xE5, 0xE7, 0xEB));
    return image;
}

} // namespace pending_preview

/// 界面上**还没落盘的一项附件**（添加面板 / 行内编辑卡手上的那批）。
///
/// 两种形态合成**一个列表**，因为**顺序 = 添加顺序**（规格第 15 条）：一次挑进来的
/// `[视频, 图片]` 就该按这个顺序排，分成"图片表 + 视频表"两个列表就会丢掉这个信息
/// （预览与落盘的顺序都会变成"图片在前"）。
///
/// 图片来源有两种：
///   - **粘贴 / 拖进来的位图**：`image` 就是原图，`preview` 是当场缩好的小图；
///   - **磁盘上的图片文件**（票 07 的批量入口）：`path` 是原路径，`image` **先空着**，
///     `preview` 是占位图。小图由工作线程按原路径解（`AttachmentImageLoader`），保存时
///     才解原图落盘（`resolvePending`）。这样一次拖几十张 24MP 照片不会先把它们全解码
///     挂在内存里，也不会把 UI 线程停住。
///
/// 视频与其它文件是**引用型**（规格第 3 条 / ADR-0032）：只记原路径，不复制进数据目录。
/// 下一个待存项的稳定 token（进程内单调、从 1 起）。只在构造时取一次；复制结构体不重取。
inline quint64 nextPendingToken()
{
    static std::atomic<quint64> next{0};
    return next.fetch_add(1, std::memory_order_relaxed) + 1;
}

struct PendingAttachment
{
    int kind = AttachmentKind::kImage;
    /// 引用型（视频/其它文件）：磁盘上的原路径；**图片文件**：解码来源的原路径；
    /// 粘贴的位图：空。原路径**永不删除**（它不是自产附件）。
    QString path;
    /// 图片：已经拿在手上的完整位图。粘贴的位图恒有；磁盘图片在保存前可以为空
    /// （原图只在 `resolvePending` 那一刻解，见文件头）。
    QImage image;
    /// 图片：预览小图；磁盘图片在小图解出来之前是**占位图**（`previewReady = false`）。
    /// 保存 / 查看器仍用原图（`image` 或 `path`）；这一份只给预览/编辑卡量缩略图（候选 05）。
    QImage preview;
    /// 图片文件头读到的原尺寸：占位格按它定比例（0 = 未知，退回 4:3）。
    QSize sourceSize;
    /// 预览是不是**真的像素**（false = 还是占位图）。只有磁盘图片会经历这个中间态；
    /// 粘贴的位图与小图解完之后恒为 true。探针与"要不要起后台解码"都读它。
    bool previewReady = false;
    /// **进程内稳定身份**（候选 05b）：控件 key 与删除回调用它认项，不再拿"第几项"当身份。
    /// 在构造那一刻取一次（`pendingImage` / `pendingImageFile` / `pendingReference` 每次调用都
    /// 是一个新值），随后随结构体复制而保持不变；插入 / 删除别项不会让它移位。
    ///
    /// **不参与 `operator==`**：去重口径仍然只看图像 / 路径（`setPending` 的"同一批内容早退"
    /// 与调用方的相等判断都不受它影响）。同一张图挂两次 = 两次构造 = 两个 token、两项。
    quint64 token = nextPendingToken();

    bool operator==(const PendingAttachment &other) const
    {
        // `previewReady` / `preview` 也要看：后台解出来的小图会替换占位图，若这里当作"没变"，
        // 面板开合时 `setPending` 会早退，控件停在占位图上。`token` 仍不参与（见上面那条）。
        return kind == other.kind && path == other.path
               && image.cacheKey() == other.image.cacheKey()
               && preview.cacheKey() == other.preview.cacheKey()
               && previewReady == other.previewReady;
    }
};

/// 待存项的**稳定键**（`ImageStrip::Item::key` 与删除回调都用它）。
/// 前缀是控制字符，与 `pendingImageToken` 同一套约束：撞不上任何真实路径或编辑器下标。
inline QString pendingAttachmentKey(const PendingAttachment &pending)
{
    return QStringLiteral("\x01pending-item:%1").arg(pending.token);
}

/// 还没落盘的新图在身份里的**令牌**（它还没有落盘路径）。
///
/// 用 `PendingAttachment::token`（构造时取一次），**不再用位图的 cacheKey**：图片从文件
/// 进来时位图要等后台线程才解出来（`image` 前几拍是空的），拿 cacheKey 会把所有占位图算成
/// 同一个身份；而且同一张图复制两份时 cacheKey 相同、token 不同，"两项"与"一项"才分得开。
/// 前缀是**控制字符**：Windows 文件名不允许 0x00–0x1F，所以它撞不上任何真实路径
/// （与"附件路径里不会有换行"是同一条系统约束的两个用法）。
inline QString pendingImageToken(const PendingAttachment &pending)
{
    return QStringLiteral("\x01pending:%1").arg(pending.token);
}

/// 待存项键 → 当前下标（删除回调拿到的键可能来自插入 / 删除之前，必须现场换算）。
/// 找不到返回 -1（那一项已经不在了：重复点击 / 列表已被换掉）。
inline int pendingIndexOfKey(const QList<PendingAttachment> &pending, const QString &key)
{
    for (int i = 0; i < pending.size(); ++i) {
        if (pendingAttachmentKey(pending.at(i)) == key) {
            return i;
        }
    }
    return -1;
}

/// 稳定 token → 当前下标（后台解码回来时按 token 认项：用户可能已经删掉前面几项）。
inline int pendingIndexOfToken(const QList<PendingAttachment> &pending, quint64 token)
{
    for (int i = 0; i < pending.size(); ++i) {
        if (pending.at(i).token == token) {
            return i;
        }
    }
    return -1;
}

/// 界面上还没落盘的一张图片（**位图已经在内存里**：粘贴 / 拖进来的一张图）。
inline PendingAttachment pendingImage(const QImage &image)
{
    PendingAttachment pending;
    pending.kind = AttachmentKind::kImage;
    // 原图留给保存 / 查看器；预览另带一张收下时缩好的小图（候选 05）——预览重建只缩这一份，
    // 不再把原图整张转 `QPixmap` 再 `scaled`。粘贴与文件挑进来共用这一处。
    pending.image = image;
    pending.preview = pending_preview::scaled(image);
    pending.sourceSize = image.size();
    pending.previewReady = !pending.preview.isNull();
    return pending;
}

/// 界面上还没落盘的一张图片（**磁盘上的文件**）：只记原路径 + 文件头尺寸 + 占位图，
/// 位图由后台线程解小图、保存时才解原图。`sourceSize` 来自 `QImageReader::size()`（只读头）。
inline PendingAttachment pendingImageFile(const QString &path, const QSize &sourceSize)
{
    PendingAttachment pending;
    pending.kind = AttachmentKind::kImage;
    pending.path = path;
    pending.sourceSize = sourceSize;
    pending.preview = pending_preview::placeholder(sourceSize);
    pending.previewReady = false;
    return pending;
}

/// 一批还没落盘的位图 → 待存项（粘贴 / 从浏览器拖一张图走它）：顺序不变、位图原样带着。
inline QList<PendingAttachment> pendingImages(const QList<QImage> &images)
{
    QList<PendingAttachment> pending;
    pending.reserve(images.size());
    for (const QImage &image : images) {
        pending.append(pendingImage(image));
    }
    return pending;
}

/// 界面上还没落盘的**引用型**附件（视频/其它文件：只记原路径，规格第 3 条）。
inline PendingAttachment pendingReference(int kind, const QString &path)
{
    PendingAttachment pending;
    pending.kind = kind;
    pending.path = path;
    return pending;
}

/// 从**待存列表**里删掉一项之前要不要问一句（需求第 4 条那条规矩：自产的附件移除时它的文件会
/// 一起被删，所以要确认）。
///
/// 待存项里只有**录音**是自产而且**已经落在磁盘上**的（图片还没落盘、引用型住数据目录
/// 之外），所以只有它要问——而且这一问是有实质的：不问就是**当场**删掉一个用户刚录的文件。
/// 判来源用的是唯一那条判据（`attachmentSourceOf` → 核心的 `attachments::source_of`），
/// 不按类别分叉：`kImage` 那一条单独排除，是因为"图片还没落盘"这件事与来源无关。
inline bool pendingRemovalNeedsConfirmation(const PendingAttachment &pending)
{
    if (pending.kind == AttachmentKind::kImage) {
        return false; // 还没落盘：位图在内存里，没什么可删的
    }
    return attachmentSourceOf(pending.path) == AttachmentSource::SelfProduced;
}

/// 待存项 → 它在附件列表里的那一项：图片还没有落盘路径，用一个**令牌**占位
/// （`pendingImageToken(pending)`，用构造时的稳定 token——"正在预览的样子"因此也能算键，
/// 且文件图在预览还没解出来时不会与别的占位图撞车）；引用型就是它的原路径。
inline TimelineAttachment attachmentOfPending(const PendingAttachment &pending)
{
    if (pending.kind == AttachmentKind::kImage) {
        return TimelineAttachment{AttachmentKind::kImage, pendingImageToken(pending)};
    }
    return TimelineAttachment{pending.kind, pending.path};
}

/// 待存项列表 → 附件列表（顺序不变）。
inline QList<TimelineAttachment> pendingAsAttachments(const QList<PendingAttachment> &pending)
{
    QList<TimelineAttachment> attachments;
    attachments.reserve(pending.size());
    for (const PendingAttachment &item : pending) {
        attachments.append(attachmentOfPending(item));
    }
    return attachments;
}

/// 编辑卡"正在预览的附件"：留下的已存附件留在原位，待存项接在末尾（图片带令牌）。
///
/// 编辑卡渲染的是"已存附件 + 刚加进来还没落盘的那些"，而这一行的身份要按**正在预览的样子**
/// 算——附件一变（插一张图、加一个视频、点缩略图的 ✕ 删一项）身份就变，编辑卡当场重建。
/// 直接拿 `m_rows` 里那一行算是不行的：那里还是编辑之前的样子。
///
/// **一类都不能漏**：从判据里漏掉一类，等于把"判据看不出这类变化"那条老毛病请回来
/// （例如编辑期间监视器换掉了别的附件，卡片却不知道自己该重建）。
inline QList<TimelineAttachment> previewAttachments(const QList<TimelineAttachment> &stored,
                                                    const QList<TimelineAttachment> &keptAttachments,
                                                    const QList<PendingAttachment> &pending)
{
    return attachmentsAfterEdit(stored, keptAttachments, pendingAsAttachments(pending));
}

/// 编辑卡"正在预览的那一行"的**身份键**：附件换成正在预览的样子之后，走同一套 `timelineRowKey`。
///
/// 纯函数（行进去、键出来，不读窗口成员）：这样"附件一变身份就变"这条判定本身测得到，
/// 窗口只负责把"编辑中的那一行 + 它手上的附件"喂进来（见 `TimelineWindow::currentRowKey`）。
inline QString previewRowKey(const TimelineRow &stored, const QList<TimelineAttachment> &keptAttachments,
                             const QList<PendingAttachment> &pending)
{
    TimelineRow previewed = stored;
    previewed.attachments = previewAttachments(stored.attachments, keptAttachments, pending);
    return timelineRowKey(previewed);
}

/// 列表的筛选与排序条件（原先散在 TimelineWindow 的 5 个成员上）。
struct TimelineFilter
{
    QString search;                        // 子串匹配 content 或附件名；空 = 不筛选（票 11）
    int type = kAllKinds;                  // kAllKinds=全部，否则是 TimelineKind 的编号
    QDate startDate;                       // 无效 = 不限；否则含当天 00:00:00
    QDate endDate;                         // 无效 = 不限；否则含当天 23:59:59
    bool descending = true;                // 按当前设计：默认倒序
};

/// **这一行命中筛选条件吗**（分类 / 搜索 / 起止日期；不看排序）。
///
/// 它是 `visibleTimelineRows()` 的逐行判据，单独露出来是给"写完只补一行"用的
/// （架构审查候选 03）：界面手上已经有一份计划，写完要知道"这一行还该不该在计划里"，
/// 不能为了答这一个问题把整份行重筛一遍。两份实现会让"整份重载"与"补一行"分家。
bool timelineRowMatchesFilter(const TimelineRow &row, const TimelineFilter &filter);

/// 按 `filter` 筛出可见行的**下标**并排序（筛选并排序）。
///
/// 纯函数：不读窗口状态、不碰控件。排序用 `stable_sort`，因此同一时间戳的行保持输入顺序
/// （输入是核心按 DFS 序给出的快照，保持稳定可避免"顺序看起来随机"）。
///
/// **窗口用这一份**：筛选/搜索每次重建都要扫整份 `m_rows`，而 `TimelineRow` 里带着正文
/// 与附件列表；先把下标筛出来、只对 int 排序，窗口再按下标建计划，就少复制一整份行
/// （20k 行实测省下约 1.2ms/轮）。
/// 返回的是**输入列表里的位置**，不是 `TimelineRow::index`（两者在增删后可能不同）。
QList<int> visibleTimelineIndexes(const QList<TimelineRow> &rows, const TimelineFilter &filter);

/// 按 `filter` 筛出可见行并排序（筛选并排序）。给测试、探针与
/// "需要整行副本"的调用方用；实现与 `visibleTimelineIndexes` 同源，不会各排一遍。
QList<TimelineRow> visibleTimelineRows(const QList<TimelineRow> &rows, const TimelineFilter &filter);

/// 探针（`--debug-timeline-search`）：搜索那一拍里**逐行匹配循环**的耗时与命中集合。
///
/// 只服务探针：生产路径上每次整表筛选只有一次 `active` 判定（不是每行），`reset()` 之后
/// `visibleTimelineIndexes()` 才计时。计时**不含排序**（排序口径没变，混进来就分不清
/// "匹配省了多少"）；`hitDigest` 是命中下标按顺序算的 FNV-1a，同一夹具上改前改后逐项对比
/// 它就是"命中行集合一致"的判据（下标是 `rows` 里的位置，两次都必须相同）。
///
/// 命中集合用摘要而不是整串下标：20k 行夹具上宽词（如 "record"）会命中两万行，把两万个
/// 数字写进报告既没人读也比对不了；摘要 + `hits` + `scans` 足以发现任何一项不一致。
namespace timeline_search_probe
{

struct Snapshot
{
    qint64 matchNs = 0; // 逐行匹配循环的累计耗时
    int calls = 0;      // 计时窗口里调用了几次 visibleTimelineIndexes
    int scans = 0;      // 逐行判过多少行（各次之和）
    int hits = 0;       // 命中多少行（各次之和）
    int lowerBuilds = 0; // 这一窗口里为缓存造了几份 lowercase（正文按行 / 附件名按项）
    quint64 hitDigest = 14695981039346656037ULL; // 命中下标序列的 FNV-1a
};

/// 清零并开始计时（直到 `take()`）。
void reset();
/// 停止计时并交出累计值。
Snapshot take();

} // namespace timeline_search_probe

} // namespace jiwei
