// 矢量图标渲染：早期实现用版式路径（24x24 视图框、EvenOdd 填充规则）画图标，
// Qt 侧把同一段图标路径交给 QSvgRenderer 渲染成位图，形状与完全一致。
#pragma once

#include <QColor>
#include <QPainterPath>
#include <QPixmap>
#include <QString>

#include "theme/Theme.h"

class QAbstractButton;

namespace jiwei
{

/// 把 24x24 视图框的 SVG path 数据渲染为 sizePx 逻辑像素的正方形图标。
/// devicePixel 传目标窗口的 devicePixelRatioF()，<=0 时取应用全局值。
QPixmap renderVectorIcon(const QString &pathData, const QColor &color, int sizePx,
                         qreal devicePixel = 0.0);

/// 用主题色渲染按钮图标，并登记"换主题后按新主题色重渲染"。
/// role 为 ThemeColor::None 时用 literal 固定色（语义色，不随主题变）。
void setThemedIcon(QAbstractButton *button, const QString &pathData, ThemeColor role, int sizePx,
                   const QColor &literal = QColor());

/// 描边图标：这里用描边/描边宽度画的路径（时间线窗的排序箭头、
/// 添加按钮的加号/减号 "M12,5V19M5,12H19" 等开放折线）。这类路径没有面积，
/// 按填充渲染出来是空的，必须描边。
///
/// 几何与等比缩放一致：按路径自身的包围盒等比缩放并居中到 sizePx 正方形，
/// 线宽随同一比例缩放（描边宽度与几何一起被拉伸变换缩放）；
/// 线端/拐角按当前设计圆角连接取圆角。
QPixmap renderStrokeIcon(const QPainterPath &path, const QColor &color, int sizePx,
                         qreal strokeWidth, qreal devicePixel = 0.0);

/// 同 setThemedIcon，用于描边图标。
void setThemedStrokeIcon(QAbstractButton *button, const QPainterPath &path, ThemeColor role,
                         int sizePx, qreal strokeWidth, const QColor &literal = QColor());

} // namespace jiwei
