// 分析板的一个区域（虚线框 + 标题 + 空区提示）。
//
// Phase 4：区域可拖动（里面的卡跟着走）、可右键重命名/删除（删区域不删卡）。
// 卡片在区域之上，所以空白处左键拖的是区域；真正的空白画布仍由视图平移。
#pragma once

#include <QColor>
#include <QGraphicsObject>

#include "data/BoardModel.h"

class QGraphicsSceneContextMenuEvent;
class QGraphicsSceneHoverEvent;
class QGraphicsSceneMouseEvent;

namespace jiwei
{

/// 四个默认色调的色值。
QColor boardFrameToneColor(BoardFrameTone tone);
/// 区域实际用的颜色：自选色优先，空/坏值回退到 tone。
QColor boardFrameColor(const BoardFrame &frame);

class BoardFrameItem : public QGraphicsObject
{
    Q_OBJECT

public:
    enum { Type = UserType + 2 };
    explicit BoardFrameItem(const BoardFrame &frame, QGraphicsItem *parent = nullptr);

    int type() const override { return Type; }
    QRectF boundingRect() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *widget) override;

    const BoardFrame &frame() const { return m_frame; }
    /// 增量变更（ADR-0105）：只换区域的数据/位置/大小，不重建项。
    void setFrame(const BoardFrame &frame);
    void setHintVisible(bool visible);
    /// 打断还没松手的拖动 / 缩放（撤销/重做落在手势中途时用）：下一次移动从新位置起算。
    void cancelGestureState();

signals:
    void moveStarted(const QString &id);
    void moved(const QString &id, const QPointF &pos);
    void moveFinished(const QString &id);
    /// 右下角手柄开始拖动：区域改大小，里面的卡不动。
    void resizeStarted(const QString &id);
    void resized(const QString &id, const QRectF &rect);
    void resizeFinished(const QString &id);
    void contextMenuRequested(const QString &id, const QPoint &globalPos);
    /// 双击标题带：窗口弹出重命名（右键菜单仍保留）。
    void renameRequested(const QString &id);

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override;
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override;
    void hoverMoveEvent(QGraphicsSceneHoverEvent *event) override;
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent *event) override;

private:
    QRectF resizeHandleRect() const;
    void updateHoverCursor(const QPointF &pos);
    /// 起拖阈值（按当前缩放换算成场景单位）：点一下/抖一下不挪区域、不吸格。
    qreal dragStartDistanceScene() const;

    BoardFrame m_frame;
    bool m_hintVisible = true;
    bool m_moving = false;
    bool m_movePushed = false;
    bool m_dragStarted = false;
    /// 手势被撤销/重做打断：手还按着也不再让 Qt 的默认拖动挪这个区域。
    bool m_gestureCancelled = false;
    QPointF m_moveStartScenePos;
    bool m_resizing = false;
    bool m_resizePushed = false;
    bool m_resizeStarted = false;
    bool m_handleHover = false;
    QRectF m_resizeStartRect;
    QPointF m_resizeStartScenePos;
};

} // namespace jiwei
