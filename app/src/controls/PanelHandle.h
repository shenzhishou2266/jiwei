// 分析板两侧栏的展开/收起钮（2026-11）：按钮跟着它控制的面板走，不再挤在头部。
//
// 两种形状只差一层底色：
//   - 面板标题旁：透明小方钮，悬停才浮出浅灰（收起）；
//   - 面板收起后：画布边缘的小圆钮，白底细描边（展开）。
//
// 只做外观与尺寸，点下去做什么由窗口接（与其它工具按钮同一条边界）。
#pragma once

#include <QPushButton>
#include <QString>

#include "theme/Theme.h"
#include "windows/BoardTypography.h"

class QWidget;

namespace jiwei
{

inline QPushButton *makePanelCollapseButton(const QString &glyph, const QString &tooltip,
                                            QWidget *parent = nullptr)
{
    auto *button = new QPushButton(glyph, parent);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(22, 22);
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
    button->setFocusPolicy(Qt::NoFocus);
    board_type::apply(button, 15);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                       " border-radius:5px; padding:0; }"
                       "QPushButton:hover { background:%2; color:%3; }")
            .arg(board_type::mutedInk().name(),
                 Theme::color(ThemeColor::HoverColor).name(),
                 Theme::color(ThemeColor::TextPrimary).name()));
    return button;
}

inline QPushButton *makeCanvasReopenButton(const QString &glyph, const QString &tooltip,
                                           QWidget *parent = nullptr)
{
    auto *button = new QPushButton(glyph, parent);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(26, 26);
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
    button->setFocusPolicy(Qt::NoFocus);
    board_type::apply(button, 15);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:13px; padding:0; }"
                       "QPushButton:hover { background:%4; color:%5; border-color:%5; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 board_type::mutedInk().name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::HoverColor).name(),
                 Theme::color(ThemeColor::AccentColor).name()));
    return button;
}

} // namespace jiwei
