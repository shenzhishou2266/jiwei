// 分析板卡片正文样式的口径：字号 / 颜色 / 加粗 / 斜体 / 对齐。
//
// 数据在 `BoardCard`（`textSize` / `textColor` / `textBold` / `textItalic` / `textAlign`），
// 这里只回答“这份数据此刻画成什么字体、什么颜色、按哪边对齐”。卡面、就地编辑器与
// 右栏色点都读同一份，避免三处各写一遍默认值（ADR-0159）。
//
// 默认值刻意是“空/零”：旧板文件读进来仍用主题正文（12px、TextPrimary、左对齐）；
// 只有用户真改过才写进 JSON。
#pragma once

#include <QColor>
#include <QFont>
#include <Qt>
#include <QtGlobal>

#include "data/BoardModel.h"
#include "theme/Theme.h"
#include "windows/BoardTypography.h"

namespace jiwei
{
namespace board_card_style
{

/// 正文实际字号：0 = 跟随主题正文档位；落盘范围之外按两端夹住。
inline int textPixelSize(const BoardCard &card)
{
    if (card.textSize <= 0) {
        return board_type::kBody;
    }
    return qBound(kBoardCardMinTextSize, card.textSize, kBoardCardMaxTextSize);
}

/// 正文的字体（字号 + 粗细 + 斜体）。加粗用 DemiBold：与卡头标题同一档，
/// 不会在 10–24px 的小字上突然变成一整块黑。
inline QFont textFont(const BoardCard &card)
{
    QFont font = board_type::font(textPixelSize(card),
                                  card.textBold ? QFont::DemiBold : QFont::Normal);
    font.setItalic(card.textItalic);
    return font;
}

/// 正文颜色：用户自选色优先，空 / 坏颜色回退到主题正文色。
inline QColor textInk(const BoardCard &card)
{
    if (!card.textColor.isEmpty()) {
        const QColor custom(card.textColor);
        if (custom.isValid()) {
            return custom;
        }
    }
    return Theme::color(ThemeColor::TextPrimary);
}

/// 正文的水平对齐（只影响行内位置，不改变换行宽度）。
inline Qt::Alignment textAlignment(const BoardCard &card)
{
    switch (card.textAlign) {
    case BoardTextAlign::Center: return Qt::AlignHCenter;
    case BoardTextAlign::Right: return Qt::AlignRight;
    case BoardTextAlign::Left: break;
    }
    return Qt::AlignLeft;
}

} // namespace board_card_style
} // namespace jiwei
