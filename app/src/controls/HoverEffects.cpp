#include "HoverEffects.h"

#include "theme/Theme.h"

#include <QCursor>
#include <QEasingCurve>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionButton>
#include <QStylePainter>
#include <QTimer>
#include <QToolTip>
#include <QVariantAnimation>

#include <cmath>
#include <vector>

namespace jiwei
{
namespace
{
// 悬停提示的初始延迟默认 400ms。
constexpr int kTooltipInitialDelayMs = 400;

// 卡片悬停上浮距离与时长（位移动画 Y=-2 / 0.2s）。
constexpr qreal kCardLiftDistance = 2.0;
constexpr int kCardAnimationMs = 200;

// 卡片阴影参数（阴影：模糊半径 12 /
// 阴影深度 2 / 不透明度 0.04→0.08）。
//
// 模糊半径必须按当前设计模糊半径原样取（sigma ≈ 模糊半径/2 = 6）：早期为了"塞进"
// 卡片预留的 6px 绘制余量把模糊缩到了 6（sigma 3.5），实测卡片**上边缘**的阴影只剩
// 2px 宽、最深处 0.8% 不透明度（下边缘 6.5px / 2.8%），应是上边缘 6px 宽 / 1.5%，
// 于是上沿看上去"没有阴影"。现在按当前设计取值，上边缘剖面与逐点吻合（0~6px 内
// 误差 < 0.2 亮度），代价是阴影在 6px 余量处被截断——上沿截断量 1.4 亮度（不可辨），
// 下沿 1.7%，见 cardShadowPatch 的余量说明。
constexpr qreal kShadowDepth = 2.0;
constexpr qreal kShadowBlur = 12.0;
constexpr qreal kShadowBaseAlpha = 0.04;
constexpr qreal kShadowHoverAlpha = 0.08;

// 按钮阴影参数（按钮阴影 / 悬停按钮阴影的不透明度与下移量；
// 模糊半径按按钮的环形余量收缩，见 HoverShadowButton 构造函数注释）。
constexpr qreal kBtnShadowBaseAlpha = 0.10;
constexpr qreal kBtnShadowHoverAlpha = 0.15;
constexpr qreal kBtnShadowDepth = 2.0;

// 描边模式悬停加粗量（目标卡片描边样式：描边宽度 1→1.5，0.2s）。
constexpr qreal kBorderHoverDelta = 0.5;

/// alpha 通道的可分离盒式模糊（连续三次近似高斯）。边缘按 clamp 取样。
void boxBlurAlpha(std::vector<float> &alpha, int w, int h, int radius)
{
    if (radius <= 0 || w <= 0 || h <= 0) {
        return;
    }
    const float norm = 1.0f / float(2 * radius + 1);
    std::vector<float> tmp(alpha.size());

    for (int y = 0; y < h; ++y) {
        const size_t row = size_t(y) * size_t(w);
        float sum = 0.0f;
        for (int x = -radius; x <= radius; ++x) {
            sum += alpha[row + size_t(qBound(0, x, w - 1))];
        }
        for (int x = 0; x < w; ++x) {
            tmp[row + size_t(x)] = sum * norm;
            sum += alpha[row + size_t(qBound(0, x + radius + 1, w - 1))]
                 - alpha[row + size_t(qBound(0, x - radius, w - 1))];
        }
    }
    for (int x = 0; x < w; ++x) {
        float sum = 0.0f;
        for (int y = -radius; y <= radius; ++y) {
            sum += tmp[size_t(qBound(0, y, h - 1)) * size_t(w) + size_t(x)];
        }
        for (int y = 0; y < h; ++y) {
            alpha[size_t(y) * size_t(w) + size_t(x)] = sum * norm;
            sum += tmp[size_t(qBound(0, y + radius + 1, h - 1)) * size_t(w) + size_t(x)]
                 - tmp[size_t(qBound(0, y - radius, h - 1)) * size_t(w) + size_t(x)];
        }
    }
}

/// 生成圆角遮罩阴影：把 body（设备像素坐标）按 depth 下移后做高斯近似模糊，
/// 黑色、不透明度按 maxAlpha 铺满（绘制时再用 set不透明度缩放到实际值）。
QImage renderShadow(const QSize &deviceSize, const QRectF &bodyDevicePx, qreal radiusDevicePx,
                    qreal blurDevicePx, qreal depthDevicePx, qreal maxAlpha)
{
    const int w = qMax(1, deviceSize.width());
    const int h = qMax(1, deviceSize.height());

    QImage mask(w, h, QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    {
        QPainter painter(&mask);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(bodyDevicePx.translated(0.0, depthDevicePx),
                                radiusDevicePx, radiusDevicePx);
    }

    std::vector<float> alpha(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(mask.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            alpha[size_t(y) * size_t(w) + size_t(x)] = float(qAlpha(line[x]));
        }
    }

    const int boxRadius = qMax(1, int(qRound(blurDevicePx / 2.0)));
    boxBlurAlpha(alpha, w, h, boxRadius);
    boxBlurAlpha(alpha, w, h, boxRadius);
    boxBlurAlpha(alpha, w, h, boxRadius);

    QImage shadow(w, h, QImage::Format_ARGB32_Premultiplied);
    shadow.fill(Qt::transparent);
    for (int y = 0; y < h; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(shadow.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int a = qBound(0, int(alpha[size_t(y) * size_t(w) + size_t(x)] * maxAlpha), 255);
            // 黑色在预乘格式下 RGB 恒为 0，只需写 alpha
            line[x] = qRgba(0, 0, 0, a);
        }
    }
    return shadow;
}

// ---- 卡片九宫格阴影 ----

// 九宫格源图几何（逻辑像素）：ring 为卡片绘制余量，patch（角块边长）需完整包含
// 卡片圆角弧（radius）以及模糊在边条方向上的扩散，straight 是可用于拉伸的等值段。
struct CardShadowPatch
{
    QPixmap source;      // 已按 DPR 打标签：整数重载绘制走 1:1 快速路径
    int ring = 6;        // 逻辑像素
    int patch = 18;      // 角块边长（逻辑像素）
    int straight = 0;    // 边条等值段长（逻辑像素）
    int patchDev = 0;    // 角块边长（设备像素）
};

// 共享缓存：全部卡片同 (DPR, 圆角, 余量) 只有一张源图（约 1.7MB @200%），与卡片尺寸解耦。
const CardShadowPatch &cardShadowPatch(qreal dpr, int radius, int ring)
{
    static QHash<qint64, CardShadowPatch> cache;
    const qint64 key = qint64(qRound(dpr * 100)) * 100000 + qint64(radius) * 100 + ring;
    auto it = cache.constFind(key);
    if (it != cache.constEnd()) {
        return *it;
    }

    CardShadowPatch patch;
    patch.ring = ring;
    // 角块 = 圆角弧 + 余量 + 模糊扩散（2σ ≈ 模糊半径）：模糊在拼接点上必须已经衰减完，
    // 否则"角块 ↔ 拉伸边条"的接缝会留下一条可见折线（blur 6 时 radius+ring 恰好够，
    // blur 12 时不够）。30px 仍远小于最矮阴影卡片的一半高度。
    patch.patch = radius + ring + int(kShadowBlur);
    // 等值段越长，绘制时边条平铺的次数越少；源图是一次性的共享成本
    patch.straight = 256;
    const int bodyLogical = 2 * patch.patch + patch.straight;
    const QSize logical(bodyLogical + 2 * patch.ring, bodyLogical + 2 * patch.ring);
    const QImage image =
        renderShadow(logical * dpr,
                     QRectF(patch.ring * dpr, patch.ring * dpr, bodyLogical * dpr,
                            bodyLogical * dpr),
                     radius * dpr, kShadowBlur * dpr, kShadowDepth * dpr, kShadowHoverAlpha);
    patch.source = QPixmap::fromImage(image);
    patch.source.setDevicePixelRatio(dpr);
    patch.patchDev = patch.patch * qRound(dpr);
    return cache.insert(key, patch).value();
}

// ---- 按钮阴影 ----

// 整贴图缓存：同 (形状, 尺寸, 圆角, DPR) 的按钮共享一张（每张 <0.3MB @200%）。
QPixmap buttonShadow(qreal dpr, bool circle, int ring, const QSize &bodyLogical, int radius)
{
    // 组合整数缓存键：dpr 百分比(12bit) | circle(1) | ring(6bit) | w(12bit) | h(12bit) | radius(8bit)
    const qint64 key = (qint64(qRound(dpr * 100)) << 39) | (qint64(circle) << 38)
        | (qint64(ring) << 32) | (qint64(bodyLogical.width()) << 20)
        | (qint64(bodyLogical.height()) << 8) | qint64(radius & 0xFF);
    static QHash<qint64, QPixmap> cache;
    auto it = cache.constFind(key);
    if (it != cache.constEnd()) {
        return *it;
    }

    const QSize total(bodyLogical.width() + 2 * ring, bodyLogical.height() + 2 * ring);
    const qreal bodyRadius = circle ? bodyLogical.width() / 2.0 : qreal(radius);
    QPixmap pm = QPixmap::fromImage(renderShadow(
        total * dpr,
        QRectF(ring * dpr, ring * dpr, bodyLogical.width() * dpr, bodyLogical.height() * dpr),
        bodyRadius * dpr, ring * dpr, kBtnShadowDepth * dpr, kBtnShadowHoverAlpha));
    pm.setDevicePixelRatio(dpr);
    return *cache.insert(key, pm);
}

// 滚动条槽位（逻辑像素）：常驻固定，配合 ScrollBarAlwaysOn 使用——内容不被
// 滚动条出现/加宽挤动。
constexpr int kScrollBarThickness = 10;
// 滑块常态厚度（悬停/拖动加宽到整个槽位）与长度下限。
constexpr int kScrollBarThumbThickness = 6;
constexpr int kScrollBarThumbMinLength = 24;
} // namespace

// ---- HoverTooltip ----

HoverTooltip::HoverTooltip(QWidget *owner)
    : QObject(owner)
    , m_owner(owner)
{
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(kTooltipInitialDelayMs);
    connect(m_timer, &QTimer::timeout, this, [this]() {
        if (!m_text.isEmpty() && m_owner->underMouse()) {
            QToolTip::showText(QCursor::pos(), m_text, m_owner);
        }
    });
}

void HoverTooltip::updateTarget(int index, const QString &text, const QPoint &globalPos)
{
    if (index < 0) {
        m_timer->stop();
        m_text.clear();
        QToolTip::hideText();
        return;
    }
    if (text == m_text) {
        return; // 同一热区内移动：保持已显示/等待中的提示不动
    }
    m_text = text;
    if (QToolTip::isVisible()) {
        QToolTip::showText(globalPos, m_text, m_owner); // 已显示：立即换内容，不重新等待
    } else if (!m_timer->isActive()) {
        m_timer->start();
    }
}

// ---- HoverCardFrame ----

HoverCardFrame::HoverCardFrame(QWidget *parent)
    : QFrame(parent)
{
    m_animation = new QVariantAnimation(this);
    m_animation->setDuration(kCardAnimationMs);
    m_animation->setEasingCurve(QEasingCurve::InOutQuad);
    connect(m_animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        m_progress = value.toReal();
        // 上浮在绘制时施加（见 paintEvent）：不能用 move() 位移控件——那会改变
        // 命中测试区域，光标停在卡片边缘时会陷入"进入→上浮→离开→回落"的死循环，
        // 每帧整卡重绘（实测可造成 ~4ms/帧的持续 CPU 烧灼）。
        // RenderTransform 同样不影响命中测试，此处语义一致。
        update();
    });
}

void HoverCardFrame::setShadowStyle(ThemeColor background, int radius, int margin)
{
    m_background = background;
    m_backgroundLiteral = QColor(); // 角色取色覆盖固定本色
    m_radius = radius;
    m_margin = margin;
    m_shadow = true;
    m_borderWidth = 0.0;
    m_borderColor = ThemeColor::None;
    update();
}

void HoverCardFrame::setShadowBorderStyle(ThemeColor background, ThemeColor borderColor,
                                          qreal borderWidth, int radius, int margin)
{
    m_background = background;
    m_backgroundLiteral = QColor(); // 角色取色覆盖固定本色
    m_radius = radius;
    m_margin = margin;
    m_shadow = true;
    m_borderColor = borderColor;
    m_borderLiteral = QColor();
    m_borderWidth = borderWidth;
    update();
}

void HoverCardFrame::setBorder(ThemeColor color, qreal width)
{
    m_borderColor = color;
    m_borderLiteral = QColor();
    m_borderWidth = width;
    update();
}

void HoverCardFrame::setBodyColor(const QColor &color)
{
    if (m_backgroundLiteral == color) {
        return;
    }
    m_backgroundLiteral = color;
    update();
}

void HoverCardFrame::setBorderStyle(ThemeColor background, ThemeColor borderColor,
                                    qreal borderWidth, int radius)
{
    m_background = background;
    m_radius = radius;
    // 2px 上浮余量：描边本体在绘制时上移 2px，没有余量会被控件矩形裁掉，
    // 悬停时顶边就会"消失"（与背景融合）
    m_margin = 2;
    m_shadow = false;
    m_borderColor = borderColor;
    m_borderLiteral = QColor();
    m_borderWidth = borderWidth;
    update();
}

void HoverCardFrame::setBorderStyle(ThemeColor background, const QColor &borderColor,
                                    qreal borderWidth, int radius)
{
    m_background = background;
    m_radius = radius;
    m_margin = 2;
    m_shadow = false;
    m_borderColor = ThemeColor::None;
    m_borderLiteral = borderColor;
    m_borderWidth = borderWidth;
    update();
}

QRectF HoverCardFrame::bodyRect() const
{
    return QRectF(rect()).adjusted(m_margin, m_margin, -m_margin, -m_margin);
}

QRectF HoverCardFrame::liftedBodyRect() const
{
    return bodyRect().translated(0.0, -kCardLiftDistance * m_progress);
}

void HoverCardFrame::enterEvent(QEnterEvent *event)
{
    QFrame::enterEvent(event);
    animateTo(true);
}

void HoverCardFrame::leaveEvent(QEvent *event)
{
    QFrame::leaveEvent(event);
    animateTo(false);
}

void HoverCardFrame::animateTo(bool hovered)
{
    if (!m_liftOnHover) {
        // 该卡片只借阴影分层，不带卡片交互样式的悬停位移（如设置页白噪音瓦片）
        m_progress = 0.0;
        update();
        return;
    }
    m_animation->stop();
    m_animation->setStartValue(m_progress);
    m_animation->setEndValue(hovered ? 1.0 : 0.0);
    m_animation->start();
}

void HoverCardFrame::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    if (m_shadow) {
        // 共享九宫格阴影：4 角 1:1 + 4 边沿等值段平铺（整型快速路径），与卡片尺寸解耦；
        // 中心被卡片本体覆盖，无需绘制
        const qreal dpr = devicePixelRatioF();
        const CardShadowPatch &patch = cardShadowPatch(dpr, m_radius, m_margin);
        if (width() >= 2 * patch.patch && height() >= 2 * patch.patch) {
            const QPixmap &src = patch.source;
            const int M = patch.patch;           // 角块边长（逻辑）
            const int MD = patch.patchDev;       // 角块边长（设备）
            const int straight = patch.straight; // 边条等值段（逻辑）
            const int sw = src.width();          // 设备像素（DPR 标签不改变 size()）
            const int sh = src.height();
            const int w = width();
            const int h = height();
            const int dprI = qRound(dpr);

            // 贴图按悬停上限（8%）生成，常态用一半不透明度（4%）
            painter.setOpacity(kShadowBaseAlpha / kShadowHoverAlpha
                               + (1.0 - kShadowBaseAlpha / kShadowHoverAlpha) * m_progress);
            // 全部走整型 1:1 快速路径：缩放绘制在栅格引擎下有逐目标像素的混合开销，
            // 实测会让滚动 CPU 翻 10 倍；等值段内容沿拉伸轴恒定，平铺即精确
            painter.drawPixmap(QPoint(0, 0), src, QRect(0, 0, MD, MD));                     // 左上
            painter.drawPixmap(QPoint(w - M, 0), src, QRect(sw - MD, 0, MD, MD));           // 右上
            painter.drawPixmap(QPoint(0, h - M), src, QRect(0, sh - MD, MD, MD));           // 左下
            painter.drawPixmap(QPoint(w - M, h - M), src, QRect(sw - MD, sh - MD, MD, MD)); // 右下
            for (int x = M; x < w - M;) {
                const int seg = qMin(straight, w - M - x);
                painter.drawPixmap(QPoint(x, 0), src, QRect(MD, 0, seg * dprI, MD));           // 上
                painter.drawPixmap(QPoint(x, h - M), src, QRect(MD, sh - MD, seg * dprI, MD)); // 下
                x += seg;
            }
            for (int y = M; y < h - M;) {
                const int seg = qMin(straight, h - M - y);
                painter.drawPixmap(QPoint(0, y), src, QRect(0, MD, MD, seg * dprI));           // 左
                painter.drawPixmap(QPoint(w - M, y), src, QRect(sw - MD, MD, MD, seg * dprI)); // 右
                y += seg;
            }
            painter.setOpacity(1.0);
        }
    }

    // 悬停上浮：本体在绘制时上移 2px（控件矩形与命中测试不变，见构造函数注释）；
    // 阴影贴图保持控件对齐，2px 错位在 4%~8% 不透明度下不可辨
    const QRectF body = bodyRect().translated(0.0, -kCardLiftDistance * m_progress);

    painter.setPen(Qt::NoPen);
    painter.setBrush(m_backgroundLiteral.isValid() ? m_backgroundLiteral
                                                   : Theme::color(m_background));
    painter.drawRoundedRect(body, m_radius, m_radius);

    if (m_borderWidth > 0.0) {
        // 描边颜色不随悬停变化（目标卡片描边样式的动画只改粗细）；整体内缩半个线宽，
        // 线宽变化时外沿位置不变、不侵占相邻间距
        const QColor borderColor = m_borderColor == ThemeColor::None ? m_borderLiteral
                                                                    : Theme::color(m_borderColor);
        if (borderColor.isValid()) {
            const qreal width = m_borderWidth + kBorderHoverDelta * m_progress;
            painter.setPen(QPen(borderColor, width));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(body.adjusted(width / 2, width / 2, -width / 2, -width / 2),
                                    m_radius, m_radius);
        }
    }

    if (m_clipToBody) {
        // 子控件（输入框等）自带不透明矩形，会把四角盖成直角：按圆角路径裁剪。
        // 这里不转调 QFrame::paintEvent：卡片外观全由本函数自绘，基类实现只会
        // 按样式表再画一层背景，可能盖掉刚画的圆角。
        QPainterPath clip;
        clip.addRoundedRect(bodyRect(), m_radius, m_radius);
        painter.setClipPath(clip);
    }
}

// ---- HoverShadowButton ----

HoverShadowButton::HoverShadowButton(Shape shape, int ring, QWidget *parent)
    : QPushButton(parent)
    , m_shape(shape)
    , m_ring(ring)
{
    // 切换按钮样式：字号 12 / 字重 Medium（圆形按钮无文字，无影响）
    m_contentFont = font();
    m_contentFont.setPixelSize(12);
    m_contentFont.setWeight(QFont::Medium);
    // 实色底 + 白字：同 HoverScaleButton，不做全像素提示并关掉亚像素抗锯齿
    m_contentFont.setHintingPreference(QFont::PreferNoHinting);
    m_contentFont.setStyleStrategy(
        QFont::StyleStrategy(m_contentFont.styleStrategy() | QFont::NoSubpixelAntialias));
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void HoverShadowButton::setBodySize(int side)
{
    m_bodySide = side;
    setFixedSize(side + 2 * m_ring, side + 2 * m_ring);
}

void HoverShadowButton::setBodyColors(ThemeColor background, ThemeColor border, ThemeColor text)
{
    m_background = background;
    m_borderRole = border;
    m_border = QColor();
    m_text = text;
    update();
}

void HoverShadowButton::setBodyColors(ThemeColor background, const QColor &border, ThemeColor text)
{
    m_background = background;
    m_borderRole = ThemeColor::None;
    m_border = border;
    m_text = text;
    update();
}

void HoverShadowButton::setCheckedColors(const QColor &background, const QColor &text)
{
    m_checkedBackground = background;
    m_checkedText = text;
    update();
}

QSize HoverShadowButton::sizeHint() const
{
    if (m_shape == Circle) {
        return QSize(m_bodySide + 2 * m_ring, m_bodySide + 2 * m_ring);
    }
    // 切换按钮样式：内边距 20,12
    const QFontMetrics metrics(m_contentFont);
    return QSize(metrics.horizontalAdvance(text()) + 40 + 2 * m_ring,
                 metrics.height() + 24 + 2 * m_ring);
}

QSize HoverShadowButton::minimumSizeHint() const
{
    return sizeHint();
}

void HoverShadowButton::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const bool pressed = isDown();
    const bool hovered = underMouse();

    // 阴影：常态 10%、悬停 15%、按下消失（触发器语义）
    if (!pressed) {
        const QPixmap &shadow = buttonShadow(devicePixelRatioF(), m_shape == Circle, m_ring,
                                             size() - QSize(2 * m_ring, 2 * m_ring), m_radius);
        painter.setOpacity(hovered ? 1.0 : kBtnShadowBaseAlpha / kBtnShadowHoverAlpha);
        painter.drawPixmap(0, 0, shadow);
        painter.setOpacity(1.0);
    }

    // 本体 + 内容整体按当前设计不透明度衰减，按下再围绕中心缩放（变换）
    const qreal dim = pressed ? (m_shape == Circle ? 0.80 : 0.85)
                              : hovered ? (m_shape == Circle ? 0.90 : 0.92) : 1.0;
    painter.setOpacity(dim);
    painter.save();
    if (pressed) {
        const qreal scale = m_shape == Circle ? 0.95 : 0.97;
        painter.translate(rect().center());
        painter.scale(scale, scale);
        painter.translate(-rect().center());
    }

    const QRectF body = QRectF(rect()).adjusted(m_ring, m_ring, -m_ring, -m_ring);
    const bool checked = isChecked() && m_checkedBackground.isValid();
    const QColor borderColor = m_borderRole == ThemeColor::None ? m_border
                                                               : Theme::color(m_borderRole);
    painter.setPen(borderColor.isValid() ? QPen(borderColor, 1) : Qt::NoPen);
    painter.setBrush(checked ? m_checkedBackground : Theme::color(m_background));
    if (m_shape == Circle) {
        painter.drawEllipse(body);
    } else {
        painter.drawRoundedRect(body, m_radius, m_radius);
    }

    if (!icon().isNull()) {
        const QSize iconExtent = iconSize().isValid() ? iconSize() : QSize(16, 16);
        QRect iconRect(QPoint(0, 0), iconExtent);
        iconRect.moveCenter(body.center().toPoint());
        icon().paint(&painter, iconRect);
    }
    if (!text().isEmpty()) {
        painter.setFont(m_contentFont);
        painter.setPen(checked ? m_checkedText : Theme::color(m_text));
        painter.drawText(body, Qt::AlignCenter, text());
    }
    painter.restore();
}

// ---- HoverScaleButton ----

HoverScaleButton::HoverScaleButton(QWidget *parent)
    : QPushButton(parent)
{
    m_animation = new QVariantAnimation(this);
    m_animation->setDuration(100);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_animation, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) { setHoverScale(value.toReal()); });
}

void HoverScaleButton::enterEvent(QEnterEvent *event)
{
    QPushButton::enterEvent(event);
    animateTo(m_target, 100);
}

void HoverScaleButton::leaveEvent(QEvent *event)
{
    QPushButton::leaveEvent(event);
    animateTo(1.0, 100);
}

void HoverScaleButton::animateTo(qreal target, int durationMs)
{
    m_animation->stop();
    m_animation->setDuration(durationMs);
    m_animation->setStartValue(m_scale);
    m_animation->setEndValue(target);
    m_animation->start();
}

void HoverScaleButton::setHoverScale(qreal scale)
{
    if (qFuzzyCompare(m_scale, scale)) {
        return;
    }
    m_scale = scale;
    update();
}

void HoverScaleButton::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QStylePainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    QStyleOptionButton option;
    initStyleOption(&option);
    const QString text = option.text;
    const QIcon icon = option.icon;
    // 背景/边框按控件原尺寸绘制（不缩放）：Qt 只能在自己的矩形内绘制，
    // 整体放大 1.05 会让圆角被矩形裁成直角。缩放变换不裁剪，
    // 这里是仅剩的取舍——保留干净的四角，缩放内容（文字/图标）。
    option.text.clear();
    option.icon = QIcon();
    painter.drawControl(QStyle::CE_PushButton, option);

    // 内容单独绘制：静止时按原尺寸，悬停时按 1.05 围绕中心放大
    painter.save();
    if (!qFuzzyCompare(m_scale, 1.0)) {
        painter.translate(rect().center());
        painter.scale(m_scale, m_scale);
        painter.translate(-rect().center());
    }
    if (!icon.isNull()) {
        const QSize size = iconSize().isValid() ? iconSize() : QSize(16, 16);
        QRect target(QPoint(0, 0), size);
        target.moveCenter(rect().center());
        icon.paint(&painter, target);
    }
    if (!text.isEmpty()) {
        painter.setPen(option.palette.buttonText().color());
        // 按钮文字的光栅化策略按"是否正在缩放"分两档（改这里前先看下面的量化依据）：
        //
        // - 静止态（m_scale == 1）：沿用控件字体（全局 PreferFullHinting 生效），只保留
        //   "关掉亚像素抗锯齿"——实色底上的字体渲染会在笔画两侧留红/蓝彩边，白字压
        //   彩色胶囊时观感就是"发虚、不清晰"。此前静止态额外强制了"无提示"，小字号
        //   中文的笔画因此更细（实测白色按钮文字的覆盖像素比基准少约 14%）。
        // - 悬停放大态（m_scale != 1）：字形落在非整数尺寸上，全提示会让笔画被吸附到
        //   非整数位置而明显发虚，所以缩放期间才切到"无提示"。
        //
        // 样式表里写了 font-size 时 Qt 会重新解析控件字体，所以策略必须在这里、绘制前设。
        QFont textFont = font();
        textFont.setStyleStrategy(
            QFont::StyleStrategy(textFont.styleStrategy() | QFont::NoSubpixelAntialias));
        if (!qFuzzyCompare(m_scale, 1.0)) {
            textFont.setHintingPreference(QFont::PreferNoHinting);
        }
        painter.setFont(textFont);
        painter.drawText(rect(), Qt::AlignCenter, text);
    }
    painter.restore();
}

// ---- LongPressButton ----

void LongPressButton::paintEvent(QPaintEvent *event)
{
    HoverScaleButton::paintEvent(event);
    if (m_pressProgress <= 0.0) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal radius = 7.0; // 模板圆角 7
    painter.setPen(Qt::NoPen);
    // 全按钮白纱（进度覆盖层背景 #10FFFFFF）
    painter.setBrush(QColor(255, 255, 255, 0x10));
    painter.drawRoundedRect(QRectF(rect()), radius, radius);
    // 深色轨道（进度轨道填充 #22000000）
    painter.setBrush(QColor(0, 0, 0, 0x22));
    painter.drawRoundedRect(QRectF(rect()), radius, radius);
    // 白色渐变进度（进度填充：E0FFFFFF→FFFFFF→E0FFFFFF，梯度随填充宽度拉伸）
    const qreal fillWidth = qreal(width()) * m_pressProgress;
    QLinearGradient gradient(0, 0, fillWidth, 0);
    gradient.setColorAt(0.0, QColor(255, 255, 255, 0xE0));
    gradient.setColorAt(0.5, QColor(255, 255, 255, 255));
    gradient.setColorAt(1.0, QColor(255, 255, 255, 0xE0));
    painter.setBrush(gradient);
    painter.drawRoundedRect(QRectF(0, 0, fillWidth, height()), radius, radius);
}

// ---- ThinScrollBar ----

ThinScrollBar::ThinScrollBar(Qt::Orientation orientation, QWidget *parent)
    : QScrollBar(orientation, parent)
{
    // 槽位恒定：滚动条出现与否、悬停与否都不改变所在布局
    if (orientation == Qt::Vertical) {
        setFixedWidth(kScrollBarThickness);
    } else {
        setFixedHeight(kScrollBarThickness);
    }
    // 滑块颜色在绘制时取当前主题色；换主题没有样式表可替换，主动重绘一次
    Theme::onThemeChanged(this, [this]() { update(); });
}

void ThinScrollBar::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    if (maximum() <= 0) {
        return; // 无可滚动内容：槽位透明（对应滚动条隐藏的观感）
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    // 比例滑块：可视量占总量的比例 × 轨道长（与原生滚动条一致），下限 24px
    const int track = orientation() == Qt::Vertical ? height() : width();
    const int total = maximum() + pageStep();
    const qreal ratio = total > 0 ? qMin(1.0, qreal(pageStep()) / total) : 1.0;
    const int thumbLength = qBound(kScrollBarThumbMinLength, int(track * ratio), track);
    const bool emphasized = m_barHover || isSliderDown();
    const int thumbThickness = emphasized ? kScrollBarThickness : kScrollBarThumbThickness;
    const int avail = track - thumbLength;
    const int pos = avail > 0 ? qRound(avail * (qreal(value()) / maximum())) : 0;

    const QRectF thumb = orientation() == Qt::Vertical
                             ? QRectF(width() - thumbThickness, pos, thumbThickness, thumbLength)
                             : QRectF(pos, height() - thumbThickness, thumbLength, thumbThickness);
    painter.setBrush(Theme::color(emphasized ? ThemeColor::ScrollThumbHover
                                             : ThemeColor::ScrollThumb));
    painter.drawRoundedRect(thumb, thumbThickness / 2.0, thumbThickness / 2.0);
}

void ThinScrollBar::enterEvent(QEnterEvent *event)
{
    QScrollBar::enterEvent(event);
    m_barHover = true;
    update();
}

void ThinScrollBar::leaveEvent(QEvent *event)
{
    QScrollBar::leaveEvent(event);
    m_barHover = false;
    update();
}

} // namespace jiwei
