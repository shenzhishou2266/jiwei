// 视频缩略图的**视觉原语**：时间线（QWidget）与分析板（QGraphicsItem 自绘）共用这一份。
//
// 为什么要有这一层（推 06 的决定）：两套控件**不合并**——时间线是 `thumbnail_widgets::VideoThumb`，
// 分析板是 `BoardCardItem::paintThumbnail` 里的一段自绘；但"抽不出帧的时候长什么样"必须是
// 同一件事。以前两处各写一份：时间线是 16:9 兜底盒 + 图标 + 时长角标，板卡上只有一句
// 固定文案——同一个视频在两处一眼就是两种东西。这里把**画什么**与**多大**收成一处。
//
// 只碰 `QPainter` / `QRect` / `QSize` / 主题色 / `formatMediaTime`，**不认识控件**：
// 时间线控件与板卡都只是调用者，将来 05 的画面洞口（卡内画中画）也按这里的尺寸算。
//
// 底色（`paintRoundedThumb`）没有搬进来：它还给图片缩略图用，留在 `windows/ThumbnailWidgets.h`。
#pragma once

#include "durationtext.h" // formatMediaTime：时长角标与播放窗/语音条同一份口径
#include "theme/Theme.h"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QRect>
#include <QSize>
#include <QtGlobal>

namespace jiwei
{
namespace video_thumb_paint
{

/// 没帧时那个**16:9 兜底盒**的本体尺寸：给定框里放得下的最大 16:9 矩形。
///
/// 时间线的 `VideoThumb`（同步档）与分析板卡都用它；`attachment_geometry::videoFallbackBody`
/// 也转调这里——计划估高与真的画出来必须是同一条算式，否则可见行精确化时高度会跳。
///
/// 尺寸无效（宽或高 ≤ 0）时返回无效尺寸：调用方本来就没有一个框，硬造 1×1 只会让
/// "没东西可画"看起来像"画了一个点"。
inline QSize videoThumbFallbackBody(const QSize &box)
{
    if (box.width() <= 0 || box.height() <= 0) {
        return QSize();
    }
    const int width = qMin(box.width(), box.height() * 16 / 9);
    return QSize(qMax(1, width), qMax(1, width * 9 / 16));
}

/// 有帧时本体尺寸：帧按比例缩进给定框（与 `QPixmap::scaled(..., KeepAspectRatio)` 同一条规则）。
///
/// 时间线的同步档（编辑卡 / 待存预览）与分析板卡走这里；只缩不放这件事由调用方决定——
/// 本函数只回答"按比例放进框之后是多大"，不改帧本身。
inline QSize videoThumbBodyForFrame(const QSize &frame, const QSize &box)
{
    if (!frame.isValid() || !box.isValid()) {
        return QSize();
    }
    return frame.scaled(box, Qt::KeepAspectRatio);
}

/// 视频缩略图上"抽不出帧"时的兜底图标：一个圆角底片框 + 居中的播放三角。
///
/// 自绘而不是走 `renderVectorIcon`（QSvgRenderer）：这张图**每次重绘都要画**
/// （卡片滚动/重建），而 SVG 路径每次都要重新栅格化；而且它只有两个基本图形。
/// 颜色取**主题色角色**（`TextTertiary`），所以测试与探针不受换主题影响
/// （与统计页"与昨天相比"、票 06 的图标表同一条口径）。
inline void paintVideoFallbackIcon(QPainter &painter, const QRect &body)
{
    const QColor color = Theme::color(ThemeColor::TextTertiary);
    const qreal side = qMin(body.width(), body.height()) * 0.42;
    if (side < 6) {
        return;
    }
    painter.setRenderHint(QPainter::Antialiasing);

    // 底片框：宽高比 3:2 的圆角矩形（居中）
    const QRectF frame(body.center().x() - side, body.center().y() - side * 0.66, side * 2.0,
                       side * 1.32);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(color, 1.4));
    painter.drawRoundedRect(frame, 4, 4);

    // 播放三角（居中，指向右）
    QPainterPath play;
    const qreal triangle = side * 0.5;
    play.moveTo(body.center().x() - triangle * 0.45, body.center().y() - triangle * 0.6);
    play.lineTo(body.center().x() - triangle * 0.45, body.center().y() + triangle * 0.6);
    play.lineTo(body.center().x() + triangle * 0.65, body.center().y());
    play.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPath(play);
}

/// 缩略图右下角的**时长角标**（视频专用）：半透明黑底 + 白字，`--:--` = 时长还没量出来。
inline void paintMediaTimeBadge(QPainter &painter, const QRect &body, qint64 durationMs)
{
    const QString text = formatMediaTime(durationMs);
    QFont font = painter.font();
    font.setPixelSize(11);
    font.setBold(false);
    painter.setFont(font);
    const QFontMetrics metrics(font);
    const int badgeWidth = metrics.horizontalAdvance(text) + 10;
    const int badgeHeight = metrics.height() + 2;
    if (body.width() < badgeWidth + 4 || body.height() < badgeHeight + 4) {
        return; // 缩略图太小：角标会把内容全挡住（宁可不画）
    }
    const QRectF badge(body.right() - badgeWidth - 4 + 1, body.bottom() - badgeHeight - 4 + 1,
                       badgeWidth, badgeHeight);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 140));
    painter.drawRoundedRect(badge, 4, 4);
    painter.setPen(QColor(Qt::white));
    painter.drawText(badge, Qt::AlignCenter, text);
}

} // namespace video_thumb_paint
} // namespace jiwei
