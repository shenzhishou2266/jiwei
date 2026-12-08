// 附件在卡片上的**呈现口径**（纯函数，票 06）：其它文件那一行要写的**名字**与"大小"文案，
// 以及**点一下**之后该给什么反馈。
//
// 为什么这三件事要单独成一个模块：它们都不是"这个文件是什么"（那是
// `windows/AttachmentKinds.h` 的扩展名表），而是"这一行上写什么字 / 点下去会发生什么"。
// 三样错了都**不会报错**：名字与大小写错只是难看（探针能核对画出来的那几个字，但错了不会红），
// 反馈判错则会让用户点了没反应。所以做成纯函数，测试直接钉住（与筛选/排序口径、统计页
// "与昨天相比"同一形态）。
//
// **名字那一件有第四个用户：搜索**（票 11）——不是顺手共用，而是这条口径的另一面：
// "卡片上写着的就是搜得到的"是一句产品承诺，两边各写一份取法就会漂移（卡片上写着 `报告.docx`，
// 搜"报告"却搜不出来，而且静默）。它落在**只依赖 QString / QFileInfo** 的这个头文件里，
// 所以筛选那一路（`TimelineRows.cpp`）引用它不会把 Theme 与控件一起拖进来。
//
// 与界面无关：本文件**不碰控件、不读磁盘**（这里的 `QFileInfo` 只用来切路径、不 stat；
// "这个文件有多大"由调用方量好再喂进来）。
#pragma once

#include <QFileInfo>
#include <QString>
#include <QtGlobal>

namespace jiwei
{
namespace attachment_display
{

/// 附件的**文件名**：路径的最后一段（`QFileInfo::fileName()` 的口径——驱动器前缀、`/` 与 `\`
/// 两种分隔符、尾随分隔符都按系统规矩认。**不自己切字符串**：这个仓库为"自己切路径"付过一次
/// 代价，见 `TimelineWindow.cpp` 里那条教训）。
///
/// **它是"名字"，不是"整条路径"**——这是搜索口径的要害：`D:/工作/报告.docx` 只该被"报告"或
/// "docx"命中，**不该**被"工作"命中。目录名不是用户挂着的那样东西的名字，拿它去命中就是
/// "搜一个目录名捞出一大片"（挂在同一个目录下的每一条记录都冒出来）。
///
/// 没有名字时返回**空串**（不在这里退回整条路径）：空路径、以分隔符结尾的路径、盘根都是这一档。
/// 写给用户看的名字走隔壁那个 `attachmentDisplayName`；**搜索只认这一个**（空名字命中任何
/// 非空搜索词都是误命中）。
inline QString attachmentFileName(const QString &path)
{
    return QFileInfo(path).fileName();
}

/// 附件的名字**写给用户看**的那一份：拿不到名字时**退回整条路径**（绝不写一个空名字）。
///
/// 它就是卡片上"图标 + 文件名 + 大小"那一行写着的名字，也是拖放被拒那句提示里、以及
/// "重新定位附件：…"标题里的名字——三处**共用这一份**，不再各写一遍
/// `QFileInfo(...).fileName()` 再加一处退回。
///
/// 与 `attachmentFileName` 的差别只有"拿不到名字"那一档：这里写整条路径，而搜索**不**拿整条
/// 路径去比。所以"卡片上写着什么"与"搜得到什么"在那一档上**有意不同**（写成一样，搜一个盘符
/// 或目录名就会把一堆记录捞出来）。
inline QString attachmentDisplayName(const QString &path)
{
    const QString name = attachmentFileName(path);
    return name.isEmpty() ? path : name;
}

/// 附件那一行右边的**人类可读文件大小**（1024 进制）。
///
/// 口径：
///   - 一个单位内**小于 10** 时留一位小数（`1.5 KB` / `9.8 MB`），否则取整（`20 KB` / `350 MB`）——
///     前者用来区分"1 KB 还是 9 KB"这种量级判断，后者的小数位只是噪声；
///   - 1024 以下按字节写 `B`；
///   - **未知大小（负数）= `--`**：这是"文件不在 / 量不出来"那一档。**不写 0 B**——
///     0 字节是"这个文件真的是空的"，与"根本没量到"是两件事，写成一样会骗人
///     （视频的时长角标 `--:--` 是同一条口径）。
inline QString fileSizeText(qint64 bytes)
{
    if (bytes < 0) {
        return QStringLiteral("--");
    }
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    static const char *const kUnits[] = {"KB", "MB", "GB", "TB", "PB"};
    constexpr int kUnitCount = 5;
    double value = double(bytes) / 1024.0;
    int unit = 0;
    while (value >= 1024.0 && unit < kUnitCount - 1) {
        value /= 1024.0;
        ++unit;
    }
    if (value < 10.0) {
        return QStringLiteral("%1 %2")
            .arg(QString::number(value, 'f', 1))
            .arg(QLatin1String(kUnits[unit]));
    }
    return QStringLiteral("%1 %2")
        .arg(qint64(value + 0.5))
        .arg(QLatin1String(kUnits[unit]));
}

/// 点一下"其它文件"之后该给什么反馈。
enum class AttachmentOpenFeedback
{
    None,                // 交给系统关联程序了：不打扰
    FileMissing,         // 文件不在（改名 / 移走 / 拔盘）：说清是哪一条
    NoAssociatedProgram, // 文件在，但系统没有能打开它的程序
};

/// 反馈的**唯一判据**。两个输入都是"做那件事得到的结果"，不是猜的：
/// `fileExists` = 落盘前 `QFileInfo::exists()`；`systemAccepted` = `QDesktopServices::openUrl()`
/// 的返回值。
///
/// **文件不在优先于"没有关联程序"**：两种都失败时该说的是"文件找不到了"——用户去装一个程序
/// 也解决不了问题，说错了会把人引到错的路上。
inline AttachmentOpenFeedback openFeedbackFor(bool fileExists, bool systemAccepted)
{
    if (!fileExists) {
        return AttachmentOpenFeedback::FileMissing;
    }
    if (!systemAccepted) {
        return AttachmentOpenFeedback::NoAssociatedProgram;
    }
    return AttachmentOpenFeedback::None;
}

} // namespace attachment_display
} // namespace jiwei
