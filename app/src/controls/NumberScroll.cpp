#include "NumberScroll.h"

#include "theme/Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QWheelEvent>

namespace jiwei
{
namespace
{
constexpr int kAnimationMs = 200;
constexpr qreal kOvershoot = 0.18; // 循环滚动的回弹余量

// 数字字体：粗体、#111827 固定色。字号取 48（早期版式写 32，实际落在
// 继承的控件默认字号上；数字生成用字段默认值 48，实拍字形高度与之一致）。
// 数字盒底 #F3F4F6 圆角 8 为固定设计，暗色主题下同样如此。
QFont digitFont(const QWidget *widget)
{
    QFont font = widget->font();
    font.setPixelSize(48);
    font.setBold(true);
    return font;
}
} // namespace

NumberScroll::NumberScroll(int maxValue, QWidget *parent)
    : QWidget(parent)
{
    // 设计：增加按钮 20 + 数字盒 50 + 减少按钮 20，宽 40
    setFixedSize(kDigitWidth, kDigitHeight + 2 * kArrowHeight);
    m_animation = new QPropertyAnimation(this, "scrollOffset", this);
    m_animation->setDuration(kAnimationMs);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
    setMaxValue(maxValue);
}

void NumberScroll::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF box(0, kArrowHeight, kDigitWidth, kDigitHeight);
    // 数字盒底色：写死浅灰 #F3F4F6；暗色主题下按需求反转成深底（取主题值）
    painter.setPen(Qt::NoPen);
    painter.setBrush(Theme::color(ThemeColor::NumberBox));
    painter.drawRoundedRect(box, 8, 8);

    painter.setFont(digitFont(this));
    // 数字颜色：写死 #111827；暗色主题下反转成白字（取主题值）
    painter.setPen(Theme::color(ThemeColor::NumberInk));
    // 数字区域下移箭头区高度；裁剪保证数字不画进箭头区
    painter.save();
    painter.setClipRect(box);
    painter.translate(0, kArrowHeight);
    // 视口上下各画一整圈循环数字：跨多位的同向绕行滚动（进位/借位）需要用到
    const int mod = m_maxValue + 1;
    for (int i = -mod; i <= 2 * mod; ++i) {
        const int digit = ((i % mod) + mod) % mod;
        const qreal y = qreal(i) * kDigitHeight + m_offset * kDigitHeight;
        if (y > kDigitHeight || y + kDigitHeight < 0) {
            continue;
        }
        painter.drawText(QRectF(0, y, kDigitWidth, kDigitHeight), Qt::AlignCenter,
                         QString::number(digit));
    }
    painter.restore();

    // 上下箭头（仅可编辑时绘制）
    // 颜色与透明度来自主题：浅色沿用 #6B7280 @9%；暗色换成更亮的灰 @30%
    // ——箭头画在数字盒外面、底色是页面底色，暗色下纯黑底上 9% 深灰几乎看不见。
    if (m_editable) {
        QPen pen(Theme::color(ThemeColor::ScrollArrow), 2);
        pen.setCapStyle(Qt::FlatCap);   // 平头线帽
        pen.setJoinStyle(Qt::MiterJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        const qreal cx = width() / 2.0;
        const qreal upY = kArrowHeight / 2.0; // 上箭头（row 0，24x12 的 "^" 形）
        painter.drawPolyline(QPolygonF({QPointF(cx - 12, upY + 6), QPointF(cx, upY - 6),
                                        QPointF(cx + 12, upY + 6)}));
        const qreal downY = height() - kArrowHeight / 2.0; // 下箭头（row 2）
        painter.drawPolyline(QPolygonF({QPointF(cx - 12, downY - 6), QPointF(cx, downY + 6),
                                        QPointF(cx + 12, downY - 6)}));
    }
}

void NumberScroll::mousePressEvent(QMouseEvent *event)
{
    if (!m_editable || event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    // 点按上半区 +1、下半区 -1（按钮点击/按钮点击，循环取模）
    if (event->position().y() < kArrowHeight) {
        step(1);
    } else if (event->position().y() > height() - kArrowHeight) {
        step(-1);
    } else {
        QWidget::mousePressEvent(event);
    }
}

void NumberScroll::step(int delta)
{
    const int mod = m_maxValue + 1;
    const int target = ((m_value + delta) % mod + mod) % mod;
    if (target == m_value) {
        return;
    }
    setValue(target, true, delta > 0 ? ScrollDirection::Up : ScrollDirection::Down);
}

void NumberScroll::wheelEvent(QWheelEvent *event)
{
    if (!m_editable) {
        event->ignore();
        return;
    }
    const int delta = event->angleDelta().y() > 0 ? 1 : -1;
    const int target = ((m_value + delta) % (m_maxValue + 1) + (m_maxValue + 1)) % (m_maxValue + 1);
    event->accept();
    if (target != m_value) {
        setValue(target, true, delta > 0 ? ScrollDirection::Up : ScrollDirection::Down);
    }
}

void NumberScroll::setValue(int value, bool animate, ScrollDirection direction)
{
    const int clamped = qBound(0, value, m_maxValue);
    if (clamped == m_value) {
        return;
    }
    const int from = m_value;
    m_value = clamped;

    m_animation->stop();
    disconnect(m_animation, &QPropertyAnimation::finished, nullptr, nullptr);

    if (!animate) {
        setScrollOffset(qreal(-clamped));
        emit valueChanged(m_value);
        return;
    }

    ScrollDirection dir = direction;
    if (dir == ScrollDirection::Auto) {
        // 未指定方向时按本位数值增减判断（滚轮/点按等单控件场景）
        dir = clamped > from ? ScrollDirection::Up : ScrollDirection::Down;
    }

    if (dir == ScrollDirection::Up && clamped < from) {
        // 整体增加但本位回落（进位 9→0，或跨多位如 5→0）：继续向上绕行，
        // 经 max、0(额外)…滚到目标位后瞬间归位（滚动到位后归位语义）
        m_animation->setEasingCurve(QEasingCurve::OutQuad);
        m_animation->setStartValue(m_offset);
        m_animation->setEndValue(qreal(-(clamped + m_maxValue + 1)));
        connect(m_animation, &QPropertyAnimation::finished, this, [this, clamped]() {
            m_animation->stop();
            setScrollOffset(qreal(-clamped));
        });
    } else if (dir == ScrollDirection::Down && clamped > from) {
        // 整体减少但本位进位（借位 0→9，或跨多位如 0→5）：继续向下绕行，
        // 经 0(额外)、max…滚到目标位后瞬间归位
        m_animation->setEasingCurve(QEasingCurve::OutQuad);
        m_animation->setStartValue(m_offset);
        m_animation->setEndValue(qreal(m_maxValue + 1 - clamped));
        connect(m_animation, &QPropertyAnimation::finished, this, [this, clamped]() {
            m_animation->stop();
            setScrollOffset(qreal(-clamped));
        });
    } else {
        // 与整体方向一致的本位变化：直接滚一格或数格（常规滚动无缓动）
        m_animation->setEasingCurve(QEasingCurve::Linear);
        m_animation->setStartValue(m_offset);
        m_animation->setEndValue(qreal(-clamped));
    }
    m_animation->start();
    emit valueChanged(m_value);
}

void NumberScroll::setMaxValue(int maxValue)
{
    const int bounded = qBound(0, maxValue, 9);
    if (bounded == m_maxValue) {
        return; // 计时页每秒都会调一次；值没变不重画
    }
    m_maxValue = bounded;
    if (m_value > m_maxValue) {
        setValue(m_maxValue, false);
    }
    update();
}

} // namespace jiwei
