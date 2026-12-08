// **窗口计算**：一列已知高度的行，视口滚动到某处时该建哪几行、上下各留多高的空档。
//
// 架构审查候选 2（"只建屏幕上的行"）的纯口径那一半。它不碰控件、不碰磁盘——**行高由调用方量好
// 送进来**（`windows/RowHeight.h` 算，图片尺寸从文件头读）。所以这一段直接测得到。
//
// 为什么要有它：时间线今天把**整条**时间线的行都建出来（400 行约 291 ms，而屏幕只看得见六行）。
// 真正的虚拟化要把窗口外的行收起来，于是必须回答两件事：
//
//   1. **该建哪几行**（`first..last`）：与视口相交的那些，上下各留一段余量；
//   2. **收起来的那部分怎么占位**（`topSpacer` / `bottomSpacer`）：它们**不建控件**，但总高度
//      必须照旧——否则滚动范围会变，用户滚到一半内容对不上。
//
// 占位的写法是**上下各一个空档**（不是每行一个占位控件）：布局里摆成
// `[上档][建出来的行…][下档]`，行距照旧由布局给。下面那两个数字就是让"总高不变"成立的那一份
// 算术（推导见 `compute` 的注释，测试里逐例断言）。
//
// 边界：一个都没建（视口在空白里）时 `last < first`，上下档把整列占住。
#pragma once

#include <QList>
#include <QVector>

namespace jiwei
{
namespace row_window
{

struct Window
{
    /// 要建的行（闭区间，下标进 `heights`）。`last < first` = 一行都不建。
    int first = 0;
    int last = -1;
    /// 上 / 下空档的高度（0 = 不摆那一个）。它们替掉收起来的那些行**以及它们之间的行距**。
    int topSpacer = 0;
    int bottomSpacer = 0;

    bool isEmpty() const { return last < first; }
};

/// `heights`：每一行的本体高度（不含行距），顺序即摆放顺序。
/// `gap`：行距（`m_listLayout` 的 spacing）。`offset`：视口顶部在**这一列**里的坐标（列顶 = 0）。
/// `viewport`：视口高度。`margin`：上下各多留多少（提前建一点，滚动时不至于空白）。
///
/// 摆放约定（与 `compute` 内部一致）：第 i 行的顶 = 前面所有行的高度 + 它们之间的行距；
/// 总高 = 所有行高 + `(N-1) * gap`。
Window compute(const QList<int> &heights, int gap, int offset, int viewport, int margin);

/// `compute` 的**前缀和**版本：`tops[i]` 是第 i 行的顶（含行距），`totalHeight` 是整列总高。
///
/// 滚动时行高不变（[ADR-0055](../adr/0055-估高分两档位置用便宜估计可见行才精确.md) 的位置
/// 模型每份计划只算一次），所以 tops 可以跨格复用；只要二分出 `first` / `last`，不必每次
/// 从第一行加到最后一行。`tops` 必须严格递增且与 `heights` 的长度一致。
Window computeFromTops(const QVector<int> &tops, int totalHeight, int gap, int offset, int viewport,
                       int margin);

} // namespace row_window
} // namespace jiwei
