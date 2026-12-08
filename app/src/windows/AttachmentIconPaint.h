// 统一的附件图标画法：**一个折角页 + 一个类别标记**。
//
// 时间线的“其它文件”行与分析板的附件卡共用这一份。分析板在最小缩放（<50%）下
// 不再自己画大三角 / 波形，而是和文件行一样画这枚页图标；图片/视频/语音只是换标记。
//
// 颜色按**主题色角色**取（`ThemeColor`），换主题不用重画资源，也不在这里写死颜色。
#pragma once

#include "windows/AttachmentKinds.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QtGlobal>

namespace jiwei
{
namespace attachment_icon_paint
{

using attachment_kinds::FileIcon;

/// 图标在给定方框里的“页”矩形（3:4，右上角折起）。所有标记都画在这块页里。
inline QRectF pageRect(const QRect &body)
{
    const qreal side = qMin(body.width(), body.height());
    if (side < 8.0) {
        return QRectF();
    }
    const qreal pageWidth = side * 0.66;
    const qreal pageHeight = side * 0.86;
    return QRectF(body.center().x() - pageWidth / 2.0,
                  body.center().y() - pageHeight / 2.0, pageWidth, pageHeight);
}

/// 页轮廓 + 折角；返回画类别标记的那块矩形（页身下半部分）。
inline QRectF paintPageOutline(QPainter &painter, const QRect &body, const QColor &color)
{
    const QRectF page = pageRect(body);
    if (page.isEmpty()) {
        return QRectF();
    }
    const qreal side = qMin(body.width(), body.height());
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal fold = page.width() * 0.34;
    QPainterPath outline;
    outline.moveTo(page.left(), page.top());
    outline.lineTo(page.right() - fold, page.top());
    outline.lineTo(page.right(), page.top() + fold);
    outline.lineTo(page.right(), page.bottom());
    outline.lineTo(page.left(), page.bottom());
    outline.closeSubpath();
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(color, qMax(1.0, side / 14.0)));
    painter.drawPath(outline);
    painter.drawLine(QPointF(page.right() - fold, page.top()),
                     QPointF(page.right() - fold, page.top() + fold));
    painter.drawLine(QPointF(page.right() - fold, page.top() + fold),
                     QPointF(page.right(), page.top() + fold));
    return QRectF(page.left() + page.width() * 0.18, page.top() + page.height() * 0.36,
                  page.width() * 0.64, page.height() * 0.42);
}

/// 文件类别标记（Word / Excel / PPT / PDF / 文本 / 压缩包 / 兜底）。
inline void paintFileMark(QPainter &painter, const QRectF &mark, FileIcon icon, const QColor &color,
                          qreal side)
{
    painter.setBrush(color);
    painter.setPen(Qt::NoPen);
    const auto line = [&painter, &color, side](const QRectF &r) {
        painter.setPen(QPen(color, qMax(1.0, side / 16.0)));
        painter.drawLine(r.left(), r.center().y(), r.right(), r.center().y());
        painter.setPen(Qt::NoPen);
    };
    switch (icon) {
    case FileIcon::Word: { // 三条横线：一页写满字的文档
        for (int i = 0; i < 3; ++i) {
            const qreal y = mark.top() + mark.height() * (0.15 + 0.35 * i);
            line(QRectF(mark.left(), y, mark.width(), 1));
        }
        break;
    }
    case FileIcon::Excel: { // 2x2 网格
        const qreal thickness = qMax(1.0, side / 16.0);
        painter.setPen(QPen(color, thickness));
        painter.drawLine(QPointF(mark.left(), mark.center().y()),
                         QPointF(mark.right(), mark.center().y()));
        painter.drawLine(QPointF(mark.center().x(), mark.top()),
                         QPointF(mark.center().x(), mark.bottom()));
        painter.setPen(Qt::NoPen);
        break;
    }
    case FileIcon::Slide: { // 一块填充的幻灯片 + 下沿一条横线
        painter.drawRoundedRect(mark, 1.2, 1.2);
        painter.setPen(QPen(color, qMax(1.0, side / 16.0)));
        painter.drawLine(QPointF(mark.left(), mark.bottom() + mark.height() * 0.3),
                         QPointF(mark.left() + mark.width() * 0.45,
                                 mark.bottom() + mark.height() * 0.3));
        painter.setPen(Qt::NoPen);
        break;
    }
    case FileIcon::Pdf: { // 一条粗色带
        const QRectF band(mark.left(), mark.center().y() - mark.height() * 0.18, mark.width(),
                          mark.height() * 0.36);
        painter.drawRoundedRect(band, 1.2, 1.2);
        break;
    }
    case FileIcon::Text: { // 四条更细的横线
        for (int i = 0; i < 4; ++i) {
            const qreal y = mark.top() + mark.height() * (0.08 + 0.28 * i);
            line(QRectF(mark.left(), y, mark.width() * (i == 3 ? 0.6 : 1.0), 1));
        }
        break;
    }
    case FileIcon::Archive: { // 一个盒子 + 中间一道拉链
        painter.drawRoundedRect(mark, 1.2, 1.2);
        painter.setPen(QPen(Qt::white, qMax(1.0, side / 18.0), Qt::DashLine));
        painter.drawLine(QPointF(mark.center().x(), mark.top()),
                         QPointF(mark.center().x(), mark.bottom()));
        painter.setPen(Qt::NoPen);
        break;
    }
    case FileIcon::Unknown:
        break; // 兜底：只有页轮廓
    }
}

/// 媒体标记（图片 / 视频 / 语音）：与文件类别标记同一块位置、同一种线宽。
inline void paintMediaMark(QPainter &painter, const QRectF &mark, int attachmentKind,
                           const QColor &color, qreal side)
{
    Q_UNUSED(side)
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    switch (attachmentKind) {
    case AttachmentKind::kImage: {
        const qreal sun = qMax<qreal>(1.8, mark.width() * 0.16);
        painter.drawEllipse(QPointF(mark.left() + mark.width() * 0.26,
                                    mark.top() + mark.height() * 0.26),
                            sun, sun);
        QPainterPath hills;
        hills.moveTo(mark.left(), mark.bottom());
        hills.lineTo(mark.left() + mark.width() * 0.36, mark.center().y());
        hills.lineTo(mark.left() + mark.width() * 0.56, mark.bottom() - mark.height() * 0.22);
        hills.lineTo(mark.left() + mark.width() * 0.74, mark.bottom() - mark.height() * 0.32);
        hills.lineTo(mark.right(), mark.bottom());
        hills.closeSubpath();
        painter.drawPath(hills);
        break;
    }
    case AttachmentKind::kVideo: {
        QPainterPath play;
        play.moveTo(mark.left() + mark.width() * 0.24, mark.top() + mark.height() * 0.12);
        play.lineTo(mark.right() - mark.width() * 0.16, mark.center().y());
        play.lineTo(mark.left() + mark.width() * 0.24, mark.bottom() - mark.height() * 0.12);
        play.closeSubpath();
        painter.drawPath(play);
        break;
    }
    case AttachmentKind::kVoice: {
        static const qreal kHeights[] = {0.38, 0.72, 1.0, 0.62, 0.32};
        const qreal barW = qMax<qreal>(1.0, mark.width() * 0.09);
        const qreal gap = qMax<qreal>(0.8, mark.width() * 0.075);
        const qreal totalW = 5 * barW + 4 * gap;
        qreal x = mark.center().x() - totalW / 2.0;
        for (qreal ratio : kHeights) {
            const qreal h = mark.height() * ratio;
            painter.drawRoundedRect(
                QRectF(x, mark.center().y() - h / 2.0, barW, h), barW / 2.0, barW / 2.0);
            x += barW + gap;
        }
        break;
    }
    default:
        break;
    }
}

/// 颜色：媒体各用一个稳定的角色；其它文件沿用扩展名表给的角色。
inline QColor iconColorForAttachment(int attachmentKind, const QString &path)
{
    switch (attachmentKind) {
    case AttachmentKind::kImage: return Theme::color(ThemeColor::StatusBlue);
    case AttachmentKind::kVideo: return Theme::color(ThemeColor::StatusOrange);
    case AttachmentKind::kVoice: return Theme::color(ThemeColor::StatusGreen);
    default: break;
    }
    return Theme::color(attachment_kinds::iconRoleFor(attachment_kinds::fileIconForPath(path)));
}

/// 文件类别图标（时间线的其它文件行用）。
inline void paintFileIcon(QPainter &painter, const QRect &body, FileIcon icon, const QColor &color)
{
    const QRectF mark = paintPageOutline(painter, body, color);
    if (mark.isEmpty()) {
        return;
    }
    paintFileMark(painter, mark, icon, color, qMin(body.width(), body.height()));
}

/// 附件类别图标：图片/视频/语音在页里画对应标记；其它文件按扩展名画文件标记。
/// `missing` 时在页上补一道红色斜线（与“文件找不到了”的状态同一条语义）。
inline void paintAttachmentIcon(QPainter &painter, const QRect &body, int attachmentKind,
                                const QString &path, bool missing)
{
    const QColor color = iconColorForAttachment(attachmentKind, path);
    const QRectF mark = paintPageOutline(painter, body, color);
    if (mark.isEmpty()) {
        return;
    }
    const qreal side = qMin(body.width(), body.height());
    if (attachmentKind == AttachmentKind::kImage || attachmentKind == AttachmentKind::kVideo
        || attachmentKind == AttachmentKind::kVoice) {
        paintMediaMark(painter, mark, attachmentKind, color, side);
    } else {
        paintFileMark(painter, mark, attachment_kinds::fileIconForPath(path), color, side);
    }
    if (missing) {
        const QRectF page = pageRect(body);
        painter.setPen(QPen(Theme::color(ThemeColor::StatusRed),
                            qMax(1.0, side / 16.0), Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(page.topLeft() + QPointF(2.0, 2.0),
                         page.bottomRight() - QPointF(2.0, 2.0));
    }
}

} // namespace attachment_icon_paint
} // namespace jiwei
