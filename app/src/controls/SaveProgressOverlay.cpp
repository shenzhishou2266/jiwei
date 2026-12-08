#include "controls/SaveProgressOverlay.h"

#include "theme/Theme.h"

#include <QEvent>
#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QTimer>

namespace jiwei
{

SaveProgressOverlay::SaveProgressOverlay(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("jiweiSaveProgressOverlay"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFixedSize(236, 72);
    hide();

    m_delayTimer = new QTimer(this);
    m_delayTimer->setSingleShot(true);
    m_delayTimer->setInterval(180); // 太快完成的保存不闪一张卡片
    connect(m_delayTimer, &QTimer::timeout, this, [this]() {
        if (m_provider == nullptr) {
            return;
        }
        refreshFromProvider();
        reposition();
        raise();
        show();
        m_tickTimer->start(80);
    });

    m_tickTimer = new QTimer(this);
    m_tickTimer->setInterval(80);
    connect(m_tickTimer, &QTimer::timeout, this, [this]() { refreshFromProvider(); });

    Theme::onThemeChanged(this, [this]() { update(); });
}

void SaveProgressOverlay::start(ProgressProvider provider)
{
    stop();
    m_provider = std::move(provider);
    if (m_provider == nullptr) {
        return;
    }
    m_done = 0;
    m_total = 0;
    m_elapsed.start();
    if (parentWidget() != nullptr) {
        parentWidget()->installEventFilter(this);
    }
    m_delayTimer->start();
}

void SaveProgressOverlay::stop()
{
    m_delayTimer->stop();
    m_tickTimer->stop();
    if (parentWidget() != nullptr) {
        parentWidget()->removeEventFilter(this);
    }
    m_provider = nullptr;
    hide();
}

void SaveProgressOverlay::refreshFromProvider()
{
    if (m_provider == nullptr) {
        return;
    }
    const std::pair<int, int> progress = m_provider();
    m_done = qMax(0, progress.first);
    m_total = qMax(0, progress.second);
    update();
}

void SaveProgressOverlay::reposition()
{
    QWidget *parent = parentWidget();
    if (parent == nullptr) {
        return;
    }
    const int x = qMax(0, (parent->width() - width()) / 2);
    const int y = qMax(0, (parent->height() - height()) / 2);
    move(x, y);
}

bool SaveProgressOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        reposition();
    }
    return QWidget::eventFilter(watched, event);
}

void SaveProgressOverlay::paintEvent(QPaintEvent *)
{
    const Theme &theme = Theme::current();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // 卡片底 + 1px 描边（与输入卡同一套颜色，避免出现第二种"浮层"
    const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath body;
    body.addRoundedRect(card, 12, 12);
    painter.fillPath(body, theme.cardBackground);
    painter.setPen(QPen(theme.borderColor, 1));
    painter.drawPath(body);

    const qreal cx = 37.0;
    const qreal cy = height() / 2.0;
    const qreal radius = 17.0;
    const QRectF ring(cx - radius, cy - radius, radius * 2, radius * 2);
    const QColor accent = Theme::color(ThemeColor::StatusGreen);

    painter.setPen(QPen(theme.borderColor, 3.2, Qt::SolidLine, Qt::RoundCap));
    painter.drawArc(ring, 90 * 16, -360 * 16);

    if (m_total > 0) {
        const qreal ratio = qBound(0.0, qreal(m_done) / qreal(m_total), 1.0);
        if (ratio > 0.0) {
            painter.setPen(QPen(accent, 3.2, Qt::SolidLine, Qt::RoundCap));
            painter.drawArc(ring, 90 * 16, -int(360.0 * 16.0 * ratio));
        } else {
            // 第一张还在解：一小段弧慢速转，表示"活着"，但旁边同时写着 0/N。
            const int angle = int(m_elapsed.elapsed() * 0.36) % 360;
            painter.setPen(QPen(accent, 3.2, Qt::SolidLine, Qt::RoundCap));
            painter.drawArc(ring, (90 - angle) * 16, -36 * 16);
        }
    } else {
        // 没有图片可解（只有语音 / 引用型）：短促的不确定弧，通常闪不出来。
        const int angle = int(m_elapsed.elapsed() * 0.36) % 360;
        painter.setPen(QPen(accent, 3.2, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(ring, (90 - angle) * 16, -90 * 16);
    }

    const QString title = m_total > 0
                              ? QStringLiteral("正在保存图片 %1/%2").arg(m_done).arg(m_total)
                              : QStringLiteral("正在保存…");
    QString subtitle;
    if (m_elapsed.elapsed() > 6000) {
        if (m_total > 0 && m_done < m_total) {
            subtitle = QStringLiteral("图片较大，仍在处理");
        } else if (m_total > 0) {
            subtitle = QStringLiteral("正在写入记录…");
        } else {
            subtitle = QStringLiteral("仍在处理…");
        }
    }

    const int textX = 68;
    const int textWidth = width() - textX - 12;
    QFont titleFont = font();
    titleFont.setPixelSize(12);
    titleFont.setWeight(QFont::Medium);
    painter.setFont(titleFont);
    painter.setPen(theme.textPrimary);
    const QRect titleRect(textX, subtitle.isEmpty() ? cy - 10 : cy - 20, textWidth, 20);
    painter.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(title, Qt::ElideRight, textWidth));

    if (!subtitle.isEmpty()) {
        QFont subFont = font();
        subFont.setPixelSize(10);
        painter.setFont(subFont);
        painter.setPen(theme.textSecondary);
        const QRect subRect(textX, cy + 2, textWidth, 16);
        painter.drawText(subRect, Qt::AlignLeft | Qt::AlignVCenter,
                         painter.fontMetrics().elidedText(subtitle, Qt::ElideRight, textWidth));
    }
}

} // namespace jiwei
