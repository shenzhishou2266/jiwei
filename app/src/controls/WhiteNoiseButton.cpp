#include "controls/WhiteNoiseButton.h"

#include "theme/Theme.h"

namespace jiwei::session
{

WhiteNoisePresentation whiteNoisePresentation(bool enabled, bool playing,
                                              const QColor &inactiveColor)
{
    WhiteNoisePresentation result;
    result.visible = enabled;
    // 提示说的是"点下去会发生什么"，所以播放中显示"暂停白噪音"。
    result.tooltip = playing ? QStringLiteral("暂停白噪音") : QStringLiteral("播放白噪音");
    result.color = playing ? Theme::color(ThemeColor::StatusGreen) : inactiveColor;
    return result;
}

} // namespace jiwei::session
