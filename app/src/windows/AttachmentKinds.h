// 附件文件的**纯口径**：扩展名 → 附件类别（票 05）与 **扩展名 → 图标**（票 06，规格第 20 条）。
//
// 存在的理由：界面上有三处要回答同一个问题——"用户挑进来的这个文件是哪一类"：
//   1. 挑文件之后（图片要解码成位图并复制进数据目录、视频/其它文件只记原路径）；
//   2. 拖放之后（票 07 起这条入口接在同一处：`localFilesFromMime` → `pendingFromFiles`）；
//   3. 文件对话框的过滤器（列出哪些扩展名）。
// 三处各写一份"认得哪些扩展名"的表，就会漂移：加了 `.webm` 却只有一处认识，用户看到的就是
// "拖进来没反应"或"挑得到但归类错"。所以表与判定只有这一份。
//
// 票 06 起这里还有**第二张表**：扩展名 → 图标（Word / Excel / PPT / PDF / 文本 / 压缩包 / 未知兜底）。
// 它与类别表同住一个模块不是凑合：两者都是"这个文件是什么"的**纯读数**，而且都要在文件对话框
// 的过滤器里出现——分开住就会出现"挑得到、却没有图标"那种半截支持。
//
// **图标按主题色角色表达**（`iconRoleFor`，不是具体颜色）：测试断言的是角色，换主题不会让它变红
// （与统计页"与昨天相比"同一手法）；绘制本身在 `windows/AttachmentFileRow.h` 里（那是呈现）。
//
// **语音（`AttachmentKind::kVoice`）挑不出来**：它只能由应用内录音产生（票 09），
// 所以这里的判定**永远不会**返回 kVoice——挑进来的音频文件（mp3/m4a/wav…）是"其它文件"。
// 这条是刻意的：语音在卡片上是一条内联播放条，而"其它文件"是一行图标 + 文件名，
// 两者的呈现与打开方式都不同，不能让"挑一个 mp3"混进语音那一类。
//
// 与 `AttachmentKind` 的编号一样，这张表**只增不改**：扩展名是磁盘上数据的一部分。
#pragma once

#include "theme/Theme.h" // ThemeColor：图标按角色表达（换主题只重绘，不换表）
#include "windows/TimelineRows.h"

#include <QString>
#include <QStringList>
#include <QVector>

namespace jiwei
{
namespace attachment_kinds
{

/// 路径的扩展名：**小写**、**含点**（`"a.PNG"` → `".png"`）；没有扩展名时为空串。
///
/// 只认最后一个点之后的部分，且点必须出现在最后一段路径里——`"C:/我的.目录/报告"` 没有
/// 扩展名（点落在目录上），而 `"C:/我的.目录/报告.docx"` 是 `".docx"`。
inline QString extensionOf(const QString &path)
{
    const int slash = qMax(path.lastIndexOf(QLatin1Char('/')), path.lastIndexOf(QLatin1Char('\\')));
    const int dot = path.lastIndexOf(QLatin1Char('.'));
    if (dot <= slash || dot == path.size() - 1) {
        return QString();
    }
    return path.mid(dot).toLower();
}

/// 图片扩展名（与那一份一致：.jpg/.jpeg/.png/.bmp/.gif）。
///
/// **不在这里"顺手"加宽**：图片这一类的每一步都更重（解码成位图、复制进数据目录），
/// 只有本仓真能解码的几种才该进来（Qt 部署出去的 imageformats 是 gif/ico/jpeg/svg，
/// png/bmp 在 QtGui 里，没有 webp/tiff）。要加一种，改这一处即可，三处调用点都跟着变。
inline QStringList imageExtensions()
{
    return {QStringLiteral(".jpg"), QStringLiteral(".jpeg"), QStringLiteral(".png"),
            QStringLiteral(".bmp"), QStringLiteral(".gif")};
}

/// 视频扩展名：常见的容器格式（Qt 的 ffmpeg 后端能解的都在这里）。
///
/// 认不出的视频（例如 `.rmvb`）会落成"其它文件"，点开交给系统播放器——**这不是缺陷**：
/// 判据是"应用内能不能看"，而"能不能看"由后端决定，不由扩展名决定。
inline QStringList videoExtensions()
{
    return {QStringLiteral(".mp4"),  QStringLiteral(".m4v"), QStringLiteral(".mov"),
            QStringLiteral(".avi"),  QStringLiteral(".mkv"), QStringLiteral(".wmv"),
            QStringLiteral(".webm"), QStringLiteral(".flv"), QStringLiteral(".mpg"),
            QStringLiteral(".mpeg"), QStringLiteral(".ts")};
}

/// 路径 → 附件类别。**认不出的一律"其它文件"**（不返回 -1、不抛错）：
/// "这是哪一类"必须有答案，否则挂上来的东西没法呈现（票 06 会按扩展名给图标）。
inline int kindForPath(const QString &path)
{
    const QString extension = extensionOf(path);
    if (extension.isEmpty()) {
        return AttachmentKind::kOther;
    }
    if (imageExtensions().contains(extension)) {
        return AttachmentKind::kImage;
    }
    if (videoExtensions().contains(extension)) {
        return AttachmentKind::kVideo;
    }
    return AttachmentKind::kOther;
}

inline bool isImagePath(const QString &path)
{
    return kindForPath(path) == AttachmentKind::kImage;
}

/// 类别的**稳定名字**（`"image"` / `"video"` / `"voice"` / `"other"`）：探针报告与端到端脚本按它
/// 断言（与下面的 `iconName` 同一条理由：报告里要有一个机器可读的名字，中文那句是给用户看的，
/// 改一个字不该让脚本变红）。数值与核心的磁盘编号一一对应（`TimelineRows.h` 的 `AttachmentKind`）。
inline const char *kindName(int kind)
{
    switch (kind) {
    case AttachmentKind::kImage: return "image";
    case AttachmentKind::kVideo: return "video";
    case AttachmentKind::kVoice: return "voice";
    case AttachmentKind::kOther: return "other";
    }
    return "unknown";
}

// ---- 扩展名 → 图标（票 06 / 规格第 20 条）----
//
// "其它文件"那一行左边那个图标按扩展名给，一张**常见清单 + 未知兜底**：Word / Excel / PPT /
// PDF / 文本 / 压缩包，认不出来的一律兜底。
//
// **Freeplane 不单列**：需求第 9 条明确去掉了它的专属图标（讨论时就否了），它落**兜底**。
// 这一条被 `AttachmentKindsTest` 单独钉住——免得以后有人"顺手"给它补一个（那会让"哪张表说了算"
// 这件事重新变模糊，而它本来就是一个刻意留下的空白）。

/// "其它文件"那一行的图标类别。
enum class FileIcon
{
    Word,
    Excel,
    Slide, // PPT
    Pdf,
    Text,
    Archive,
    Unknown, // 兜底：认不出的扩展名（含 Freeplane 的 .mm）与没有扩展名的文件
};

/// 图标表的一行：一个图标类别 + 它的扩展名 + 它的名字 + 它的**主题色角色**。
///
/// **一类只有这一行**：加一类（或给某一类挪一个扩展名）就是加/改这一行。这一版之前它散在
/// "六张扩展名表 + 三个 switch"里——加一类要改八处，而漏一处不会报错，只会表现成
/// "某一类画出来和兜底一样"或"探针说 A、画的是 B"（本仓反复踩的就是这种静默漂移）。
struct FileIconFamily
{
    FileIcon icon;
    const char *name;       // 报告与排查用的稳定名字（"word"…）
    ThemeColor role;        // 图标的主题色角色（不是具体颜色）
    QStringList extensions; // 认得的扩展名（小写、含点）
};

/// 六个已知家族。**兜底不在表里**：它不是一个"家族"，而是"表里没有的都算它"——
/// 放进来会让"Freeplane 走兜底"读起来变成"Freeplane 属于 unknown 这一类"。
inline QVector<FileIconFamily> fileIconFamilies()
{
    return {
        {FileIcon::Word, "word", ThemeColor::StatusBlue,
         {QStringLiteral(".doc"), QStringLiteral(".docx"), QStringLiteral(".docm"),
          QStringLiteral(".dot"), QStringLiteral(".dotx"), QStringLiteral(".rtf"),
          QStringLiteral(".odt")}},
        {FileIcon::Excel, "excel", ThemeColor::StatusGreen,
         {QStringLiteral(".xls"), QStringLiteral(".xlsx"), QStringLiteral(".xlsm"),
          QStringLiteral(".xltx"), QStringLiteral(".csv"), QStringLiteral(".ods")}},
        {FileIcon::Slide, "slide", ThemeColor::StatusOrange,
         {QStringLiteral(".ppt"), QStringLiteral(".pptx"), QStringLiteral(".pptm"),
          QStringLiteral(".potx"), QStringLiteral(".odp")}},
        {FileIcon::Pdf, "pdf", ThemeColor::StatusRed, {QStringLiteral(".pdf")}},
        {FileIcon::Text, "text", ThemeColor::TextSecondary,
         {QStringLiteral(".txt"), QStringLiteral(".md"), QStringLiteral(".markdown"),
          QStringLiteral(".log"), QStringLiteral(".json"), QStringLiteral(".xml"),
          QStringLiteral(".ini"), QStringLiteral(".yaml"), QStringLiteral(".yml")}},
        {FileIcon::Archive, "archive", ThemeColor::Purple,
         {QStringLiteral(".zip"), QStringLiteral(".rar"), QStringLiteral(".7z"),
          QStringLiteral(".tar"), QStringLiteral(".gz"), QStringLiteral(".bz2"),
          QStringLiteral(".xz")}},
    };
}

/// 扩展名 → 图标。**认不出的一律兜底**（不返回"未知错误"、不抛错）。
inline FileIcon fileIconForExtension(const QString &extension)
{
    if (!extension.isEmpty()) {
        for (const FileIconFamily &family : fileIconFamilies()) {
            if (family.extensions.contains(extension)) {
                return family.icon;
            }
        }
    }
    return FileIcon::Unknown;
}

/// 路径 → 图标（与 `kindForPath` 同一条扩展名口径：只看最后一段的最后一个点）。
inline FileIcon fileIconForPath(const QString &path)
{
    return fileIconForExtension(extensionOf(path));
}

/// 图标表认得的**全部**扩展名（文件对话框那一组的来源）。
///
/// 与 `imageExtensions` / `videoExtensions` 拼出来的过滤器一样："挑得到"与"画得出图标"
/// 不会分家——往表里加一个扩展名，对话框跟着就能列出它。
inline QStringList otherFileExtensions()
{
    QStringList all;
    for (const FileIconFamily &family : fileIconFamilies()) {
        all += family.extensions;
    }
    return all;
}

/// 从磁盘挑来的**音频**文件也归"其它文件"（语音只能由应用内录音产生，见本文件开头），
/// 所以它们该和文档、压缩包一起出现在"其它文件"那一组里——否则用户只能靠"所有文件"去翻，
/// 而"挑一个 mp3"正是这一票要接住的情形之一。
///
/// 它们**不进图标表**：认不出的扩展名一律兜底图标，这是需求第 9 条定的。
inline QStringList pickedAudioExtensions()
{
    return {QStringLiteral(".mp3"),  QStringLiteral(".m4a"), QStringLiteral(".wav"),
            QStringLiteral(".aac"),  QStringLiteral(".flac"), QStringLiteral(".ogg"),
            QStringLiteral(".wma")};
}

/// 图标的**主题色角色**（规格第 20 条）：测试断言的是角色而不是颜色。
///
/// 六个家族的角色与兜底那一个**两两不同**：两个类别拿同一个角色，那一行的图标就分不出来了
/// （而"按扩展名给图标"的用处恰恰在于一眼认出是 Word 还是 PDF）。
inline ThemeColor iconRoleFor(FileIcon icon)
{
    for (const FileIconFamily &family : fileIconFamilies()) {
        if (family.icon == icon) {
            return family.role;
        }
    }
    return ThemeColor::TextTertiary; // 兜底：与视频"抽不出帧"的图标同一个角色
}

/// 图标的稳定名字（探针报告里写得出"这一行画的是哪一个图标"）。
/// 测试断言的是枚举与角色本身；这个名字只是给报告与排查用的。
inline const char *iconName(FileIcon icon)
{
    switch (icon) {
    case FileIcon::Word: return "word";
    case FileIcon::Excel: return "excel";
    case FileIcon::Slide: return "slide";
    case FileIcon::Pdf: return "pdf";
    case FileIcon::Text: return "text";
    case FileIcon::Archive: return "archive";
    case FileIcon::Unknown: return "unknown";
    }
    return "unknown";
}

/// 图标角色 → 角色名（只列图标表用到的那几个：列全是死代码）。
///
/// 它存在的理由是让**测试能把"角色"钉成字符串**：`iconRoleName(FileIcon::Word) == "StatusBlue"`
/// 与 `iconRoleFor(FileIcon::Word) == ThemeColor::StatusBlue` 两条一起断言，
/// "表改了、名字忘改"就漏不过去（探针报告读的也是这个名字）。
inline const char *iconRoleName(FileIcon icon)
{
    switch (iconRoleFor(icon)) {
    case ThemeColor::StatusBlue: return "StatusBlue";
    case ThemeColor::StatusGreen: return "StatusGreen";
    case ThemeColor::StatusOrange: return "StatusOrange";
    case ThemeColor::StatusRed: return "StatusRed";
    case ThemeColor::TextSecondary: return "TextSecondary";
    case ThemeColor::Purple: return "Purple";
    case ThemeColor::TextTertiary: return "TextTertiary";
    default: return "Other";
    }
}

/// 文件对话框的过滤器：同一份扩展名表拼出来（"挑得到"与"认得出"因此不会分家）。
///
/// **第一档是"全部支持的格式"**（票 07 加的）：这一票要的是"'添加附件'一次选多个**混合格式**"
/// ——只有"图片和视频 / 其它文件"两档时，想一次选"一张图 + 一个 docx"必须先切到"所有文件"，
/// 而那一档里混着一堆本应用挂不上的东西。它就是下面三档的**并集**，仍由同一张表拼出来。
///
/// 第二档是票 06 加的，**就叫"其它文件"**（不叫"文档"）：它装的是图标表认得的那些扩展名
/// **加上从磁盘挑来的音频**——按类别叫才与"挑进来会变成哪一类"对得上，而只写"文档"会让人
/// 以为音频还得靠"所有文件"去翻（需求第 1 条明确把挑来的音频算在其它文件里）。
/// **保留"所有文件"那一档**：任何扩展名都可能落成"其它文件"（认不出就走兜底图标），
/// 比"文件在列表里根本看不见"要好。
inline QString fileDialogFilter()
{
    const auto pattern = [](const QStringList &extensions) {
        QStringList globs;
        globs.reserve(extensions.size());
        for (const QString &extension : extensions) {
            globs << QLatin1Char('*') + extension;
        }
        return globs.join(QLatin1Char(' '));
    };
    return QStringLiteral("全部支持的格式(%1);;图片和视频(%2 %3);;其它文件(%4);;所有文件(*.*)")
        .arg(pattern(imageExtensions() + videoExtensions() + otherFileExtensions()
                     + pickedAudioExtensions()),
             pattern(imageExtensions()), pattern(videoExtensions()),
             pattern(otherFileExtensions() + pickedAudioExtensions()));
}

} // namespace attachment_kinds
} // namespace jiwei
