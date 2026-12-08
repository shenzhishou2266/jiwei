// 启动时的一次性字形预热：把**彩色 emoji 的字体回退**在首帧之后付掉。
//
// 为什么需要它（2026-10-23 的实测）：界面上用了 📝 / 🔍 / 🍅 / 🌊 这类彩色 emoji。
// 进程里**第一次**真的排版这样一个字符时，Qt 要走 Windows 的彩色字体回退，实测约
// **250–285 ms**，而且这笔钱落在“第一个显示 emoji 的页”的构造/上屏路径上——启动首帧
// 因此被它挡住。四个页面都在启动时构造，所以无论把 emoji 挪到哪一页，总有一页要付。
//
// 这笔钱只能付一次，也不能挪到线程（Qt 的字体库是 GUI 线程的）。能改的只有**什么时候付**：
//   - 页面构造期间不再把内容挂进滚动区（`GoalsPage` / `SettingsPage` 的 setWidget 推迟到
//     首次显示或启动预热），首帧因此不必等它；
//   - 首帧之后、`ADR-0072` 的空闲预热队列第一步调这里，在离屏 `QPixmap` 上画一次 emoji。
//     画完字体回退就初始化好了，后面真正建页面时不再付这笔钱。
//
// 用 `QPainter::drawText` 而不是建一个 QLabel：这条路径已经实测能触发同一笔回退
// （预热自身 ~284 ms，之后 GoalsPage 构造从 258 ms 降到 3.8 ms）。
//
// **不要把它挪到 `MainWindow` 构造之前**：那只是把 285 ms 从页面构造挪到启动更前面，
// 首帧仍然要等。它的位置必须是“首帧已经画完”之后。
#pragma once

#include <QApplication>
#include <QFont>
#include <QPainter>
#include <QPixmap>
#include <QString>

namespace jiwei
{
namespace glyph_warmup
{

/// 画一次界面上用到的彩色 emoji（幂等；第二次调用不做任何事）。
///
/// 只画有代表性的几个字号；字体回退的初始化是**按字体集合**的一次性成本，字号不改变它。
/// 这里把实际出现的字符都过一遍，免得某个字符落在另一套字体里还要再初始化一次。
inline void warmEmoji()
{
    static bool warmed = false;
    if (warmed) {
        return;
    }
    warmed = true;

    // 与页面里实际出现的彩色 emoji 同一组（📋 只在注释里，不算）。
    const QString sample = QStringLiteral("📝🔍🍅⏱️🔔🌊🧩🎨💾");

    // 只作离屏画布，不显示；尺寸足够放下这组字符即可。
    QPixmap canvas(720, 120);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::TextAntialiasing);

    // 页面里用到的两档字号：卡片标题/按钮（约 15–26px）与小标签（约 12–15px）。
    for (int pixelSize : {26, 15}) {
        QFont font = QApplication::font();
        font.setPixelSize(pixelSize);
        painter.setFont(font);
        painter.drawText(QRect(0, 0, canvas.width(), canvas.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, sample);
    }
}

} // namespace glyph_warmup
} // namespace jiwei
