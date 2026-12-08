// 分析板来源栏的行几何（ADR-0103）：标题 / 元信息 / 「已在板上」/ 右侧 chip 各占哪一块。
//
// 纯口径：行高与各块矩形只由「有没有徽标」和一组字体度量决定，不建控件、不读主题。
// 模型 + delegate 与视图的点击命中都读这一份，所以「画在哪」与「点在哪」不会各算一套。
#pragma once

#include <QRect>

namespace jiwei
{

/// 由 delegate 从 `board_type` 的字体量好送进来；测试用固定值，不需要 QGuiApplication。
struct BoardSourceRowMetrics
{
    int titleHeight = 15;
    int metaHeight = 13;
    int badgeHeight = 12;
    int spacing = 2;
    int padding = 7;
    int textLeft = 8;
    int chipGap = 7;
    int chipRight = 6;
    int chipWidthAdd = 28;
    int chipWidthLocate = 44;
    int chipHeight = 22;
};

struct BoardSourceRowLayout
{
    QRect title;
    QRect meta;
    QRect badge; // 没有徽标时为空
    QRect chip;  // 「＋」/「定位」
    int rowHeight = 0;
};

/// 行本体高度（不含列表行距）。有「已在板上」时多一行徽标。
inline int boardSourceRowHeight(bool onBoard, const BoardSourceRowMetrics &metrics)
{
    int height = metrics.padding + metrics.titleHeight + metrics.spacing + metrics.metaHeight
        + metrics.padding;
    if (onBoard) {
        height += metrics.spacing + metrics.badgeHeight;
    }
    return height;
}

/// `row` 是这一行在列表里的矩形；`rowHeight` 由同一组度量算出，chip 竖直居中。
inline BoardSourceRowLayout boardSourceRowLayout(const QRect &row, bool onBoard,
                                                 const BoardSourceRowMetrics &metrics)
{
    BoardSourceRowLayout layout;
    layout.rowHeight = boardSourceRowHeight(onBoard, metrics);

    const int chipWidth = onBoard ? metrics.chipWidthLocate : metrics.chipWidthAdd;
    const int chipX = row.right() - metrics.chipRight - chipWidth + 1;
    const int chipY = row.top() + (layout.rowHeight - metrics.chipHeight) / 2;
    layout.chip = QRect(chipX, chipY, chipWidth, metrics.chipHeight);

    const int textRight = chipX - metrics.chipGap;
    const int textWidth = qMax(0, textRight - (row.left() + metrics.textLeft));
    const int textX = row.left() + metrics.textLeft;

    layout.title = QRect(textX, row.top() + metrics.padding, textWidth, metrics.titleHeight);
    layout.meta = QRect(textX, layout.title.bottom() + 1 + metrics.spacing, textWidth,
                        metrics.metaHeight);
    if (onBoard) {
        layout.badge = QRect(textX, layout.meta.bottom() + 1 + metrics.spacing, textWidth,
                             metrics.badgeHeight);
    }
    return layout;
}

} // namespace jiwei
