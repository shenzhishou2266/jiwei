#include "windows/BoardFrameItem.h"

#include <QApplication>
#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsView>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

#include "theme/Theme.h"
#include "windows/BoardGeometry.h"
#include "windows/BoardTypography.h"

namespace jiwei
{

QColor boardFrameToneColor(BoardFrameTone tone)
{
    switch (tone) {
    case BoardFrameTone::Blue: return QColor(0x3B, 0x82, 0xF6);
    case BoardFrameTone::Orange: return QColor(0xF5, 0x9E, 0x0B);
    case BoardFrameTone::Purple: return QColor(0x7C, 0x3A, 0xED);
    case BoardFrameTone::Green: return QColor(0x10, 0xB9, 0x81);
    }
    return QColor(0x3B, 0x82, 0xF6);
}

QColor boardFrameColor(const BoardFrame &frame)
{
    if (!frame.color.isEmpty()) {
        const QColor custom(frame.color);
        if (custom.isValid()) {
            return custom;
        }
    }
    return boardFrameToneColor(frame.tone);
}

BoardFrameItem::BoardFrameItem(const BoardFrame &frame, QGraphicsItem *parent)
    : QGraphicsObject(parent)
    , m_frame(frame)
{
    setFlags(ItemIsSelectable | ItemIsMovable | ItemSendsGeometryChanges);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setAcceptHoverEvents(true);
    setCursor(Qt::OpenHandCursor);
    setPos(frame.rect.topLeft());
    setZValue(-10);
    setToolTip(QStringLiteral("拖动移动 · 拖右下角改大小 · 双击标题改名 · 右键更多"));
}

QRectF BoardFrameItem::resizeHandleRect() const
{
    return boardResizeHandleRect(boundingRect());
}

QRectF BoardFrameItem::boundingRect() const
{
    return QRectF(0, 0, m_frame.rect.width(), m_frame.rect.height());
}

void BoardFrameItem::setFrame(const BoardFrame &frame)
{
    if (m_frame == frame) {
        return;
    }
    prepareGeometryChange();
    m_frame = frame;
    if (pos() != frame.rect.topLeft()) {
        setPos(frame.rect.topLeft());
    }
    update();
}

void BoardFrameItem::setHintVisible(bool visible)
{
    if (m_hintVisible == visible) {
        return;
    }
    m_hintVisible = visible;
    update();
}

void BoardFrameItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *)
{
    painter->setRenderHint(QPainter::Antialiasing, true);
    const QRectF rect = boundingRect().adjusted(0.5, 0.5, -0.5, -0.5);
    const QColor tone = boardFrameColor(m_frame);
    QColor fill = tone;
    fill.setAlpha(16);
    QColor border = tone;
    border.setAlpha(88);

    painter->setPen(QPen(border, isSelected() ? 1.8 : 1.0, Qt::DashLine));
    painter->setBrush(fill);
    painter->drawRoundedRect(rect, 14, 14);
    if (isSelected()) {
        QColor selected = tone;
        selected.setAlpha(170);
        painter->setPen(QPen(selected, 1.2, Qt::SolidLine));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(rect.adjusted(3, 3, -3, -3), 11, 11);
    }

    if (!m_frame.index.isEmpty()) {
        QFont indexFont = board_type::font(board_type::kMicro, QFont::DemiBold);
        painter->setFont(indexFont);
        painter->setPen(Qt::NoPen);
        painter->setBrush(tone);
        painter->drawEllipse(QRectF(14, 12, 18, 18));
        painter->setPen(QColor(Qt::white));
        painter->drawText(QRectF(14, 12, 18, 18), Qt::AlignCenter, m_frame.index);
    }

    QFont titleFont = board_type::font(board_type::kSectionTitle, QFont::DemiBold);
    painter->setFont(titleFont);
    painter->setPen(Theme::color(ThemeColor::TextPrimary));
    const QString title = QFontMetrics(titleFont).elidedText(
        m_frame.title, Qt::ElideRight, int(rect.width() - 54));
    painter->drawText(QPointF(40, 26), title);

    if (m_hintVisible && !m_frame.hint.isEmpty()) {
        QFont hintFont = board_type::font(board_type::kLabel);
        painter->setFont(hintFont);
        painter->setPen(board_type::mutedInk());
        painter->save();
        QPainterPath clip;
        clip.addRoundedRect(rect, 14, 14);
        painter->setClipPath(clip);
        painter->drawText(QRectF(15, rect.height() - 76, rect.width() - 50, 46),
                          Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignBottom, m_frame.hint);
        painter->restore();
    }

    // 右下角手柄：选中或悬停时才出现，不改变 boundingRect。
    if (isSelected() || m_handleHover || m_resizing) {
        const QRectF handle = resizeHandleRect();
        QColor grip = tone;
        grip.setAlpha(isSelected() || m_resizing ? 38 : 24);
        painter->setPen(Qt::NoPen);
        painter->setBrush(grip);
        painter->drawRoundedRect(handle.adjusted(3, 3, -2, -2), 4, 4);
        painter->setPen(QPen(tone, 1.2));
        for (int i = 1; i <= 3; ++i) {
            const qreal offset = 3.0 + i * 3.0;
            painter->drawLine(QPointF(handle.right() - offset, handle.bottom() - 2),
                              QPointF(handle.right() - 2, handle.bottom() - offset));
        }
    }
}

QVariant BoardFrameItem::itemChange(GraphicsItemChange change, const QVariant &value)
{
    if (change == ItemPositionChange && scene() != nullptr) {
        const QPointF snapped = boardSnapToGrid(value.toPointF());
        if (m_moving && !m_movePushed) {
            m_movePushed = true;
            emit moveStarted(m_frame.id);
        }
        return snapped;
    }
    if (change == ItemPositionHasChanged) {
        m_frame.rect.moveTo(pos());
        emit moved(m_frame.id, pos());
    }
    return QGraphicsObject::itemChange(change, value);
}

qreal BoardFrameItem::dragStartDistanceScene() const
{
    qreal scale = 1.0;
    if (scene() != nullptr && !scene()->views().isEmpty()) {
        scale = qAbs(scene()->views().constFirst()->transform().m11());
    }
    const qreal screen = qMax(4, QApplication::startDragDistance());
    return screen / qMax<qreal>(0.05, scale);
}

void BoardFrameItem::mousePressEvent(QGraphicsSceneMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_gestureCancelled = false; // 新的一次按下重新开始
    }
    if (event->button() == Qt::LeftButton && resizeHandleRect().contains(event->pos())
        && (isSelected() || m_handleHover)) {
        m_resizing = true;
        m_resizePushed = false;
        m_resizeStarted = false;
        m_resizeStartRect = m_frame.rect;
        m_resizeStartScenePos = event->scenePos();
        setCursor(Qt::SizeFDiagCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        m_moving = true;
        m_movePushed = false;
        m_dragStarted = false;
        m_moveStartScenePos = event->scenePos();
    }
    QGraphicsObject::mousePressEvent(event);
}

void BoardFrameItem::mouseMoveEvent(QGraphicsSceneMouseEvent *event)
{
    if (m_gestureCancelled) {
        event->accept();
        return;
    }
    if (m_resizing) {
        if (!m_resizeStarted) {
            const QPointF delta = event->scenePos() - m_resizeStartScenePos;
            if (std::hypot(delta.x(), delta.y()) < dragStartDistanceScene()) {
                event->accept();
                return;
            }
            m_resizeStarted = true;
        }
        if (!m_resizePushed) {
            m_resizePushed = true;
            emit resizeStarted(m_frame.id);
        }
        const QRectF next =
            boardResizedFromCorner(m_resizeStartRect, event->scenePos() - m_resizeStartScenePos,
                                   kBoardFrameMinWidth, kBoardFrameMinHeight);
        prepareGeometryChange();
        m_frame.rect = next;
        update();
        emit resized(m_frame.id, m_frame.rect);
        event->accept();
        return;
    }
    if (m_moving && !m_dragStarted) {
        const QPointF delta = event->scenePos() - m_moveStartScenePos;
        if (std::hypot(delta.x(), delta.y()) < dragStartDistanceScene()) {
            event->accept();
            return;
        }
        m_dragStarted = true;
    }
    QGraphicsObject::mouseMoveEvent(event);
}

void BoardFrameItem::cancelGestureState()
{
    m_moving = false;
    m_movePushed = false;
    m_dragStarted = false;
    m_resizing = false;
    m_resizePushed = false;
    m_resizeStarted = false;
    m_handleHover = false;
    m_gestureCancelled = true;
    unsetCursor();
}

void BoardFrameItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    m_gestureCancelled = false;
    if (m_resizing) {
        m_resizing = false;
        const bool started = m_resizeStarted;
        m_resizeStarted = false;
        const bool onHandle = resizeHandleRect().contains(event->pos());
        m_handleHover = onHandle;
        setCursor(onHandle ? Qt::SizeFDiagCursor : Qt::OpenHandCursor);
        update();
        if (started) {
            emit resizeFinished(m_frame.id);
        }
        event->accept();
        return;
    }
    const bool didDrag = m_dragStarted;
    m_moving = false;
    m_dragStarted = false;
    QGraphicsObject::mouseReleaseEvent(event);
    setCursor(Qt::OpenHandCursor);
    if (didDrag) {
        emit moveFinished(m_frame.id);
    }
}

void BoardFrameItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event)
{
    // 标题带双击改名：区域被卡盖住大半时，右键不一定落在区域上，双击标题更直接。
    if (event->button() == Qt::LeftButton && event->pos().y() <= 40.0) {
        emit renameRequested(m_frame.id);
        event->accept();
        return;
    }
    QGraphicsObject::mouseDoubleClickEvent(event);
}

void BoardFrameItem::updateHoverCursor(const QPointF &pos)
{
    const bool onHandle = resizeHandleRect().contains(pos);
    if (onHandle != m_handleHover) {
        m_handleHover = onHandle;
        update();
        if (!m_resizing) {
            setCursor(onHandle ? Qt::SizeFDiagCursor : Qt::OpenHandCursor);
        }
    }
}

void BoardFrameItem::hoverMoveEvent(QGraphicsSceneHoverEvent *event)
{
    updateHoverCursor(event->pos());
    QGraphicsObject::hoverMoveEvent(event);
}

void BoardFrameItem::hoverLeaveEvent(QGraphicsSceneHoverEvent *event)
{
    if (m_handleHover) {
        m_handleHover = false;
        update();
    }
    if (!m_resizing) {
        setCursor(Qt::OpenHandCursor);
    }
    QGraphicsObject::hoverLeaveEvent(event);
}

void BoardFrameItem::contextMenuEvent(QGraphicsSceneContextMenuEvent *event)
{
    emit contextMenuRequested(m_frame.id, event->screenPos());
    event->accept();
}

} // namespace jiwei
