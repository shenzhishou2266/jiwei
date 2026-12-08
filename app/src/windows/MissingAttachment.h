// **丢失附件**的呈现口径（票 08 / 规格第 14 条）：附件指向的文件被改名 / 移走 / 拔盘 / 换了
// 数据目录之后，卡片上要**标明**它——不是静默不显示，也不是静默摘掉。
//
// 这一票要回答三件事，三件都不该散在窗口里：
//   1. **哪些附件丢了**：判据是"解析出来的真实位置在不在"（怎么解析是
//      `attachment_store::attachmentFullPath` 的事：绝对原样、相对拼数据目录）；
//   2. **丢了的画成什么**：卡片上本来分两处呈现（图片/视频上缩略图排，其它文件成一行），
//      丢了一律**成一行**——没有画面可画的缩略图只会让人以为文件还在，而一行
//      "图标 + 文件名 + 文件找不到了"才说得清"它还在你的记录里，只是文件没了"；
//   3. **右键给哪些动作**：丢了的才多一项"重新定位"（指到新位置）。
//
// 三件都是**纯口径**：只碰列表与字符串，不碰控件、不读磁盘——"文件在不在"由调用方量好作为
// **事实**喂进来（与 `attachment_drop::FileFacts`、`data/SoundSources` 的 fileExists 同一条
// 做法：不纯的那一步只有一处，判定因此测得到）。所以测试直接调它们。
//
// **丢失不是"数据变了"**：`timelineRowKey`（行的数据身份）里没有"文件在不在"，因为它答的是
// "这是哪一条记录"。呈现形态因此另有一个指纹（`missingShape`）：它一变，窗口就把那一行的控件
// 换掉重建——否则"文件刚被删掉 / 刚被重新定位"这类变化会被按主键复用直接吞掉（界面上什么都
// 不发生，而那正是这一票要消灭的静默）。
#pragma once

#include "windows/TimelineRows.h"

#include <QString>
#include <QVector>

#include <functional>

namespace jiwei
{
namespace missing_attachment
{

/// 卡片上标明丢失附件的那句话。**只有这一份字面量**：附件行、视频播放窗、探针都读它——
/// 同一件事在界面上有三种说法，用户就得猜它们是不是一回事。
inline QString missingText()
{
    return QStringLiteral("文件找不到了");
}

/// "这个附件的文件在不在"——由调用方量好喂进来的事实（本模块不碰磁盘）。
using FileExists = std::function<bool(const TimelineAttachment &)>;

/// 这一批附件里**文件不在了**的那些（顺序不变）。
inline QList<TimelineAttachment> missingAttachments(const QList<TimelineAttachment> &attachments,
                                                    const FileExists &fileExists)
{
    QList<TimelineAttachment> missing;
    for (const TimelineAttachment &attachment : attachments) {
        if (!fileExists(attachment)) {
            missing.append(attachment);
        }
    }
    return missing;
}

/// "这一批附件里**哪一项去哪一组**"（缩略图排 / 行区）不在本模块：那是**附件区**的口径
/// （`windows/AttachmentArea.h` 的 `attachment_area::plan`，ADR-0042）——它按"文件在不在"
/// 与类别把项分成两组、组内保持添加顺序。这里只留"丢失"那一半：哪些丢了
/// （`missingAttachments`）与它在呈现形态里的指纹（`missingShape`）。

/// 这一批附件里"丢了哪些"的**指纹**（呈现形态的一部分，不是数据身份）。
///
/// 窗口把它挂在行控件上（`jiweiRowMissing`），下一轮重建时与当前值比：不同就把那一行**换掉**。
/// 复用只按主键（数据身份）+ 编辑形态判，文件在不在两条都不含——不比这个指纹，"文件刚被删掉"
/// 或"刚重新定位好"就完全看不出来，界面停在旧样子上（静默）。
inline QString missingShape(const QList<TimelineAttachment> &attachments,
                            const FileExists &fileExists)
{
    return encodeTimelineAttachments(missingAttachments(attachments, fileExists));
}

/// 附件那一行右键能做的事（票 06 的四项 + 票 08 的"重新定位"）。
///
/// 顺序是需求第 4 条定的（**"打开"首项**），"重新定位"排在分隔符之前、"从条目移除"留在最后
/// ——它是个破坏性动作，压在末尾才不容易误点。
enum class AttachmentAction
{
    Open,
    RevealInFolder,
    CopyPath,
    Relocate, // 只有文件丢了、而且**有人接这一项**时才出现
    Remove,
};

/// 动作的**一行**：动作 + 稳定名字 + 菜单上的文字。
///
/// 一档一行，**只有这一张表**（`actionSpecs()`）：加一个动作 = 加一行 + 在行控件里给它一个
/// 落点（那是"行为"，必须有实现，编译器按 `switch` 盯着）。文字与稳定名字分开写两份表就会
/// 漂移成"探针说 `relocate`、菜单上写着别的"。
struct ActionSpec
{
    AttachmentAction action;
    const char *name; // ASCII，探针与端到端脚本按它断言（中文文案会随界面改）
    const char *label; // 菜单上的文字（`QAction::text()`）
};

inline const QVector<ActionSpec> &actionSpecs()
{
    static const QVector<ActionSpec> kSpecs = {
        {AttachmentAction::Open, "open", "打开"},
        {AttachmentAction::RevealInFolder, "revealInFolder", "打开所在目录"},
        {AttachmentAction::CopyPath, "copyPath", "复制路径"},
        {AttachmentAction::Relocate, "relocate", "重新定位"},
        {AttachmentAction::Remove, "remove", "从条目移除"},
    };
    return kSpecs;
}

/// 该给哪些动作（**唯一的判据**：菜单、探针、测试都读它）。
///
/// `relocatable` 由调用方算好：**文件丢了、而且这一处接得住"重新定位"**。少了后半句就会
/// 出现一个"点了什么都不发生"的菜单项——那比少一项更糟（用户以为程序坏了）。行控件算它的
/// 方式是 `!fileExists && 装了 relocate 回调`；添加面板里那些**还没落盘**的待存项就没装回调
/// （它们的文件是刚挑进来的、还在手上，指回新位置对它们没有意义——重新挑一次即可）。
inline QVector<AttachmentAction> attachmentActions(bool relocatable)
{
    QVector<AttachmentAction> actions{AttachmentAction::Open, AttachmentAction::RevealInFolder,
                                      AttachmentAction::CopyPath};
    if (relocatable) {
        actions.append(AttachmentAction::Relocate);
    }
    actions.append(AttachmentAction::Remove);
    return actions;
}

/// 动作 → 菜单上的文字（读 `actionSpecs()`）。
inline QString actionLabel(AttachmentAction action)
{
    for (const ActionSpec &spec : actionSpecs()) {
        if (spec.action == action) {
            return QString::fromUtf8(spec.label);
        }
    }
    return QString();
}

/// 动作 → **稳定名字**（读 `actionSpecs()`）。
inline const char *actionName(AttachmentAction action)
{
    for (const ActionSpec &spec : actionSpecs()) {
        if (spec.action == action) {
            return spec.name;
        }
    }
    return "";
}

/// "重新定位"之后的那份附件列表：把**一项**附件的路径换成新位置。
///   - **只换一项**（同一个位置可以挂着两项：手写数据或复制出来的条目）——用
///     `indexOf` + 替换，与 `keptAttachmentsAfterRemoval` 同一条"一项抵一项"的规矩；
///   - **位置与顺序不变**（规格第 15 条：顺序 = 添加顺序，"修好一个附件"不该把它挪到末尾）；
///   - **类别不变**：重新定位说的是"同一个文件搬到别处了"，不是"换一个附件"。所以图片指到新
///     位置之后仍是图片（哪怕新路径的扩展名对不上——那是用户的选择，界面不替他改类别）；
///   - 新路径是**用户挑的绝对路径**，于是这一项从此是**引用型**（应用永远不删它，ADR-0032）。
inline QList<TimelineAttachment> attachmentsAfterRelocation(
    const QList<TimelineAttachment> &attachments, const TimelineAttachment &relocated,
    const QString &newPath)
{
    QList<TimelineAttachment> updated = attachments;
    const int index = updated.indexOf(relocated);
    if (index < 0 || newPath.isEmpty()) {
        return updated; // 这一项已经不在了 / 没挑到文件：一项都不动
    }
    updated[index].path = newPath;
    return updated;
}

/// 核心交回的"要清哪些文件"里**真正该删的那些**（票 08 的验收："移除一个已经丢了的附件不碰
/// 磁盘上的任何文件"）。
///
/// 交回的清单已经过核心的两条判据（自产 + 整棵树里没人再指着），所以这里只问一件事：
/// **那个文件此刻在不在**。文件不在就跳过——`QFile::remove` 对不存在的路径本来就是空操作，
/// 但"什么都不删"不该只靠"删不掉"来成立（它是这一票的验收，得是看得见的一行判据）。
///
/// 丢了的附件（换了数据目录之后的自产附件就是这种）因此**一个文件都不碰**：它们解析出来的位置
/// 在当前数据目录里根本没有文件——而真身可能正躺在**旧**数据目录里，谁都不许动它。
inline QList<TimelineAttachment> deletableAttachments(const QList<TimelineAttachment> &cleanable,
                                                      const FileExists &fileExists)
{
    QList<TimelineAttachment> deletable;
    for (const TimelineAttachment &attachment : cleanable) {
        if (fileExists(attachment)) {
            deletable.append(attachment);
        }
    }
    return deletable;
}

} // namespace missing_attachment
} // namespace jiwei
