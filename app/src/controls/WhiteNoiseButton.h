// 白噪音按钮的呈现口径（可见性 / 提示文案 / 图标颜色）。
//
// 三处此前各写了一遍**逐字相同**的决策（TimerPage、PomodoroPage、WidgetWindow 的
// `updateWhiteNoiseButton`）：看"启用白噪音"设置决定可见性、看播放状态决定提示文案、
// 播放中给翠绿。三份里任意一份漂移都不会有人发现。
//
// 现在决策是纯函数（两个布尔进去、呈现结果出来），落控件仍留在各自的调用点——
// 那一层本来就要各自写（页面用 renderVectorIcon、小组件用 setThemedIcon，尺寸也不同）。
#pragma once

#include <QColor>
#include <QString>

namespace jiwei::session
{

/// 白噪音按钮的呈现结果。
struct WhiteNoisePresentation
{
    bool visible = false;  // 跟随"启用白噪音"设置
    QString tooltip;       // "暂停白噪音" / "播放白噪音"
    QColor color;          // 播放中翠绿，否则未播放色
};

/// 由「设置里启用了白噪音」与「当前是否在播放」推出呈现结果。
///
/// - `enabled=false` 时按钮不可见（提示与颜色仍会算出，但调用方不必用）；
/// - 播放中固定用语义绿；
/// - 未播放色由调用方给：两页用主题次要文字色、小组件用固定写死的 `#6B7280`
///这是三处**有意保留**的一处差异，
///   所以它作为参数进函数，而不是在函数里选一个。
WhiteNoisePresentation whiteNoisePresentation(bool enabled, bool playing,
                                              const QColor &inactiveColor);

} // namespace jiwei::session
