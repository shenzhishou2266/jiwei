// 时间线附件在数据/FFI 边界上的形状与编码：类别、`类别号,路径` 的编码与解码、FFI 参数口径。
//
// 这一套此前住在 `windows/TimelineRows.h`（与条目行、筛选排序口径同册）。搬到 `data/` 的
// 理由：时间线条目写入收进写会话（`GoalRepository::Edit` 的 `addTimelineEntry` /
// `updateTimelineEntry`，ADR-0039）之后，**数据层也要认识它们**——编码与解码在这两个入口里
// 做，调用点交给写会话的是"要写上去哪些附件"（`windows/TimelineRows.h` 仍转出这些名字，
// 既有调用点一个都不用改）。
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace jiwei
{

/// 附件类别（ADR-0031），数值与 Rust 核心 `AttachmentKind` 的磁盘编号一一对应。
/// **编号只增不改**：0=图片 1=视频 2=语音 3=其它文件。
///
/// 它与 `TimelineKind`（条目分类）是**两套互不相干的编号**：前者说"挂上来的是什么文件"，
/// 后者说"这条记录是什么性质"。
namespace AttachmentKind
{
inline constexpr int kImage = 0;
inline constexpr int kVideo = 1;
inline constexpr int kVoice = 2;
inline constexpr int kOther = 3;
} // namespace AttachmentKind

/// 附件在 FFI 边界上的**每项编码**：`类别号,路径`，项与项之间 `'\n'` 连接。
///
/// 解析**只按第一个分隔符切**，所以路径里出现逗号也不会被切错——这正是新编码相对
/// 旧的"换行连接的裸路径"要挡住的情形（ADR-0031 / 规格第 11 条）。
///
/// **路径里不能有换行**：换行是"项与项"的分隔符，所以它仍是这个表示成立的前提
/// （与旧编码同一条前提）。本仓的路径来自 `images/<uuid>.png`、用户挑的文件与录音，
/// 都不会含换行。
inline constexpr char kAttachmentFieldSeparator = ',';

/// 这个类别号是这一版认识的四类之一。
///
/// 读与写用**同一个判据**：解码时只收这四类（别的一律跳过），所以带回来的东西一定写得回去
/// ——核心的写入侧同样只收这四类，未知类别号会被拒绝。
inline bool isKnownAttachmentKind(int kind)
{
    return kind >= AttachmentKind::kImage && kind <= AttachmentKind::kOther;
}

/// 快照里的一条附件：类别 + 路径（与核心的 `Attachment` 同形状）。
struct TimelineAttachment
{
    int kind = AttachmentKind::kImage;
    QString path;

    /// 值语义（测试与"附件变没变"的比较都用它）。
    bool operator==(const TimelineAttachment &other) const
    {
        return kind == other.kind && path == other.path;
    }
};

/// 附件列表 → FFI 编码文本（每项 `类别号,路径`，`'\n'` 连接）。空列表 → 空串。
inline QString encodeTimelineAttachments(const QList<TimelineAttachment> &attachments)
{
    QStringList items;
    items.reserve(attachments.size());
    for (const TimelineAttachment &attachment : attachments) {
        items << QStringLiteral("%1%2%3")
                     .arg(attachment.kind)
                     .arg(QLatin1Char(kAttachmentFieldSeparator))
                     .arg(attachment.path);
    }
    return items.join(QLatin1Char('\n'));
}

/// FFI 编码文本 → 附件列表（顺序不变）。
///
/// 容错口径与核心一致：缺分隔符、类别不是数字、**未知类别号**、路径为空都跳过
/// （未知类别号在核心的读取侧就已经被丢掉了，这里再拦一次是为了"读与写同一个判据"）。
/// 注意**别的类别照样收**——界面虽然只用图片，但编辑一条记录时它身上别的附件必须原样带回去
/// （否则"改一下内容"会把它悄悄删掉）。
inline QList<TimelineAttachment> timelineAttachmentsFromText(const QString &text)
{
    QList<TimelineAttachment> attachments;
    if (text.isEmpty()) {
        return attachments; // 大多数时间线条目没有附件：连 split 都不做
    }
    const QStringList items = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    attachments.reserve(items.size());
    for (const QString &item : items) {
        const int separator = item.indexOf(QLatin1Char(kAttachmentFieldSeparator));
        if (separator <= 0) {
            continue; // 缺分隔符 / 类别为空
        }
        bool ok = false;
        const int kind = item.left(separator).toInt(&ok);
        if (!ok || !isKnownAttachmentKind(kind)) {
            continue;
        }
        const QString path = item.mid(separator + 1); // 只切第一个分隔符
        if (!path.isEmpty()) {
            attachments.append(TimelineAttachment{kind, path});
        }
    }
    return attachments;
}

/// 附件编码文本 → FFI 参数：**空 = NULL**（"没有附件"与"越界返回 NULL"可区分）。
///
/// 调用方必须持有 `utf8`（`QByteArray` 的所有权在这里，不能把临时量传进来）。
inline const char *attachmentArg(const QByteArray &utf8)
{
    return utf8.isEmpty() ? nullptr : utf8.constData();
}

/// 一条时间线条目在"写会话基线"里的指纹（FNV-1a 64；不是加密哈希，只用来判断
/// **界面手上那份 `m_rows` 与写会话刚打开的那棵树还是不是同一份**）。
///
/// 为什么要它（架构审查候选 03）：写完只改受影响的那一行、不整份重读，前提是"其它行没被
/// 别处改过"。写会话打开的是磁盘上的最新树，界面手上是上一次 `reload()` 的快照；两者的
/// 条目一条不差时才允许把返回值当补丁打上去，对不上就回落到整份 `reload()`（正确性优先）。
///
/// 认的字段与 `TimelineRow` / `timelineRowKey()` 同源：**存储下标 + 时间戳 + 分类 + 正文 +
/// 附件（类别 + 路径）**。下标也进来，是因为增删会让整批下标移位；只比内容会漏掉"两条
/// 一模一样的记录换了个位置"。
inline constexpr quint64 kTimelineDigestSeed = 1469598103934665603ULL;

inline void timelineDigestMixByte(quint64 &hash, quint8 byte)
{
    hash ^= quint64(byte);
    hash *= 1099511628211ULL;
}

inline void timelineDigestMixNumber(quint64 &hash, quint64 value)
{
    for (int i = 0; i < 8; ++i) {
        timelineDigestMixByte(hash, quint8((value >> (i * 8)) & 0xff));
    }
}

inline void timelineDigestMixText(quint64 &hash, const QString &text)
{
    timelineDigestMixNumber(hash, quint64(text.size()));
    const QChar *chars = text.constData();
    for (qsizetype i = 0; i < text.size(); ++i) {
        const ushort code = chars[i].unicode();
        timelineDigestMixByte(hash, quint8(code & 0xff));
        timelineDigestMixByte(hash, quint8(code >> 8));
    }
}

/// `previous` 是上一条累计出来的值（第一条传 `kTimelineDigestSeed`）。
inline quint64 timelineEntryDigest(quint64 previous, int index, qint64 timestamp, int type,
                                   const QString &content,
                                   const QList<TimelineAttachment> &attachments)
{
    quint64 hash = previous;
    timelineDigestMixNumber(hash, quint64(index));
    timelineDigestMixNumber(hash, quint64(timestamp));
    timelineDigestMixNumber(hash, quint64(type));
    timelineDigestMixText(hash, content);
    timelineDigestMixNumber(hash, quint64(attachments.size()));
    for (const TimelineAttachment &attachment : attachments) {
        timelineDigestMixNumber(hash, quint64(attachment.kind));
        timelineDigestMixText(hash, attachment.path);
    }
    return hash;
}

} // namespace jiwei
