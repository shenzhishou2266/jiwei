// 编辑闹钟的时间滚轮：时 / 分两列，只露三档（上一档 / 选中 / 下一档）。
//
// 交互：滚轮、↑↓、点击上下数字、直接敲数字（如 "07"）、PageUp/PageDown 走 5 格。
// 视觉：中间一条横跨两列的选中带；颜色全部在 paintEvent 里现取 Theme，换主题会跟着重绘。
#pragma once

#include <QEasingCurve>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <QWidget>

#include <functional>

#include "theme/Theme.h"

namespace jiwei
{

class TimeWheel : public QWidget
{
public:
    explicit TimeWheel(int count, QWidget *parent = nullptr) : QWidget(parent), m_count(count)
    {
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("滚轮或 ↑↓ 调整；按住上下数字可连续变化；也可以直接输入"));
        connect(&m_typeReset, &QTimer::timeout, this, [this] { m_typed.clear(); });
        // 按住上下数字：先停 350ms，再以 55ms 一格连续走（00→30 约 2 秒）。
        m_repeatTimer.setSingleShot(true);
        connect(&m_repeatTimer, &QTimer::timeout, this, [this] {
            if (m_repeatDir != 0) {
                startAutoScroll();
            }
        });
        m_autoTimer.setInterval(16);
        m_autoTimer.setTimerType(Qt::PreciseTimer);
        connect(&m_autoTimer, &QTimer::timeout, this, &TimeWheel::advanceAutoScroll);

        // 滚动动画：数字的位置是小数，逐帧从当前位置滑到目标位置。
        m_scroll.setEasingCurve(QEasingCurve::OutCubic);
        connect(&m_scroll, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &value) {
                    m_position = value.toReal();
                    update();
                });
        connect(&m_scroll, &QVariantAnimation::finished, this, [this] {
            m_position = m_displayTarget;
            update();
        });
    }

    int value() const { return m_value; }

    /// `animate=false` 用于对话框初始回填：直接落到目标，不播一轮滚动。
    void setValue(int value, bool animate = true)
    {
        value = ((value % m_count) + m_count) % m_count;
        if (value == m_value) {
            return;
        }
        stopAutoScroll();
        const int delta = shortestDelta(m_value, value);
        m_value = value;
        const qreal target = m_displayTarget + delta;
        if (!animate) {
            m_scroll.stop();
            m_position = target;
            m_displayTarget = target;
            update();
            if (onChanged) {
                onChanged(m_value);
            }
            return;
        }

        const bool retargeting = m_scroll.state() == QAbstractAnimation::Running;
        const qreal distance = qAbs(target - m_position);
        // 单击 / 滚轮：150–300ms 的滚动；连续重定向时收短到 55–90ms，保证跟得上。
        animateToPosition(target,
                          retargeting ? qBound(55, int(50 + 6.0 * distance), 90)
                                      : qBound(150, int(100 + 12.0 * distance), 300));
        if (onChanged) {
            onChanged(m_value);
        }
    }

    void step(int delta) { setValue(m_value + delta); }

    std::function<void(int)> onChanged;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const int center = height() / 2;
        constexpr int kRowStep = 38;
        const int base = qFloor(m_position);
        for (int index = base - 1; index <= base + 2; ++index) {
            const qreal diff = index - m_position;
            const qreal alpha = qMax(0.0, 1.0 - qAbs(diff) * 0.5);
            if (alpha < 0.04) {
                continue;
            }
            const int shown = ((index % m_count) + m_count) % m_count;
            const QString text = QStringLiteral("%1").arg(shown, 2, 10, QLatin1Char('0'));
            const qreal closeness = qMax(0.0, 1.0 - qAbs(diff));
            QFont font = this->font();
            font.setPixelSize(qBound(16, 20 + qRound(16.0 * closeness), 36));
            font.setWeight(qAbs(diff) < 0.5 ? QFont::DemiBold : QFont::Normal);
            painter.setFont(font);
            painter.setPen(qAbs(diff) < 0.5 ? Theme::color(ThemeColor::TextPrimary)
                                           : Theme::color(ThemeColor::MutedText));
            painter.setOpacity(alpha);
            painter.drawText(QRectF(0, center + diff * kRowStep - 20, width(), 40),
                             Qt::AlignCenter, text);
        }
        painter.setOpacity(1.0);
    }

    void wheelEvent(QWheelEvent *event) override
    {
        step(event->angleDelta().y() > 0 ? -1 : 1);
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        setFocus();
        m_repeatTimer.stop();
        if (m_autoTimer.isActive()) {
            stopAutoScroll();
            snapToNearest();
        }
        m_repeatDir = 0;
        const int off = qRound((event->position().y() - height() / 2.0) / 38.0);
        if (off != 0) {
            m_repeatDir = qBound(-1, off, 1);
            step(m_repeatDir);
            m_repeatTimer.start(350);
        }
        QWidget::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        m_repeatTimer.stop();
        if (m_autoTimer.isActive()) {
            stopAutoScroll();
            snapToNearest();
        }
        m_repeatDir = 0;
        QWidget::mouseReleaseEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        m_repeatTimer.stop();
        if (m_autoTimer.isActive()) {
            stopAutoScroll();
            snapToNearest();
        }
        m_repeatDir = 0;
        QWidget::leaveEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        switch (event->key()) {
        case Qt::Key_Up:
        case Qt::Key_Down: {
            if (event->isAutoRepeat()) {
                event->accept();
                return;
            }
            // 和鼠标按住同一条路：先走一格，350ms 后进入匀速连续滚动。
            m_repeatTimer.stop();
            if (m_autoTimer.isActive()) {
                stopAutoScroll();
                snapToNearest();
            }
            m_repeatDir = event->key() == Qt::Key_Up ? -1 : 1;
            step(m_repeatDir);
            m_repeatTimer.start(350);
            return;
        }
        case Qt::Key_PageUp:
            if (!event->isAutoRepeat()) {
                step(-5);
            }
            return;
        case Qt::Key_PageDown:
            if (!event->isAutoRepeat()) {
                step(5);
            }
            return;
        case Qt::Key_Home:
            setValue(0);
            return;
        case Qt::Key_End:
            setValue(m_count - 1);
            return;
        default:
            break;
        }
        const QString typed = event->text();
        if (typed.size() == 1 && typed.at(0).isDigit()) {
            if (m_typed.size() >= 2) {
                m_typed.clear();
            }
            m_typed += typed;
            int value = m_typed.toInt();
            if (value > m_count - 1) {
                m_typed = typed;
                value = typed.toInt();
            }
            setValue(value);
            m_typeReset.start(900);
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void keyReleaseEvent(QKeyEvent *event) override
    {
        if ((event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)
            && !event->isAutoRepeat()) {
            m_repeatTimer.stop();
            if (m_autoTimer.isActive()) {
                stopAutoScroll();
                snapToNearest();
            }
            m_repeatDir = 0;
            return;
        }
        QWidget::keyReleaseEvent(event);
    }

    void focusInEvent(QFocusEvent *event) override
    {
        QWidget::focusInEvent(event);
        if (parentWidget()) {
            parentWidget()->update();
        }
    }

    void focusOutEvent(QFocusEvent *event) override
    {
        m_repeatTimer.stop();
        if (m_autoTimer.isActive()) {
            stopAutoScroll();
            snapToNearest();
        }
        m_repeatDir = 0;
        QWidget::focusOutEvent(event);
        if (parentWidget()) {
            parentWidget()->update();
        }
    }

private:
    int wrapValue(int value) const { return ((value % m_count) + m_count) % m_count; }

    int shortestDelta(int from, int to) const
    {
        int delta = (to - from) % m_count;
        if (delta > m_count / 2) {
            delta -= m_count;
        } else if (delta < -m_count / 2) {
            delta += m_count;
        }
        return delta;
    }

    void animateToPosition(qreal target, int duration)
    {
        m_displayTarget = target;
        m_scroll.stop();
        m_scroll.setStartValue(m_position);
        m_scroll.setEndValue(target);
        m_scroll.setDuration(duration);
        m_scroll.setEasingCurve(QEasingCurve::OutCubic);
        m_scroll.start();
    }

    /// 长按连续滚动用固定速度（1 行 / 75ms），不再每次重启动画——重启动画会一冲一停。
    void startAutoScroll()
    {
        if (m_repeatDir == 0 || m_autoTimer.isActive()) {
            return;
        }
        m_scroll.stop();
        m_displayTarget = m_position;
        m_autoClock.start();
        m_lastAutoTick = 0;
        m_autoTimer.start();
    }

    void stopAutoScroll()
    {
        m_autoTimer.stop();
    }

    void advanceAutoScroll()
    {
        const qint64 now = m_autoClock.elapsed();
        qint64 delta = now - m_lastAutoTick;
        m_lastAutoTick = now;
        if (delta <= 0) {
            return;
        }
        delta = qMin<qint64>(delta, 50); // 事件循环卡顿时不一次跳好几行
        m_position += m_repeatDir * (qreal(delta) / 75.0);
        m_displayTarget = m_position;
        const int value = wrapValue(qRound(m_position));
        if (value != m_value) {
            m_value = value;
            if (onChanged) {
                onChanged(m_value);
            }
        }
        update();
    }

    /// 松手 / 移出后吸到最近一格，只补最后半行，不再重播整段。
    void snapToNearest()
    {
        const qreal nearest = qRound(m_position);
        const int value = wrapValue(int(nearest));
        const bool changed = value != m_value;
        m_value = value;
        if (qAbs(nearest - m_position) < 0.01) {
            m_scroll.stop();
            m_position = nearest;
            m_displayTarget = nearest;
            update();
        } else {
            animateToPosition(nearest, 120);
        }
        if (changed && onChanged) {
            onChanged(m_value);
        }
    }

    int m_count = 60;
    int m_value = 0;
    qreal m_position = 0.0;
    qreal m_displayTarget = 0.0;
    QString m_typed;
    QTimer m_typeReset;
    QTimer m_repeatTimer;
    QTimer m_autoTimer;
    QElapsedTimer m_autoClock;
    qint64 m_lastAutoTick = 0;
    QVariantAnimation m_scroll;
    int m_repeatDir = 0;
};

class TimeWheelPicker : public QWidget
{
public:
    explicit TimeWheelPicker(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("alarmTimeWheel"));
        setFixedSize(280, 130);
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        m_hour = new TimeWheel(24, this);
        m_hour->setObjectName(QStringLiteral("alarmHourWheel"));
        m_hour->setFixedWidth(96);
        m_minute = new TimeWheel(60, this);
        m_minute->setObjectName(QStringLiteral("alarmMinuteWheel"));
        m_minute->setFixedWidth(96);

        auto *colon = new QLabel(QStringLiteral(":"), this);
        colon->setObjectName(QStringLiteral("alarmWheelColon"));
        colon->setAlignment(Qt::AlignCenter);
        colon->setFixedWidth(26);
        QFont colonFont = colon->font();
        colonFont.setPixelSize(32);
        colonFont.setWeight(QFont::DemiBold);
        colon->setFont(colonFont);
        colon->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                 .arg(Theme::color(ThemeColor::MutedText).name()));

        layout->addStretch(1);
        layout->addWidget(m_hour);
        layout->addWidget(colon);
        layout->addWidget(m_minute);
        layout->addStretch(1);

        m_hour->onChanged = [this](int) {
            if (onChanged) {
                onChanged();
            }
        };
        m_minute->onChanged = [this](int) {
            if (onChanged) {
                onChanged();
            }
        };
    }

    int hour() const { return m_hour->value(); }
    int minute() const { return m_minute->value(); }

    void setTime(int hour, int minute)
    {
        m_hour->setValue(hour, false);
        m_minute->setValue(minute, false);
    }

    void focusHour() { m_hour->setFocus(); }

    std::function<void()> onChanged;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool focused = m_hour->hasFocus() || m_minute->hasFocus();
        const QRectF band(10, height() / 2.0 - 24, width() - 20, 48);
        QColor fill = Theme::color(ThemeColor::AccentColor);
        fill.setAlpha(focused ? 20 : 12);
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(band, 10, 10);
        QColor line = Theme::color(ThemeColor::AccentColor);
        line.setAlpha(focused ? 100 : 55);
        painter.setPen(QPen(line, 1));
        painter.drawLine(QPointF(band.left() + 10, band.top()),
                         QPointF(band.right() - 10, band.top()));
        painter.drawLine(QPointF(band.left() + 10, band.bottom()),
                         QPointF(band.right() - 10, band.bottom()));
    }

private:
    TimeWheel *m_hour = nullptr;
    TimeWheel *m_minute = nullptr;
};

} // namespace jiwei
