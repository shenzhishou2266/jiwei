// 分析板的一套字号 / 字重（画布与两侧栏共用）。
//
// 板面信息密度高、小字多，之前各处直接写 8.5 / 9 / 9.5 / 10 / 10.5 / 11 / 12 / 13：
// 同一层信息换个文件就换一个字号，加上全像素提示（main.cpp 的全局 PreferFullHinting）
// 在小字号中文上把笔画吸附到像素格，笔宽一会儿 1px 一会儿 2px——看起来就是“文字粗细
// 明暗不一”。这里把口径收成一套整数档位，并统一用**不做像素提示**的字体：
// 小字号按真实轮廓抗锯齿，笔画均匀，边缘干净（与 `Theme::chipLabelFont` 同一条理由）。
//
// 颜色仍由 Theme 角色决定：标题用 TextPrimary、正文 TextSecondary、辅助信息
// TextTertiary；字号只负责层次，不再让“正文和标题一样大、只有颜色差一点”互相打架。
#pragma once

#include <QApplication>
#include <QColor>
#include <QFont>
#include <QLabel>
#include <QWidget>

#include "theme/Theme.h"

namespace jiwei
{
namespace board_type
{

/// 板标题（窗口标题栏那一行）。
inline constexpr int kWindowTitle = 15;
/// 栏目标题：素材 / 结论与行动 / 区域标题。
inline constexpr int kSectionTitle = 13;
/// 卡片标题（引用卡的文件名、时间线条目标题等）。
inline constexpr int kCardTitle = 13;
/// 卡片正文、输入框正文、右栏卡片正文。
inline constexpr int kBody = 12;
/// 行标题、提示、次要正文。
inline constexpr int kLabel = 11;
/// 徽标 / 计数 / 极小的辅助信息。
inline constexpr int kMicro = 10;
/// 工具按钮、tab、搜索框。
inline constexpr int kControl = 12;

/// 板内统一字体：整数像素 + 不做像素提示 + 不做次像素抗锯齿。
inline QFont font(int pixelSize, QFont::Weight weight = QFont::Normal)
{
    QFont value = QApplication::font();
    value.setPixelSize(pixelSize);
    value.setWeight(weight);
    value.setHintingPreference(QFont::PreferNoHinting);
    value.setStyleStrategy(
        QFont::StyleStrategy(value.styleStrategy() | QFont::NoSubpixelAntialias));
    return value;
}

/// 设到控件上。**样式表里不要再写 font-size / font-weight**：QSS 会重新解析控件
/// 字体并把上面的 hintingPreference 丢掉（`Theme::chipLabelFont` 的文件头记过同一件事）。
inline void apply(QWidget *widget, int pixelSize, QFont::Weight weight = QFont::Normal)
{
    if (widget != nullptr) {
        widget->setFont(font(pixelSize, weight));
    }
}

inline void apply(QLabel *label, int pixelSize, QFont::Weight weight = QFont::Normal)
{
    if (label != nullptr) {
        label->setFont(font(pixelSize, weight));
    }
}

/// 板面“辅助文字”的颜色：提示、路径、计数、卡片底部那行。
///
/// 亮色下接近 TextTertiary（#6E7684，比正文淡一档）；暗色下 TextTertiary 在 #1C1C1E 上
/// 只有约 2.6:1 的对比度，缩到 11px 几乎看不见。`ThemeColor::MutedText` 把这两档
/// 收成一个主题角色：亮 #6E7684 / 暗 #9A9AA0。两个值都**刻意与其它主题色不相等**，
/// 这样 `Theme::apply` 换主题时能无歧义地把样式表里的旧色替换成新色（若与
/// TextTertiary / TextSecondary 同值，会按先出现的角色替换，切一次主题层次就漂）。
inline QColor mutedInk()
{
    return Theme::color(ThemeColor::MutedText);
}

} // namespace board_type
} // namespace jiwei
