#include "VectorIcon.h"

#include <QAbstractButton>
#include <QGuiApplication>
#include <QPainter>
#include <QSvgRenderer>

namespace jiwei
{

QPixmap renderVectorIcon(const QString &pathData, const QColor &color, int sizePx, qreal devicePixel)
{
    const qreal dpr = devicePixel > 0 ? devicePixel : qApp->devicePixelRatio();

    // fill-rule 用 EvenOdd：与几何路径的默认填充规则一致
    // （统计/设置等由内外轮廓组成的图标依赖该规则挖出镂空部分）。
    const QString svg = QStringLiteral(
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='%1' fill='%2' fill-rule='evenodd'/></svg>")
                            .arg(pathData, color.name());

    QSvgRenderer renderer(svg.toUtf8());
    QPixmap pixmap(int(sizePx * dpr), int(sizePx * dpr));
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter, QRectF(0, 0, sizePx * dpr, sizePx * dpr));
    painter.end();
    pixmap.setDevicePixelRatio(dpr);
    return pixmap;
}

void setThemedIcon(QAbstractButton *button, const QString &pathData, ThemeColor role, int sizePx,
                   const QColor &literal)
{
    if (button == nullptr) {
        return;
    }
    // 图标是烘焙好的位图，改不了颜色只能重渲染；角色在回调里重新求值，
    // 所以换主题时会自动用新主题色画一遍（登记在按钮上，按钮销毁即注销）。
    Theme::onThemeChanged(button, [button, pathData, role, sizePx, literal]() {
        const QColor color = role == ThemeColor::None ? literal : Theme::color(role);
        button->setIcon(renderVectorIcon(pathData, color, sizePx, button->devicePixelRatioF()));
    });
    const QColor color = role == ThemeColor::None ? literal : Theme::color(role);
    button->setIcon(renderVectorIcon(pathData, color, sizePx, button->devicePixelRatioF()));
}

QPixmap renderStrokeIcon(const QPainterPath &path, const QColor &color, int sizePx,
                         qreal strokeWidth, qreal devicePixel)
{
    const qreal dpr = devicePixel > 0 ? devicePixel : qApp->devicePixelRatio();
    QPixmap pixmap(qRound(sizePx * dpr), qRound(sizePx * dpr));
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(dpr);

    const QRectF bounds = path.boundingRect();
    // 退化成一条水平/垂直线的路径（减号 "M5,12H19"）包围盒高度为 0，
    // isEmpty() 会为真，这里只排除"完全为空"的情况。
    if ((bounds.width() <= 0 && bounds.height() <= 0) || sizePx <= 0) {
        return pixmap;
    }

    // 路径等比缩放：等比缩放到目标正方形并居中，线宽随几何一起缩放
    const qreal scaleX = bounds.width() > 0 ? sizePx / bounds.width() : 1e9;
    const qreal scaleY = bounds.height() > 0 ? sizePx / bounds.height() : 1e9;
    const qreal scale = qMin(scaleX, scaleY);

    // QPixmap 一旦设了 devicePixelRatio，QPainter 的坐标就是**逻辑**像素
    //（画布大小是 sizePx x sizePx，不是 sizePx*dpr），所以这里全部按逻辑单位走。
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(sizePx / 2.0, sizePx / 2.0);
    painter.scale(scale, scale);
    painter.translate(-bounds.center());
    QPen pen(color, strokeWidth);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(path);
    painter.end();
    return pixmap;
}

void setThemedStrokeIcon(QAbstractButton *button, const QPainterPath &path, ThemeColor role,
                         int sizePx, qreal strokeWidth, const QColor &literal)
{
    if (button == nullptr) {
        return;
    }
    Theme::onThemeChanged(button, [button, path, role, sizePx, strokeWidth, literal]() {
        const QColor color = role == ThemeColor::None ? literal : Theme::color(role);
        button->setIcon(renderStrokeIcon(path, color, sizePx, strokeWidth,
                                        button->devicePixelRatioF()));
    });
    const QColor color = role == ThemeColor::None ? literal : Theme::color(role);
    button->setIcon(renderStrokeIcon(path, color, sizePx, strokeWidth,
                                     button->devicePixelRatioF()));
}

} // namespace jiwei
