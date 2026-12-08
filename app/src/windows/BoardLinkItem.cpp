#include "windows/BoardLinkItem.h"

#include <QFontMetrics>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QLineF>
#include <QPainter>
#include <QPainterPathStroker>
#include <QStyleOptionGraphicsItem>

#include <cmath>

#include "theme/Theme.h"
#include "windows/BoardCardItem.h"
#include "windows/BoardGeometry.h"
#include "windows/BoardSource.h"
#include "windows/BoardTypography.h"

namespace jiwei
{

namespace
{
int s_paintCount = 0;
int s_geometryCount = 0;

/// 手动弯折手柄的视觉半径 / 命中半径（物品坐标）。
constexpr qreal kBendHandleRadius = 5.0;
constexpr qreal kBendHandleHitRadius = 11.0;
constexpr qreal kPi = 3.14159265358979323846;

QString linkEndLabel(const BoardCard &card)
{
    QString text = card.text.trimmed();
    if (text.isEmpty()) {
        text = card.label.trimmed();
    }
    if (text.isEmpty()) {
        text = card.snapshot.title.trimmed();
    }
    if (text.isEmpty()) {
        text = card.snapshot.meta.trimmed();
    }
    if (text.isEmpty()) {
        text = boardCardRoleLabel(card.role);
    }
    text = text.simplified();
    if (text.size() > 14) {
        text = text.left(13) + QStringLiteral("…");
    }
    return text;
}

/// 线标签最多占 166px：自定义文本可以很长，但不能把一块板铺满。
constexpr int kLinkLabelMaxWidth = 166;

QString linkDisplayText(const BoardLink &link, const QFontMetrics &metrics)
{
    return metrics.elidedText(boardLinkText(link), Qt::ElideRight, kLinkLabelMaxWidth);
}

/// 箭头长度随线宽一起长：线很粗时固定 8px 的箭头会被线身吞掉。
qreal linkArrowLength(const BoardLink &link)
{
    qreal base = 8.0;
    if (link.kind == BoardLinkKind::Causes) {
        base = 10.5;
    } else if (link.kind == BoardLinkKind::Related) {
        base = 7.0;
    }
    return qMin<qreal>(24.0, base + qMax<qreal>(0.0, link.width - 2.0) * 2.0);
}

/// 单向时起点的小圆点也随线宽长，不然粗线的起点会变成一个小得看不见的点。
qreal linkStartDotRadius(const BoardLink &link)
{
    return qMin<qreal>(7.0, qMax<qreal>(2.4, link.width * 0.85));
}
} // namespace

/// 选中提示：在路径 25% / 75% 处画两枚强调色圆点，线本身粗细不变。
/// 正常绘制与低缩放覆盖层共用这一份，半径与颜色不会两处各写一套。
void paintBoardLinkSelectionMarkers(QPainter *painter, const QPainterPath &path, qreal linkWidth)
{
    if (painter == nullptr || path.isEmpty()) {
        return;
    }
    const qreal radius = qBound<qreal>(3.0, linkWidth * 0.55 + 1.5, 6.0);
    painter->setPen(QPen(Theme::color(ThemeColor::AccentColor), 1.5));
    painter->setBrush(Theme::color(ThemeColor::CardBackground));
    painter->drawEllipse(path.pointAtPercent(0.25), radius, radius);
    painter->drawEllipse(path.pointAtPercent(0.75), radius, radius);
}

int BoardLinkItem::debugPaintCount()
{
    return s_paintCount;
}

void BoardLinkItem::debugResetPaintCount()
{
    s_paintCount = 0;
}

int BoardLinkItem::debugGeometryCount()
{
    return s_geometryCount;
}

void BoardLinkItem::debugResetGeometryCount()
{
    s_geometryCount = 0;
}

BoardLinkItem::BoardLinkItem(const BoardLink &link, BoardCardItem *from, BoardCardItem *to,
                             QGraphicsItem *parent)
    : QGraphicsObject(parent)
    , m_link(link)
    , m_from(from)
    , m_to(to)
{
    setFlags(ItemIsSelectable);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setZValue(-5);
    setCursor(Qt::PointingHandCursor);
    refreshToolTip();
    updateVisibility();
}

void BoardLinkItem::refreshToolTip()
{
    if (m_from != nullptr && m_to != nullptr) {
        const QString label = boardLinkVisibleText(m_link);
        const QString prefix = label.isEmpty() ? QString() : label + QStringLiteral("（");
        const QString direction = boardLinkDirectionLabel(m_link.bidirectional);
        const QString arrow = m_link.bidirectional ? QStringLiteral("↔") : QStringLiteral("→");
        if (label.isEmpty()) {
            setToolTip(QStringLiteral("%1：从「%2」%3「%4」")
                           .arg(direction, linkEndLabel(m_from->card()), arrow,
                                linkEndLabel(m_to->card())));
        } else {
            setToolTip(QStringLiteral("%1%2）：从「%3」%4「%5」")
                           .arg(prefix, direction, linkEndLabel(m_from->card()), arrow,
                                linkEndLabel(m_to->card())));
        }
    }
}

void BoardLinkItem::setLink(const BoardLink &link)
{
    if (m_link == link) {
        return;
    }
    m_link = link;
    refreshToolTip();
    updateGeometry();
}

void BoardLinkItem::setBend(const QPointF &bend)
{
    if (m_link.bend == bend) {
        return;
    }
    prepareGeometryChange();
    m_link.bend = bend;
    m_pathValid = false;
    m_boundsValid = false;
    update();
    emit geometryChanged(m_link.id);
}

QPointF BoardLinkItem::bendHandlePos() const
{
    if (!m_pathValid) {
        linkPath();
    }
    return (m_cachedStart + m_cachedEnd) / 2.0 + m_link.bend;
}

QPointF BoardLinkItem::defaultManualBend() const
{
    if (!m_pathValid) {
        linkPath();
    }
    const QPointF middle = (m_cachedStart + m_cachedEnd) / 2.0;
    return boardLinkPath(m_cachedStart, m_cachedEnd).pointAtPercent(0.5) - middle;
}

QPainterPath BoardLinkItem::linkPath() const
{
    if (m_pathValid) {
        return m_cachedPath;
    }
    m_pathValid = true;
    if (m_from == nullptr || m_to == nullptr) {
        m_cachedPath = QPainterPath();
        return m_cachedPath;
    }
    const QRectF fromRect(m_from->scenePos(), m_from->boundingRect().size());
    const QRectF toRect(m_to->scenePos(), m_to->boundingRect().size());
    m_cachedStart = boardEdgeAnchor(fromRect, toRect);
    m_cachedEnd = boardEdgeAnchor(toRect, fromRect);
    m_cachedPath = boardLinkPath(m_cachedStart, m_cachedEnd, m_link.shape, m_link.bend);
    return m_cachedPath;
}

QRectF BoardLinkItem::labelRect() const
{
    if (!m_link.showText) {
        return QRectF();
    }
    const QPainterPath path = linkPath();
    if (path.isEmpty()) {
        return QRectF();
    }
    QFont font = board_type::font(board_type::kMicro, QFont::Medium);
    const QFontMetrics metrics(font);
    const QString text = linkDisplayText(m_link, metrics);
    if (text.isEmpty()) {
        return QRectF();
    }
    const qreal width = metrics.horizontalAdvance(text) + 25;
    const qreal height = metrics.height() + 4;
    // 手动形状的经过点画在中点，标签错开一点，别让手柄盖住文字。
    const qreal at = m_link.shape == BoardLinkShape::Manual ? 0.35 : 0.5;
    const QPointF center = path.pointAtPercent(at);
    return QRectF(center.x() - width / 2.0, center.y() - height / 2.0, width, height);
}

QRectF BoardLinkItem::boundingRect() const
{
    if (m_boundsValid) {
        return m_cachedBoundingRect;
    }
    QPainterPath path = linkPath();
    if (path.isEmpty()) {
        m_cachedBoundingRect = QRectF();
        m_boundsValid = true;
        return m_cachedBoundingRect;
    }
    QRectF bounds = path.boundingRect();
    const QRectF label = labelRect();
    if (!label.isEmpty()) {
        bounds = bounds.united(label);
    }
    m_cachedBoundingRect = bounds.adjusted(-14, -14, 14, 14);
    m_boundsValid = true;
    return m_cachedBoundingRect;
}

QPainterPath BoardLinkItem::shape() const
{
    const QPainterPath path = linkPath();
    if (path.isEmpty()) {
        return QPainterPath();
    }
    QPainterPathStroker stroker;
    stroker.setWidth(qMax(14.0, m_link.width + 8.0));
    QPainterPath outline = stroker.createStroke(path);
    if (showsBendHandle()) {
        outline.addEllipse(bendHandlePos(), kBendHandleHitRadius, kBendHandleHitRadius);
    }
    const QRectF label = labelRect();
    if (!label.isEmpty()) {
        outline.addRect(label);
    }
    return outline;
}

QColor BoardLinkItem::linkColor() const
{
    if (!m_link.color.isEmpty()) {
        const QColor custom(m_link.color);
        if (custom.isValid()) {
            return custom;
        }
    }
    return boardLinkKindColor(m_link.kind);
}

void BoardLinkItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *)
{
    ++s_paintCount;
    if (m_denseLabels && m_from != nullptr && m_to != nullptr) {
        if (!m_pathValid) {
            linkPath();
        }
        // 密集板只画直线：1000 条线时贝塞尔与标签都太贵，而且标签本来就会糊成一片。
        const qreal denseLod = option != nullptr
            ? option->levelOfDetailFromTransform(painter->worldTransform())
            : 1.0;
        const bool denseMinimal = denseLod < 0.35;
        const QColor denseColor = linkColor();
        const qreal denseWidth = denseMinimal ? qMax(1.2, m_link.width * 0.6)
                                              : m_link.width;
        QPen densePen(denseColor, denseWidth, Qt::SolidLine);
        painter->setPen(densePen);
        painter->drawLine(m_cachedStart, m_cachedEnd);
        // 方向不能省：即使密集板不画标签，也在正常缩放下画箭头。单向时起点仍是圆点；
        // 双向时两端都画箭头。25% 全览（denseMinimal）跳过硬解码负担。
        if (!denseMinimal) {
            const qreal angle = std::atan2(m_cachedEnd.y() - m_cachedStart.y(),
                                           m_cachedEnd.x() - m_cachedStart.x());
            const qreal length = linkArrowLength(m_link);
            painter->setPen(Qt::NoPen);
            painter->setBrush(denseColor);
            painter->drawPolygon(boardArrowHead(m_cachedEnd, angle, length, 0.42));
            if (m_link.bidirectional) {
                painter->drawPolygon(
                    boardArrowHead(m_cachedStart, angle + kPi, length, 0.42));
            } else {
                const qreal dot = linkStartDotRadius(m_link);
                painter->drawEllipse(m_cachedStart, dot, dot);
            }
            if (isSelected()) {
                QPainterPath linePath(m_cachedStart);
                linePath.lineTo(m_cachedEnd);
                paintBoardLinkSelectionMarkers(painter, linePath, m_link.width);
            }
        }
        if (showsBendHandle()) {
            const QPointF handle = bendHandlePos();
            painter->setPen(QPen(Theme::color(ThemeColor::BorderColor), 1.0));
            painter->setBrush(Theme::color(ThemeColor::CardBackground));
            painter->drawEllipse(handle, kBendHandleRadius, kBendHandleRadius);
        }
        // 密集板不画标签/虚线：1000 条线时这些都按“每一条一次 QPainter 状态变化”付钱，
        // 实测会把一帧从 ~14ms 推到 ~55ms。方向保留：正常缩放下画箭头 + 起点圆点，
        // 只有 25% 全览那一档（denseMinimal）连方向也一起省掉。
        return;
    }
    const QPainterPath path = linkPath();
    if (path.isEmpty()) {
        return;
    }
    const qreal lod = option != nullptr
        ? option->levelOfDetailFromTransform(painter->worldTransform())
        : 1.0;
    const bool minimal = lod < 0.35;
    painter->setRenderHint(QPainter::Antialiasing, !minimal);
    const QColor color = linkColor();
    const qreal visualWidth = minimal ? qMax(1.2, m_link.width * 0.6) : m_link.width;
    QPen pen(color, visualWidth, Qt::SolidLine,
             minimal ? Qt::FlatCap : Qt::RoundCap, minimal ? Qt::MiterJoin : Qt::RoundJoin);

    if (m_link.kind == BoardLinkKind::Related) {
        pen.setStyle(Qt::DashLine);
    }
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(path);

    // 方向：单向在终点画箭头、起点画实心小圆；双向两端都画箭头。
    // 箭头与起点圆都跟着线宽放大，粗线不会把它们盖住。
    if (!minimal) {
        const QPointF tip = path.pointAtPercent(1.0);
        const QPointF tail = path.pointAtPercent(0.965);
        const qreal angle = std::atan2(tip.y() - tail.y(), tip.x() - tail.x());
        const qreal length = linkArrowLength(m_link);
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawPolygon(boardArrowHead(tip, angle, length, 0.42));
        if (m_link.bidirectional) {
            const QPointF start = path.pointAtPercent(0.0);
            const QPointF nearStart = path.pointAtPercent(0.035);
            const qreal startAngle =
                std::atan2(start.y() - nearStart.y(), start.x() - nearStart.x());
            painter->drawPolygon(boardArrowHead(start, startAngle, length, 0.42));
        } else {
            const qreal dot = linkStartDotRadius(m_link);
            painter->drawEllipse(path.pointAtPercent(0.0), dot, dot);
        }
        if (isSelected()) {
            paintBoardLinkSelectionMarkers(painter, path, m_link.width);
        }
    }

    // 手动弯折手柄：选中时才出现；拖它改的是经过点，不是端点。
    // 标签正好盖在中点上，所以先画标签、最后画手柄（手柄在标签之上）。
    const bool showLabel = lod >= 0.5 && !(m_denseLabels && !isSelected());
    const QRectF label = showLabel ? labelRect() : QRectF();
    if (!label.isEmpty()) {
        QColor background = Theme::color(ThemeColor::CardBackground);
        background.setAlpha(238);
        const QColor borderInk = isSelected() ? Theme::color(ThemeColor::AccentColor) : color;
        painter->setPen(QPen(QColor(borderInk.red(), borderInk.green(), borderInk.blue(), 170),
                             isSelected() ? 1.4 : 1.0));
        painter->setBrush(background);
        painter->drawRoundedRect(label, 5, 5);

        QFont font = board_type::font(board_type::kMicro, QFont::Medium);
        painter->setFont(font);
        const QFontMetrics metrics(font);
        const qreal dotRadius = 2.6;
        const qreal dotX = label.left() + 9.0;
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawEllipse(QPointF(dotX, label.center().y()), dotRadius, dotRadius);
        painter->setPen(color);
        painter->drawText(label.adjusted(15.0, 0.0, -5.0, 0.0),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          linkDisplayText(m_link, metrics));
    }

    if (showsBendHandle()) {
        const QPointF handle = bendHandlePos();
        painter->setPen(QPen(QColor(color.red(), color.green(), color.blue(), 170), 1.4));
        painter->setBrush(Theme::color(ThemeColor::CardBackground));
        painter->drawEllipse(handle, kBendHandleRadius, kBendHandleRadius);
    }
}

void BoardLinkItem::updateGeometry()
{
    ++s_geometryCount;
    prepareGeometryChange();
    m_pathValid = false;
    m_boundsValid = false;
    updateVisibility();
    update();
}

QLineF BoardLinkItem::overviewLine() const
{
    if (!m_pathValid) {
        linkPath();
    }
    return QLineF(m_cachedStart, m_cachedEnd);
}

QPainterPath BoardLinkItem::overviewPath() const
{
    return linkPath();
}

QRectF BoardLinkItem::overviewBounds() const
{
    if (!m_pathValid) {
        linkPath();
    }
    return m_cachedPath.boundingRect();
}

QColor BoardLinkItem::overviewColor() const
{
    return linkColor();
}

void BoardLinkItem::updateVisibility()
{
    setVisible(m_from != nullptr && m_to != nullptr && m_from->isVisible() && m_to->isVisible());
}

void BoardLinkItem::contextMenuEvent(QGraphicsSceneContextMenuEvent *event)
{
    emit deleteRequested(m_link.id, event->screenPos());
    event->accept();
}

void BoardLinkItem::mousePressEvent(QGraphicsSceneMouseEvent *event)
{
    // 手动形状：选中后在线身上按下就能拖弯折（不用精确点中小手柄）。
    // 按下点与当前经过点的差值留作偏移，拖整条线时形状不会先跳到指针下。
    if (event->button() == Qt::LeftButton && m_link.shape == BoardLinkShape::Manual
        && isSelected()) {
        m_bendDragging = true;
        m_bendDragOffset = bendHandlePos() - event->scenePos();
        emit bendEditStarted(m_link.id);
        event->accept();
        return;
    }
    QGraphicsObject::mousePressEvent(event);
}

void BoardLinkItem::mouseMoveEvent(QGraphicsSceneMouseEvent *event)
{
    if (m_bendDragging) {
        const QPointF middle = (m_cachedStart + m_cachedEnd) / 2.0;
        setBend(event->scenePos() + m_bendDragOffset - middle);
        event->accept();
        return;
    }
    QGraphicsObject::mouseMoveEvent(event);
}

void BoardLinkItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    if (m_bendDragging && event->button() == Qt::LeftButton) {
        m_bendDragging = false;
        emit bendEditFinished(m_link.id, m_link.bend);
        event->accept();
        return;
    }
    QGraphicsObject::mouseReleaseEvent(event);
}

} // namespace jiwei
