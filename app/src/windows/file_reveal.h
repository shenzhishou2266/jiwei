// "打开所在目录"这一步的**唯一实现**（`启动外部进程("explorer.exe", $"/select,\"{路径}\"")`）。
//
// 为什么单独一个模块：图片查看窗、视频播放窗、附件行（票 06）三处都要做同一件事，而这里是
// 本仓第三次写它——前两次的注释都写着"同一条"，那正是"同一口径三份实现"的样子
// （README 里那条规矩：加一处要同时改三处，漏一处不报错，只会表现成"某个窗口的打开目录没反应"）。
// 与 `windows/window_frame.h` 是同一类收拢：**收口径相同的那些**，各自的失败文案留在各自窗里。
//
// **路径里带空格时曾经一律退到"文档"**（用户报"视频播放器打开的好像是固定目录"）：判据本身没错，
// 是交给 explorer 的那一段命令拼错了——`"/select," + 路径` 作为一个参数交给 `QProcess` 时，Qt 按
// Windows 参数规则**把整段**（含空格）加上引号；而 `QProcess` 交给 `CreateProcess` 的命令行里
// 还带着程序名（`explorer.exe /select,"…"`），explorer 对这种形状的命令行会**把路径当成一个要
// 打开的文件**：命令行里没有空格时它恰好还能开目录，带空格时整段被引号包住，于是不报错地退到
// 默认的"文档"。图片查看窗看起来没事，只是因为它开的图片都在数据目录里、路径通常没有空格；
// 视频是引用型，原路径常带空格（录屏文件名就是 `屏幕录制 2026-… 123456.mp4`）。
//
// 所以现在**不再拼命令行**：走 Shell 的 `SHOpenFolderAndSelectItems`（见 `file_reveal.cpp`），
// 它收的是 PIDL、不经过 explorer 的命令行解析，也就没有引号这一层可错。
#pragma once

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QUrl>

namespace jiwei
{
namespace file_reveal
{

/// "打开所在目录"实际做到了哪一步（调用方据此说自己的那句话、探针据此记录动作）。
enum class RevealOutcome
{
    Selected,     // 文件在：资源管理器里**选中**它
    OpenedFolder, // 文件不在、但它所在的目录还在：退一步把目录打开
    NothingFound, // 文件与目录都不在了：什么都没做，由调用方去提示
};

/// 拉起资源管理器并选中 `path`（文件必须存在；不做存在性判断，那是调用方那一层的事）。
///
/// 返回"这一步发出去了没有"：它**不是**提示文案——三处的失败文案不一样，留在各自窗里。
/// 实现（`file_reveal.cpp`）用 Shell 的 `SHOpenFolderAndSelectItems`，不碰命令行引号。
bool startExplorerSelect(const QString &path);

/// 打开 `path` 所在目录。**不弹任何框、不返回文案**——三处的失败文案不一样
/// （图片查看窗说"图片文件不存在"、视频播放窗说"文件找不到了：<目录>"、附件行说"文件与所在目录
/// 都不在了"），那是各自窗里的呈现，收进来反而会让三处共用一句不像人话的话。
inline RevealOutcome revealInExplorer(const QString &path)
{
    if (QFileInfo::exists(path)) {
        startExplorerSelect(path);
        return RevealOutcome::Selected;
    }
    const QString folder = QFileInfo(path).absolutePath();
    if (QDir(folder).exists()) {
        // 打不开那个文件，但"带用户去它旁边"仍然有用（这正是三处原本一致的那一步）
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
        return RevealOutcome::OpenedFolder;
    }
    return RevealOutcome::NothingFound;
}

} // namespace file_reveal
} // namespace jiwei
