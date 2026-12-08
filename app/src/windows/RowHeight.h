// **一条时间线条目行有多高**——立成口径（架构审查候选 2 的第 1 步）。
//
// 为什么需要它：`windows/TimelineWindow.cpp` 的行高今天**是建出来的涌现结果**——卡片、阴影、
// 正文控件、附件区的流式布局各自报自己的尺寸，加起来才是那一行的高度。于是"只建屏幕上的行"
// （真正的虚拟化）没有立足点：不把控件建出来，就不知道它多高，滚动范围与要摆的位置都算不出来。
//
// 这个模块把那笔账**提出来算**：给"这一行有什么、每张缩略图多大、正文多高、当前可用宽度"，
// 给回"它多高"。它**碰不到控件**（纯函数、直接测得到），也**不碰磁盘**——缩略图的尺寸由调用方
// 从文件头量好（`windows/ImageThumbnailMemo.h` 的 `sizeOf`）。
//
// 它的数字不是推的，是**量出来的**：`--card-attachments-probe` 的几何清单会把一行拆开打出来
// （时间戳 / 正文 / 附件区 / 流式布局的每一层），本文件里那些常量就是照着它钉的，测试里
// 三个用例直接用的是**真值**（93 / 221 / 630，见 `tests/RowHeightTest.cpp`）。
// 差一个像素在画面上只表现成"这一条比印象里高一点"，不会报错——所以它必须可对着真值断言。
#pragma once

#include <QFont>
#include <QList>
#include <QSize>

namespace jiwei
{
namespace row_height
{

/// 卡片内部的固定量（全部来自几何清单的真值，不是估的）。
struct CardMetrics
{
    /// 卡片自己的内边距 + 阴影余量，上下各一份（`内容区外边距 16` + 6 的余量）。
    int cardInset = 22;
    /// 时间戳与正文之间、正文与附件区之间那两条间距（`cardLayout->addSpacing(8)`）。
    int gap = 8;
    /// 时间戳那一行（12px 的 `QLabel`）实测 15。
    int timestampHeight = 15;
    /// 一条附件行（`其它文件` / 语音播放条）的高度：本体 36 + 行距 8。
    int attachmentRowHeight = 44;
    /// 附件区末尾那一行「展开更多 / 收起」（与正文那一行开关同一个高度口径：
    /// `card_text::toggleHeight(12px 字体)`）实测 21。
    int linkRowHeight = 21;
};

/// 这一行**看得见**的东西（看不见的不算——收起时藏起来的那些既不占高、也不该被算进来）。
struct VisibleParts
{
    /// 正文控件的高度（`CardText::heightForWidth(宽度)`，含它自己那一行「展开全文」）。
    /// 空正文传 0。
    int textHeight = 0;
    /// **看得见的**缩略图的本体尺寸（不含项边距）——顺序即摆放顺序。
    QList<QSize> thumbnailBodies;
    /// 缩略图排的可用宽度（流式布局按它决定一行放几张）。
    int stripWidth = 0;
    /// **看得见的**附件行数（语音 / 其它文件 / 丢失的附件）。
    int attachmentRows = 0;
    /// 末尾有没有那一行「展开更多 / 收起」（有藏起来的项时才有）。
    bool hasMoreLink = false;
};

/// 缩略图排在当前宽度下要占多高——**流式布局的复刻**（`FlowLayout`）。
///
/// 项之间没有间距，每项自己让出 `itemMargin`（`外边距 0,0,8,8`，所以项尺寸是
/// 本体 + 8）。折行判据与原实现逐字相同（`x + w > 宽度 - 1`），因为差 1px 会让"一行放几张"
/// 变样，而那正是高度算错的来源。
int thumbnailStripHeight(int stripWidth, const QList<QSize> &bodies, int itemMargin = 8);

/// 正文那一块的高度——与 `CardText::heightForWidth` **逐字相同**（行数 × 行距；被截断时再加
/// 末尾那一行「展开全文」，`card_text::toggleHeight`）。空正文 = 0。
///
/// 它必须与控件那份同源：两处各写一遍，估出来的行高就会与真值差几像素，而虚拟化的滚动位置
/// 差的正是这几像素。
int textHeight(const QString &text, int width, int maxLines, const QFont &font);

/// **便宜的**正文高度（不排版）：按字符类别估宽度、再折行，**故意偏高**。
///
/// 为什么需要它：`textHeight` 每行要两次 `QTextLayout`（`fit` + `naturalLines`），20k 行就是
/// 4 万次排版——这是"只建屏幕上的行"之后仍然慢的那一大笔。窗口外的行不需要像素级准确，
/// 只需要一个**不会把滚动范围算短**的估计；真正进入窗口时再用 `textHeight` 精确一遍。
///
/// 口径：ASCII 取 `QFontMetrics::averageCharWidth()`，非 ASCII 取"中"字的 advance；宽度再留
/// 12.5% 余量兜住按词换行。行数按 `maxLines` 截断，截断时加「展开全文」那一行。空正文 = 0。
///
/// **它必须偏高**：低估会让滚动范围短于内容（滚到底还有东西却滚不到），而偏高只表现为
/// 滚动条略长——ADR-0013 第 6 节已经接受"能往下滚进空白"。
int approximateTextHeight(const QString &text, int width, int maxLines, const QFont &font);

/// 这一行的总高（= 卡片控件的高度；行控件的高度与它相等，时间轴列是撑满的）。
int rowHeight(const VisibleParts &parts, const CardMetrics &metrics = CardMetrics{});

} // namespace row_height
} // namespace jiwei
