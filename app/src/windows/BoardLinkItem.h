// 分析板上的一条连线：文本 / 颜色 / 粗细 / 单向或双向，加上曲线 / 直线 / 手动走形。
//
// 端点锚在两张卡的边上（`BoardGeometry` 的纯口径），线走在卡下面、区域上面。
// 形状分自动曲线 / 直线 / 手动：手动存一个相对中点的弯折点，选中后拖线身改。
// 文本默认是关系（支持 / 反驳 / 相关 / 导致），也可以自定义；颜色与粗细可单独改。
// 单向：起点小圆点 + 终点箭头；双向：两端箭头。标签在低缩放下隐藏（线还在）。
// 箭头与起点圆随线宽放大；选中只在路径 25% / 75% 画强调色圆点，不改线身粗细。
// 命中区比线宽（`shape()` 按最大线宽加粗），否则细线很难点中；右键删除或编辑。
#pragma once

#include <QColor>
#include <QGraphicsObject>
#include <QLineF>
#include <QPainterPath>
#include <QRectF>
#include <QString>

#include "data/BoardModel.h"

class QGraphicsSceneContextMenuEvent;
class QGraphicsSceneMouseEvent;
class QPainter;

namespace jiwei
{

class BoardCardItem;

/// 选中提示：在路径 25% / 75% 处画两枚强调色圆点，线本身粗细不变。
/// 正常绘制与低缩放覆盖层共用这一份，半径与颜色不会两处各写一套。
void paintBoardLinkSelectionMarkers(QPainter *painter, const QPainterPath &path, qreal linkWidth);

class BoardLinkItem : public QGraphicsObject
{
    Q_OBJECT

public:
    enum { Type = UserType + 3 };
    BoardLinkItem(const BoardLink &link, BoardCardItem *from, BoardCardItem *to,
                  QGraphicsItem *parent = nullptr);

    int type() const override { return Type; }
    QRectF boundingRect() const override;
    QPainterPath shape() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *widget) override;

    const BoardLink &link() const { return m_link; }
    QString id() const { return m_link.id; }
    /// 换掉整条线（文本 / 颜色 / 粗细 / 方向 / 形状 / 弯折 / 类型）：不重建 item，
    /// 选中态与鼠标抓取都保留。
    void setLink(const BoardLink &link);
    /// 手动弯折的经过点相对直线中点的偏移；只在 `Manual` 下有意义。
    void setBend(const QPointF &bend);
    bool showsBendHandle() const
    {
        return m_link.shape == BoardLinkShape::Manual && isSelected();
    }
    QPointF bendHandlePos() const;
    /// 从自动曲线切到手动时用的初始弯折：当前自动曲线中点相对直线中点的偏移。
    QPointF defaultManualBend() const;
    /// 探针：一次平移/缩放里 paint 被叫了几次（验证视口裁剪真的生效）。
    static int debugPaintCount();
    static void debugResetPaintCount();
    /// 探针用：`updateGeometry()` 被调了几次——一次卡片移动应只等于相邻连线数。
    static int debugGeometryCount();
    static void debugResetGeometryCount();
    /// 卡片移动 / 内容高度变了：重算锚点与包围盒（不重建项）。
    void updateGeometry();
    /// 低缩放批量绘制用：已缓存的起止点与颜色（不建 QPainterPath）。
    QLineF overviewLine() const;
    /// 低缩放批量绘制用：缓存的真实路径（曲线 / 直线 / 手动）。
    QPainterPath overviewPath() const;
    /// 低缩放裁剪用：这条线在场景里的外接矩形（与 `overviewPath()` 同一份缓存）。
    QRectF overviewBounds() const;
    QColor overviewColor() const;
    /// 两端卡片都被过滤隐藏时，线也藏起来。
    void updateVisibility();
    /// 密集板（>250 条线）：只画简化直线，省掉标签、箭头与虚线。
    void setDenseLabels(bool dense) { m_denseLabels = dense; update(); }
    bool denseLabels() const { return m_denseLabels; }

signals:
    void deleteRequested(const QString &id, const QPoint &globalPos);
    /// 几何变了（弯曲 / 手动拖点）：低缩放覆盖层要跟着重画。
    void geometryChanged(const QString &id);
    void bendEditStarted(const QString &id);
    void bendEditFinished(const QString &id, const QPointF &bend);

protected:
    void contextMenuEvent(QGraphicsSceneContextMenuEvent *event) override;
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;

private:
    QPainterPath linkPath() const;
    QRectF labelRect() const;
    QColor linkColor() const;
    void refreshToolTip();

    BoardLink m_link;
    BoardCardItem *m_from = nullptr;
    BoardCardItem *m_to = nullptr;
    /// paint / boundingRect / shape 会被场景反复问；端点不变时复用同一条路径。
    mutable QPainterPath m_cachedPath;
    mutable QPointF m_cachedStart;
    mutable QPointF m_cachedEnd;
    mutable bool m_pathValid = false;
    mutable QRectF m_cachedBoundingRect;
    mutable bool m_boundsValid = false;
    bool m_denseLabels = false;
    bool m_bendDragging = false;
    QPointF m_bendDragOffset;
};

} // namespace jiwei
