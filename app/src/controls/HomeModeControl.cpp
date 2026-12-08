#include "controls/HomeModeControl.h"

#include "theme/Theme.h"

#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

namespace jiwei
{
namespace
{
constexpr int kDotArea = 16;
constexpr int kDotCount = 3;
constexpr int kWidth = kDotArea * kDotCount;
constexpr int kHeight = 16;
} // namespace

HomeModeControl::HomeModeControl(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("homeModeControl"));
    setFixedSize(kWidth, kHeight);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    setProperty("homeMode", homeModeName(m_mode));
}

void HomeModeControl::setMode(HomeMode mode)
{
    if (m_mode == mode) {
        return;
    }
    m_mode = mode;
    setProperty("homeMode", homeModeName(m_mode));
    update();
}

int HomeModeControl::indexAt(const QPoint &point) const
{
    if (point.x() < 0 || point.x() >= kWidth || point.y() < 0 || point.y() >= kHeight) {
        return -1;
    }
    return point.x() / kDotArea;
}

QString HomeModeControl::tooltipFor(int index)
{
    switch (index) {
    case 0:
        return QStringLiteral("番茄钟");
    case 1:
        return QStringLiteral("计时器");
    case 2:
        return QStringLiteral("闹钟");
    default:
        return QString();
    }
}

void HomeModeControl::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    for (int index = 0; index < kDotCount; ++index) {
        const QPointF center(kDotArea * index + kDotArea / 2.0, kHeight / 2.0);
        if (static_cast<int>(m_mode) == index) {
            painter.setBrush(Theme::color(ThemeColor::AccentColor));
            painter.drawRoundedRect(QRectF(center.x() - 7.0, center.y() - 3.0, 14.0, 6.0), 3.0,
                                    3.0);
        } else {
            const bool hover = index == m_hoverIndex;
            painter.setBrush(Theme::color(hover ? ThemeColor::TextSecondary
                                               : ThemeColor::MutedText));
            const qreal diameter = hover ? 8.0 : 6.0;
            painter.drawEllipse(center, diameter / 2.0, diameter / 2.0);
        }
    }
}

void HomeModeControl::mouseMoveEvent(QMouseEvent *event)
{
    const int index = indexAt(event->position().toPoint());
    if (index != m_hoverIndex) {
        m_hoverIndex = index;
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void HomeModeControl::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const int index = indexAt(event->position().toPoint());
        if (index >= 0) {
            emit modeRequested(static_cast<HomeMode>(index));
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void HomeModeControl::leaveEvent(QEvent *event)
{
    if (m_hoverIndex >= 0) {
        m_hoverIndex = -1;
        update();
    }
    QWidget::leaveEvent(event);
}

bool HomeModeControl::event(QEvent *event)
{
    // 逐点 tooltip：QWidget::setToolTip() 只能整块一个，这里按 16px 段分。
    if (event->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(event);
        const int index = indexAt(help->pos());
        if (index >= 0) {
            QToolTip::showText(help->globalPos(), tooltipFor(index), this,
                               QRect(kDotArea * index, 0, kDotArea, kHeight));
            return true;
        }
        QToolTip::hideText();
        return true;
    }
    return QWidget::event(event);
}

} // namespace jiwei
