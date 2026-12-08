// 分析板的纯几何：区域包含、卡片边上的连线锚点、贝塞尔路径、适应缩放、8px 吸附。
//
// 这里不碰控件、不读磁盘、不读主题；场景与视图只调用这些函数。这样“卡属于哪个区域”
// “连线从哪条边出去”可以在没有窗口的情况下单测，不必靠截图猜。
#pragma once

#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSizeF>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

#include "data/BoardModel.h"

namespace jiwei
{

/// 手动缩放的下限：手柄可以拖，但不能把卡/区域拖到看不见。
inline constexpr qreal kBoardCardMinWidth = 120.0;
inline constexpr qreal kBoardCardMinHeight = 56.0;
inline constexpr qreal kBoardFrameMinWidth = 200.0;
inline constexpr qreal kBoardFrameMinHeight = 140.0;

/// 打开板时的最低缩放：不再把一张大板直接“适应”到 25% 的空框视角。
/// 低于这一档时正文只有 6–7px，`0.75` 让 12px 正文在屏幕上约 9px。
inline constexpr qreal kBoardOpenMinZoom = 0.75;

/// 手动缩放的硬下限/上限（滚轮、适应与文档读取都夹在这一档）。
inline constexpr qreal kBoardMinZoom = 0.25;
inline constexpr qreal kBoardMaxZoom = 2.5;

/// 右下角手柄的可点区域（物品坐标）。手柄画在框内，不扩大 boundingRect，
/// 否则拖动时又会多出一圈需要重绘的边。
inline QRectF boardResizeHandleRect(const QRectF &bounds, qreal size = 16.0)
{
    return QRectF(bounds.right() - size, bounds.bottom() - size, size, size);
}

/// 拖右下角之后的矩形：左上角不动，宽高各自吸附到 `grid`，并夹住下限。
inline QRectF boardResizedFromCorner(const QRectF &start, const QPointF &delta,
                                     qreal minWidth, qreal minHeight, qreal grid = 8.0)
{
    const auto snappedSize = [grid](qreal value, qreal minimum) {
        const qreal snapped = grid > 0.0 ? std::round(value / grid) * grid : value;
        return std::max(minimum, snapped);
    };
    return QRectF(start.topLeft(),
                  QSizeF(snappedSize(start.width() + delta.x(), minWidth),
                         snappedSize(start.height() + delta.y(), minHeight)));
}

/// 卡片的**中心**落在区域里才算属于它。用中心而不是相交面积：
/// 一张卡跨在两个区域中间时，拖动区域不会把它两边一起带走。
inline bool boardCenterInFrame(const QRectF &card, const QRectF &frame)
{
    if (frame.isEmpty()) {
        return false;
    }
    const QPointF center = card.center();
    return frame.contains(center);
}

inline QPointF boardSnapToGrid(const QPointF &point, qreal grid = 8.0)
{
    if (grid <= 0.0) {
        return point;
    }
    return QPointF(std::round(point.x() / grid) * grid, std::round(point.y() / grid) * grid);
}

inline QRectF boardContentBounds(const QVector<BoardFrame> &frames,
                                 const QVector<BoardCard> &cards)
{
    QRectF bounds;
    bool first = true;
    const auto add = [&bounds, &first](const QRectF &rect) {
        if (rect.isNull() && rect.isEmpty()) {
            return;
        }
        if (first) {
            bounds = rect;
            first = false;
        } else {
            bounds = bounds.united(rect);
        }
    };
    for (const BoardFrame &frame : frames) {
        add(frame.rect);
    }
    for (const BoardCard &card : cards) {
        add(card.rect);
    }
    return first ? QRectF() : bounds;
}

/// 从 `from` 指向 `to`、落在 `from` 矩形边上的点（留 `padding` 像素余量）。
inline QPointF boardEdgeAnchor(const QRectF &from, const QRectF &to, qreal padding = 5.0)
{
    const QPointF fromCenter = from.center();
    const QPointF toCenter = to.center();
    const qreal dx = toCenter.x() - fromCenter.x();
    const qreal dy = toCenter.y() - fromCenter.y();
    if (qFuzzyIsNull(dx) && qFuzzyIsNull(dy)) {
        return fromCenter;
    }
    const qreal sx = qFuzzyIsNull(dx) ? std::numeric_limits<qreal>::infinity()
                                      : (from.width() / 2.0 + padding) / std::abs(dx);
    const qreal sy = qFuzzyIsNull(dy) ? std::numeric_limits<qreal>::infinity()
                                      : (from.height() / 2.0 + padding) / std::abs(dy);
    const qreal scale = std::min(sx, sy);
    return QPointF(fromCenter.x() + dx * scale, fromCenter.y() + dy * scale);
}

/// 两张卡之间的连线：主轴方向走一段三次贝塞尔，避免直线穿过中间的卡。
/// `Straight` 直连；`Manual` 让曲线经过“两锚点中点 + bend”那个点。
inline QPainterPath boardLinkPath(const QPointF &from, const QPointF &to,
                                  BoardLinkShape shape = BoardLinkShape::Curve,
                                  const QPointF &bend = QPointF())
{
    QPainterPath path(from);
    if (shape == BoardLinkShape::Straight) {
        path.lineTo(to);
        return path;
    }
    if (shape == BoardLinkShape::Manual) {
        // 两个控制点都放在 P：三次曲线在 t=0.5 正好经过 M，
        // 由 M = (S + 6P + E) / 8 反解出 P = (4M - (S+E)/2) / 3。
        const QPointF middle = (from + to) / 2.0;
        const QPointF through = middle + bend;
        const QPointF control = (4.0 * through - middle) / 3.0;
        path.cubicTo(control, control, to);
        return path;
    }
    const qreal dx = to.x() - from.x();
    const qreal dy = to.y() - from.y();
    if (std::abs(dx) >= std::abs(dy)) {
        const qreal control = std::max<qreal>(30.0, std::abs(dx) * 0.45);
        const qreal sign = dx >= 0.0 ? 1.0 : -1.0;
        path.cubicTo(QPointF(from.x() + sign * control, from.y()),
                     QPointF(to.x() - sign * control, to.y()), to);
    } else {
        const qreal control = std::max<qreal>(30.0, std::abs(dy) * 0.45);
        const qreal sign = dy >= 0.0 ? 1.0 : -1.0;
        path.cubicTo(QPointF(from.x(), from.y() + sign * control),
                     QPointF(to.x(), to.y() - sign * control), to);
    }
    return path;
}

/// 从自动曲线切到手动时用：把自动曲线的中点换算成相对直线中点的偏移。
/// 这样按「手动」不会先跳成一条直线，用户可以接着现在的弧度拖。
inline QPointF boardLinkDefaultBend(const QPointF &from, const QPointF &to)
{
    const QPointF middle = (from + to) / 2.0;
    return boardLinkPath(from, to).pointAtPercent(0.5) - middle;
}

/// 连线方向：`angle` 是**从尾指向尖**的方向（`atan2(tip - tail)`）。返回一个实心箭头三角，
/// 尖在 `tip`、底边在来路一侧。四种关系共用同一个形状，大小由调用方按关系/缩放决定。
inline QPolygonF boardArrowHead(const QPointF &tip, qreal angle, qreal length, qreal spread = 0.42)
{
    return QPolygonF{
        tip,
        QPointF(tip.x() - length * std::cos(angle - spread),
                tip.y() - length * std::sin(angle - spread)),
        QPointF(tip.x() - length * std::cos(angle + spread),
                tip.y() - length * std::sin(angle + spread)),
    };
}

/// 把内容放进视口时的缩放：留 `padding`，不放大超过 `maxZoom`。
/// `minZoom` 是调用方要的**下限**：`fitToContent` 用手动缩放下限 25%，
/// 打开板时传 `kBoardOpenMinZoom`，避免一上来就是读不出字的全览。
inline qreal boardFitZoom(const QSizeF &viewport, const QRectF &content, qreal padding = 80.0,
                          qreal maxZoom = 1.15, qreal minZoom = kBoardMinZoom)
{
    if (viewport.isEmpty() || content.isEmpty()) {
        return 1.0;
    }
    const qreal availableWidth = viewport.width() - padding * 2.0;
    const qreal availableHeight = viewport.height() - padding * 2.0;
    if (availableWidth <= 1.0 || availableHeight <= 1.0) {
        return minZoom;
    }
    const qreal zoom = std::min(availableWidth / content.width(),
                                availableHeight / content.height());
    return std::clamp(zoom, minZoom, maxZoom);
}

/// 可平移范围（sceneRect）：内容 bbox 四边各留“最小缩放下半个视口”。
/// 为什么不是随便留一块：QGraphicsView 的 `translate()` 最终仍受 sceneRect 推出的
/// 滚动范围夹取，sceneRect 就是平移的硬边界。只留半个视口，内容四角才都能拖到视口中心。
/// 空内容返回空矩形，调用方保留原来的画布（空板仍可拖）。
inline QRectF boardPannableBounds(const QRectF &content, const QSizeF &viewport,
                                  qreal minZoom = kBoardMinZoom, qreal padding = 48.0)
{
    if (content.isEmpty()) {
        return QRectF();
    }
    if (viewport.isEmpty() || minZoom <= 0.0) {
        return content.adjusted(-padding, -padding, padding, padding);
    }
    const qreal halfWidth = viewport.width() / (2.0 * minZoom) + padding;
    const qreal halfHeight = viewport.height() / (2.0 * minZoom) + padding;
    return content.adjusted(-halfWidth, -halfHeight, halfWidth, halfHeight);
}

/// 以世界坐标 `center` 为中心、按 `zoom` 显示时，视图左上角应有的世界平移量。
inline QPointF boardViewportTopLeft(const QSizeF &viewport, const QPointF &center, qreal zoom)
{
    return QPointF(viewport.width() / 2.0 - center.x() * zoom,
                   viewport.height() / 2.0 - center.y() * zoom);
}

} // namespace jiwei
