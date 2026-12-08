// 附件拖放的**纯口径**（票 07 / 需求第 4 条、规格第 25 条）：拖进来（或挑进来）的一个文件
// 挂不挂得上、挂不上时该说什么。
//
// 存在的理由：拖放这条路上"没反应"是**静默**的——用户拖进来一个文件夹，界面什么都不做，
// 没有报错、也没有任何提示（票 07 清单第 4 条要的正是"有可见反馈且不产生坏附件"）。
// 而"哪些文件不该挂"这件事有三处入口（拖放、文件对话框、探针），各写一份判定就会漂移：
// 一处拦下文件夹，另一处把它当成一个"其它文件"挂上去（卡片上出现一行没有大小的文件夹）。
//
// 与界面无关：本文件只做**判定与文案**（事实进去、结果出来），**不碰控件、不弹框**。
// `fileFactsFor` 是唯一的例外，也是本模块唯一碰磁盘的地方——它把"磁盘上到底什么样"
// 量成 `FileFacts`（调用方拿不到事实就没法判），判定本身仍是纯函数，测试直接钉住。
#pragma once

#include "windows/AttachmentDisplay.h" // attachmentDisplayName：那个名字只有一份取法（票 11）

#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QVector>

namespace jiwei
{
namespace attachment_drop
{

/// 一个候选文件在磁盘上的**事实**（由 `fileFactsFor` 量好，或测试直接给）。
struct FileFacts
{
    bool exists = false;
    bool isDirectory = false;
    qint64 size = 0; // 字节；文件不在 / 量不出来时是 0，所以判定顺序要紧
    bool readable = false;
};

/// 一个文件**为什么挂不上**（`Accept` = 挂得上）。
///
/// `UndecodableImage` 不在"事实"那一关产生：扩展名说是图片，但真的解码一次才知道解不解得开
/// （改名的 txt、损坏的 png）。它同样是"拖进来没反应"那一档，所以进同一份被拒名单。
/// 每个值在 `dropReasons()` 那张表里都有**一行**（名字 + 给用户看的那句话）。
enum class DropVerdict
{
    Accept,
    Missing,          // 拖进来时已经不在（被移走 / 删掉 / 拔盘）
    Directory,        // 是文件夹：文件夹不是附件（要挂的是里面的文件）
    Unreadable,       // 没有读权限（或正被别的程序独占）
    Empty,            // 零字节：挂上也没有内容
    UndecodableImage, // 扩展名是图片，但读不出图像
};

/// 事实 → 判定（**唯一判据**）。优先级：不在 → 文件夹 → 读不了 → 空文件 → 收下。
///
/// 顺序是口径的一部分，不是实现细节：Windows 上**目录的大小就是 0**，先问"空文件"会把每一个
/// 文件夹都说成"空文件"；而读不了的文件不去猜"它是不是空的"——读不了就是读不了。
inline DropVerdict verdictFor(const FileFacts &facts)
{
    if (!facts.exists) {
        return DropVerdict::Missing;
    }
    if (facts.isDirectory) {
        return DropVerdict::Directory;
    }
    if (!facts.readable) {
        return DropVerdict::Unreadable;
    }
    if (facts.size == 0) {
        return DropVerdict::Empty;
    }
    return DropVerdict::Accept;
}

/// 挂不挂得上。给调用方一个布尔口径，免得各自写 `!= Accept` 时漏掉以后新加的理由。
inline bool acceptable(DropVerdict verdict)
{
    return verdict == DropVerdict::Accept;
}

/// 一个被拒的文件（报告与反馈文案都用它）。
struct RejectedFile
{
    QString path;
    DropVerdict verdict = DropVerdict::Accept;
};

/// 一个候选文件：路径 + 它的事实 + "扩展名是图片时能不能认出图像"。
///
/// `decodable` 由调用方填（本模块不碰图片解码）：先按**只读文件头**判（`QImageReader::canRead()`）
/// ——扩展名说是图片、内容却连图像头都不是（改名的 txt、损坏的 png）与"是文件夹"一样是"挂不上"，
/// 所以它进同一份候选、由同一条判定决定——这样收下的与被拒的两边**顺序都还是用户给的顺序**
/// （"图片解不开"不必再补在后面）。头过了、像素却解不开（截断 / 坏块）由后台小图解码再撤项并报
/// `UndecodableImage`（同一个判定值，同一句话）。
struct CandidateFile
{
    QString path;
    FileFacts facts;
    bool decodable = true; // 非图片候选恒为 true（没人会去解它）
};

/// 候选 → 判定（**唯一判据**）：先问事实那一关（不在 → 文件夹 → 读不了 → 空文件），
/// 收下之后再问"扩展名是图片的话，真的解开了吗"。
///
/// 顺序仍是口径的一部分：事实那一关没过时不再去看解码结果——一个叫 `a.png` 的**文件夹**
/// 是文件夹，不是"解不开的图片"。
inline DropVerdict verdictFor(const CandidateFile &candidate)
{
    const DropVerdict facts = verdictFor(candidate.facts);
    if (facts != DropVerdict::Accept) {
        return facts;
    }
    return candidate.decodable ? DropVerdict::Accept : DropVerdict::UndecodableImage;
}

/// 一档"挂不上"的**一行**：判定值 + 报告里的稳定名字 + 给用户看的那句话。
///
/// **一档只有这一行**（与 `AttachmentKinds.h` 的 `FileIconFamily` 同一条理由）：判定、报告里的名字、
/// 给用户看的句子此前是三处（两个 switch + 测试里那份枚举）——加一档要改三处，漏一处不报错，
/// 只会表现成"探针说 directory、屏幕上却什么都不说"。`Accept` 也在表里，它的 `text` 是空串
/// （收下没有"理由"），`name` 照旧有——报告里要能写出"这一项是收下的"。
struct DropReason
{
    DropVerdict verdict;
    const char *name; // 报告与端到端脚本按它断言（`"directory"`）
    QString text;     // 给用户看的那句话；`Accept` 是空串
};

inline QVector<DropReason> dropReasons()
{
    return {
        {DropVerdict::Accept, "accept", QString()},
        {DropVerdict::Missing, "missing",
         QStringLiteral("这个文件已经不在了（被移走、改名或删掉了）")},
        {DropVerdict::Directory, "directory",
         QStringLiteral("这是一个文件夹，文件夹挂不上（把里面的文件拖进来）")},
        {DropVerdict::Unreadable, "unreadable",
         QStringLiteral("读不了这个文件（没有读权限，或它正被别的程序独占）")},
        {DropVerdict::Empty, "empty", QStringLiteral("这是一个空文件（0 字节），挂上也没有内容")},
        {DropVerdict::UndecodableImage, "undecodableImage",
         QStringLiteral("这张图打不开（文件可能损坏，或它其实不是图片）")},
    };
}

/// 判定 → 它那一行（**一定有一行**：表覆盖了 `DropVerdict` 的每一个值，有测试钉住）。
inline DropReason dropReason(DropVerdict verdict)
{
    for (const DropReason &reason : dropReasons()) {
        if (reason.verdict == verdict) {
            return reason;
        }
    }
    // 走到这里说明表漏了一档（那条测试会红）。给一个"没名字、没文案"的行，绝不假装"收下"——
    // 静默地把挂不上的东西收下，正是这一票要消灭的那类缺陷。
    return DropReason{verdict, "unknown", QString()};
}

/// 一档被拒理由的**那句话**（判定与文案同一个出处：报告里不能有第二份"为什么"）。
/// `Accept` 没有理由（空串）。
inline QString reasonText(DropVerdict verdict)
{
    return dropReason(verdict).text;
}

/// 一档判定的**稳定名字**（`"directory"` 这种）：探针报告与端到端脚本按它断言。
/// 中文那句是给用户看的（`reasonText`），改一个字不该让脚本变红——与 `AttachmentKinds.h`
/// 的 `iconName` 同一条理由。
inline const char *verdictName(DropVerdict verdict)
{
    return dropReason(verdict).name;
}

/// 被拒的一批 → 给用户看的那段话（一个都没被拒时是**空串**，界面据此决定弹不弹）。
///
/// 逐个文件说清"哪个、为什么"：只写一句"有些文件没能挂上"用户不知道是哪一个，
/// 而拖进去好几个文件时"到底哪几个没上"正是他要的答案。名字走**唯一那条口径**
/// （`attachment_display::attachmentDisplayName`：文件名，拿不到时退回整条路径）——用户刚拖
/// 进来的就是它，整条路径写在框里没人看（票 11 把它与卡片那一行、搜索收成一份）。
inline QString rejectionText(const QVector<RejectedFile> &rejected)
{
    if (rejected.isEmpty()) {
        return QString();
    }
    QStringList lines;
    lines.reserve(rejected.size() + 1);
    lines << QStringLiteral("下列文件没能挂上：");
    for (const RejectedFile &file : rejected) {
        lines << QStringLiteral("·「%1」%2")
                     .arg(attachment_display::attachmentDisplayName(file.path),
                          reasonText(file.verdict));
    }
    return lines.join(QLatin1Char('\n'));
}

/// 读磁盘：路径 → 事实（本模块唯一碰磁盘的地方）。打开一次文件来回答"读得了吗"——
/// `QFileInfo::isReadable()` 在 Windows 上看的是**只读属性**，判不出 ACL 拒读（本仓的端到端
/// 用 `icacls /deny` 真造了一个这样的文件），所以只能真的开一次。
///
/// **代价说清楚**：正被别的程序**独占**的文件也会开不开，于是它与"没有读权限"同样落进
/// `Unreadable`。这是刻意选的：这一票的验收要的是"没有读权限的文件有可见反馈"，而
/// `Unreadable` 那句话把两种情形都说出来了（"没有读权限，或它正被别的程序独占"）。
/// 想挂一个正在写入的文件，等它写完再拖。
inline FileFacts fileFactsFor(const QString &path)
{
    const QFileInfo info(path);
    FileFacts facts;
    facts.exists = info.exists();
    facts.isDirectory = info.isDir();
    facts.size = facts.isDirectory ? 0 : info.size();
    if (facts.exists && !facts.isDirectory) {
        QFile file(path);
        facts.readable = file.open(QIODevice::ReadOnly);
        if (facts.readable) {
            file.close();
        }
    }
    return facts;
}

} // namespace attachment_drop
} // namespace jiwei
