// 板内视频浮层的**可见性口径**（实现票 05 的五条判据）；纯函数，无控件、无解码器。
//
// 为什么单独一层：`QVideoWidget` 是原生子窗，`QGraphicsView` 既不会裁剪它、也不会让别的卡
// 盖住它（决定票 04/05）。所以"什么时候可以显示画面"必须由代码主动判；这五条一旦散在
// 窗口、场景与浮层三处，漏一条的表现就是"原生子窗浮在别的卡上面"——看起来像渲染坏了，
// 但没有任何断言抓得住。这里把判据收成一份，单测直接钉。
#pragma once

#include <QRect>
#include <QtGlobal>

namespace jiwei
{
namespace board_media
{

/// 起播视频时：板缩放低于这个值就把视图拉到 100% 并把卡带进视口。
/// （板内视频现在是场景 item，会随视图缩放/裁剪；这个阈值只用于"别让用户只听到声音、看不到画面"。）
inline constexpr qreal kHostMinZoom = 0.5;
/// 宿主在媒体矩形内缩 1 px：原生子窗做不出圆角，这一圈让出主题描边（决定票 05）。
inline constexpr int kHostInset = 1;

/// 为什么没显示画面。**稳定名字**给探针/端到端脚本用（中文文案会改，脚本不该跟着改）。
enum class HostHiddenReason
{
    None,
    Inactive,       // 没有在播
    TooSmall,       // 缩放 < 50%
    OutOfViewport,  // 媒体矩形没有完整落在视口内
    NotTopmost,     // 卡片在媒体中心不是最上层
    Interacting,    // 正在平移 / 缩放 / 拖卡
};

inline const char *hostHiddenReasonName(HostHiddenReason reason)
{
    switch (reason) {
    case HostHiddenReason::None: return "none";
    case HostHiddenReason::Inactive: return "inactive";
    case HostHiddenReason::TooSmall: return "tooSmall";
    case HostHiddenReason::OutOfViewport: return "outOfViewport";
    case HostHiddenReason::NotTopmost: return "notTopmost";
    case HostHiddenReason::Interacting: return "interacting";
    }
    return "inactive";
}

struct HostVisibilityInputs
{
    bool active = false;          // 在播（当前那一条就是这张卡的视频）
    bool fullyInViewport = false; // 媒体矩形完整落在视口内
    bool topmost = false;         // 卡片在媒体中心是最上层
    qreal zoom = 1.0;             // 当前视图缩放
    bool interacting = false;     // 正在平移 / 缩放 / 拖卡
};

struct HostVisibility
{
    bool visible = false;
    HostHiddenReason reason = HostHiddenReason::Inactive;
};

/// 五条判据**同时满足**才显示画面。顺序只影响探针报哪一个原因，不影响结果。
inline HostVisibility hostVisibilityFor(const HostVisibilityInputs &inputs)
{
    if (!inputs.active) {
        return {false, HostHiddenReason::Inactive};
    }
    if (inputs.zoom < kHostMinZoom) {
        return {false, HostHiddenReason::TooSmall};
    }
    if (!inputs.fullyInViewport) {
        return {false, HostHiddenReason::OutOfViewport};
    }
    if (!inputs.topmost) {
        return {false, HostHiddenReason::NotTopmost};
    }
    if (inputs.interacting) {
        return {false, HostHiddenReason::Interacting};
    }
    return {true, HostHiddenReason::None};
}

/// 宿主矩形 = 媒体矩形内缩 1 px（四角方角；外圈由一层描边控件补）。
/// 媒体矩形小到装不下两侧各 1 px 时返回空矩形：宁可隐藏，也不给一个负尺寸。
inline QRect insetHostRect(const QRect &mediaRect)
{
    if (mediaRect.width() <= 2 * kHostInset || mediaRect.height() <= 2 * kHostInset) {
        return QRect();
    }
    return mediaRect.adjusted(kHostInset, kHostInset, -kHostInset, -kHostInset);
}

} // namespace board_media
} // namespace jiwei
