// 探针的屏幕/截图辅助：整页抓取、重复文件名、平均亮度、上屏头几帧的连拍。
//
// 这几个函数同时服务「窗口与截图组」与剩余的诊断流程（`--debug-flash-startup`、`--page` 等），
// 所以从 `ProbeRunner.cpp` 的匿名命名空间提到这里——否则组一搬走就要复制一份。
#pragma once

#include <QString>

namespace jiwei
{

class MainWindow;

namespace probes
{
namespace screen
{

/// `--page <名字>` 抓取对应页面的完整内容并落盘（`StatsPage` / `SettingsPage` 各自
/// `grabFull()`：含滚动区未显示部分的离屏渲染）。
///
/// 收成自由函数是为了 `--grab-repeat`：周期抓取的回调会活过 `QTimer::singleShot`
/// 那一层栈帧，若把这段逻辑写成局部 lambda 再按值捕获，被捕获的那份内部的引用
/// （`window` / `pageName`）会指向已销毁的栈——第一次抓得出来、后续几次什么也不做。
void grabPageContent(MainWindow &window, const QString &pageName, const QString &target);

/// 重复导出/抓取时的第 n 个文件名：序号插在扩展名**之前**（`shot.png` → `shot.2.png`）。
///
/// 不能简单地在末尾追加：`shot.png.2` 的扩展名不再是 `png`，Qt 的图片插件按扩展名找
/// 编解码器，`QPixmap::save()` 会直接返回 false——实测就是"第一张写出来了、后面几张
/// 静默消失"。
QString repeatFileName(const QString &base, int index);

/// `--debug-flash` 用：以固定间隔连拍**合成后的屏幕**，逐帧记录详情对话框（没有详情时记主
/// 窗口）标题栏/客户区的平均亮度与客户区中心像素，前几帧连同整屏 PNG 一起留档。
///
/// 必须在目标窗口上屏之前启动——白闪只出现在最初几帧（系统擦背景与 Qt 第一帧绘制不在
/// 同一帧），等窗口画好再开拍就已经错过了。所以这个函数由调用方在"开窗口"之前调用。
void startFlashBurst(const QString &report, int frameCount, int intervalMs = 5);

} // namespace screen
} // namespace probes
} // namespace jiwei
