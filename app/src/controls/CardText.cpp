#include "controls/CardText.h"

#include "theme/Theme.h"

#include <QEvent>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QTextLayout>
#include <QTextOption>

namespace jiwei
{

namespace
{

/// `CardText` 的排版缓存探针（见头文件 `CacheCounters`）。只增不减，探针进程读完就退。
struct CacheTally
{
    int fitBuilds = 0;
    int paintLayoutBuilds = 0;
    int cacheHits = 0;
};

CacheTally &cacheTally()
{
    static CacheTally tally;
    return tally;
}

} // namespace

namespace card_text
{

namespace
{

/// 与控件画出来的是**同一条**排版：任意位置可断（中文逐字、超长英文词也会断）。
QTextOption wrapOption()
{
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    return option;
}

/// 把 `text` 按 `width` 排一遍（行位置也摆好——`QTextLayout::draw` 用的是行自己的位置，
/// 不摆的话所有行会**叠在同一行上**，实测就是一团黑）。行数用 `layout.lineCount()` 读。
void layOut(QTextLayout &layout, const QString &text, int width)
{
    layout.setText(text);
    layout.setTextOption(wrapOption());
    layout.beginLayout();
    forever {
        QTextLine line = layout.createLine();
        if (!line.isValid()) {
            break;
        }
        line.setLineWidth(qMax(1, width));
    }
    layout.endLayout();
    qreal y = 0;
    for (int i = 0; i < layout.lineCount(); ++i) {
        QTextLine line = layout.lineAt(i);
        line.setPosition(QPointF(0, y));
        y += line.height();
    }
}

} // namespace

/// `fit()` 的带布局版本：不截断时把整段那份布局直接交给 draw 用；
/// 截断时整段布局只用来算行数与截断位置，另建一份**短文本**布局给 draw。
struct LaidOutFit
{
    Fitted fitted;
    std::unique_ptr<QTextLayout> layout;
};

std::unique_ptr<QTextLayout> laidOut(const QString &text, int width, const QFont &font)
{
    auto layout = std::make_unique<QTextLayout>(text, font);
    layOut(*layout, text, width);
    return layout;
}

LaidOutFit fitLaidOut(const QString &text, int width, int maxLines, const QFont &font,
                      bool buildDrawLayout)
{
    LaidOutFit result;
    result.fitted.shown = text;
    if (text.isEmpty()) {
        return result;
    }
    std::unique_ptr<QTextLayout> full = laidOut(text, width, font);
    const int lines = full->lineCount();
    result.fitted.lineCount = lines;
    result.fitted.shownLines = lines;
    if (maxLines <= 0 || lines <= maxLines) {
        result.layout = std::move(full); // 不截断：同一份布局既量又画
        return result;
    }

    // 前 `maxLines - 1` 行整行保留，最后一行截到"再塞一个 … 也放得下"为止
    const QTextLine lastKept = full->lineAt(maxLines - 1);
    const int cutStart = lastKept.textStart();
    const QString head = text.left(cutStart);
    const QString tail = text.mid(cutStart, lastKept.textLength());
    const QFontMetrics metrics(font);
    QString cut = tail;
    while (!cut.isEmpty() && metrics.horizontalAdvance(cut + QStringLiteral("…")) > qMax(1, width)) {
        cut.chop(1);
    }
    result.fitted.shown = head + cut + QStringLiteral("…");
    result.fitted.truncated = true;
    // 保留的是前 `maxLines - 1` 行，最后一行截到“再加 … 也放得下”，所以正好 maxLines 行。
    result.fitted.shownLines = maxLines;
    if (buildDrawLayout) {
        result.layout = laidOut(result.fitted.shown, width, font);
    }
    return result;
}

int naturalLines(const QString &text, int width, const QFont &font)
{
    if (text.isEmpty()) {
        return 0;
    }
    const std::unique_ptr<QTextLayout> layout = laidOut(text, width, font);
    return layout->lineCount();
}

Fitted fit(const QString &text, int width, int maxLines, const QFont &font)
{
    return fitLaidOut(text, width, maxLines, font, false).fitted;
}

int toggleHeight(const QFont &font)
{
    return QFontMetrics(font).lineSpacing() + 6;
}

void paintLinkRow(QPainter &painter, const QRect &rect, const QString &label, bool hovered)
{
    QFont linkFont = painter.font();
    linkFont.setPixelSize(12);
    painter.setFont(linkFont);
    painter.setPen(Theme::color(hovered ? ThemeColor::AccentColorHover : ThemeColor::AccentColor));
    painter.drawText(rect, Qt::AlignLeft | Qt::AlignVCenter, label);
}

} // namespace card_text

CardText::CardText(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("jiweiCardText"));
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::MinimumExpanding);
    setMinimumWidth(1);
    setCursor(Qt::ArrowCursor);
    setMouseTracking(true); // 开关那一行要悬停变色
    Theme::setTransparentBackground(this);
}

void CardText::setText(const QString &text)
{
    m_text = text;
    invalidateLayout();
    refit();
    updateGeometry();
    update();
}

void CardText::setMaxLines(int lines)
{
    m_maxLines = lines;
    invalidateLayout();
    refit();
    updateGeometry();
    update();
}

void CardText::setExpanded(bool expanded)
{
    m_expanded = expanded;
    invalidateLayout();
    refit();
    updateGeometry();
    update();
}

QFont CardText::textFont() const
{
    QFont textFont = QWidget::font(); // 不能写 `font()`：下面那个局部变量会遮蔽掉它
    textFont.setPixelSize(14);
    return textFont;
}

bool CardText::LayoutCache::matches(const QString &textValue, int widthValue, int maxLinesValue,
                                    bool expandedValue, const QFont &fontValue, qreal dprValue) const
{
    return valid && text == textValue && width == widthValue && maxLines == maxLinesValue
           && expanded == expandedValue && font == fontValue
           && devicePixelRatio == dprValue;
}

void CardText::invalidateLayout() const
{
    m_layoutCache.valid = false;
    m_layoutCache.layout.reset();
}

void CardText::ensureLayout(int width) const
{
    const int requestedWidth = qMax(1, width);
    const QFont font = textFont();
    const int cap = m_expanded ? 0 : m_maxLines;
    const qreal dpr = devicePixelRatioF();
    if (m_layoutCache.matches(m_text, requestedWidth, cap, m_expanded, font, dpr)) {
        ++cacheTally().cacheHits;
        return;
    }

    LayoutCache &cache = m_layoutCache;
    cache.valid = false;
    cache.layout.reset();
    cache.text = m_text;
    cache.width = requestedWidth;
    cache.maxLines = cap;
    cache.expanded = m_expanded;
    cache.font = font;
    cache.devicePixelRatio = dpr;

    if (m_text.isEmpty()) {
        cache.shown.clear();
        cache.truncated = false;
        cache.lineCount = 0;
        cache.shownLines = 0;
    } else {
        ++cacheTally().fitBuilds;
        card_text::LaidOutFit built = card_text::fitLaidOut(m_text, requestedWidth, cap, font, true);
        cache.shown = built.fitted.shown;
        cache.truncated = built.fitted.truncated;
        cache.lineCount = built.fitted.lineCount;
        cache.shownLines = built.fitted.shownLines;
        if (built.fitted.truncated) {
            ++cacheTally().paintLayoutBuilds; // 短文本那份才是 draw 用的
        }
        cache.layout = std::move(built.layout);
    }
    cache.valid = true;

    // 探针与 `hasToggle()` 读的是这三份（与缓存同一拍更新）
    m_shown = cache.shown;
    m_truncated = cache.truncated;
    m_shownLines = cache.shownLines;
}

void CardText::refit() const
{
    ensureLayout(qMax(1, this->width()));
}

int CardText::naturalLines() const
{
    refit();
    return m_layoutCache.lineCount;
}

int CardText::shownLines() const
{
    refit();
    return m_shownLines;
}

CardText::CacheCounters CardText::debugCacheCounters()
{
    return CacheCounters{cacheTally().fitBuilds, cacheTally().paintLayoutBuilds,
                         cacheTally().cacheHits};
}

void CardText::debugResetCacheCounters()
{
    cacheTally() = CacheTally{};
}

bool CardText::hasToggle() const
{
    return !m_text.isEmpty() && (m_expanded || isTruncated());
}

int CardText::heightForWidth(int width) const
{
    ensureLayout(width);
    const QFont font = textFont();
    int height = 0;
    if (!m_layoutCache.shown.isEmpty()) {
        height = m_layoutCache.shownLines * QFontMetrics(font).lineSpacing();
    }
    if (!m_text.isEmpty() && (m_expanded || m_layoutCache.truncated)) {
        height += card_text::toggleHeight(font);
    }
    return height;
}

QSize CardText::sizeHint() const
{
    // 宽度不诉求（见文件头：报宽会把整列撑开），高度按**当前宽度**算
    return QSize(0, heightForWidth(qMax(1, width())));
}

QSize CardText::minimumSizeHint() const
{
    return QSize(0, heightForWidth(qMax(1, width())));
}

QRect CardText::toggleRect() const
{
    if (!hasToggle()) {
        return QRect();
    }
    const QFont font = textFont();
    const int textHeight = m_shownLines * QFontMetrics(font).lineSpacing();
    return QRect(0, textHeight, width(), card_text::toggleHeight(font));
}

void CardText::resizeEvent(QResizeEvent *event)
{
    // 宽度变了换行就变了：只丢掉旧布局（下一次 heightForWidth / paint 按新宽度重建一次）。
    if (m_layoutCache.valid && m_layoutCache.width != qMax(1, event->size().width())) {
        invalidateLayout();
    }
    QWidget::resizeEvent(event);
}

void CardText::changeEvent(QEvent *event)
{
    switch (event->type()) {
    case QEvent::FontChange:
    case QEvent::ApplicationFontChange:
    case QEvent::StyleChange: // 样式表里的字体也会走这里
    case QEvent::DevicePixelRatioChange:
    case QEvent::ScreenChangeInternal:
        invalidateLayout();
        updateGeometry();
        update();
        break;
    default:
        break;
    }
    QWidget::changeEvent(event);
}

void CardText::paintEvent(QPaintEvent *)
{
    refit();
    const QFont font = textFont();

    QPainter painter(this);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setPen(Theme::color(ThemeColor::TextPrimary));
    painter.setFont(font);
    if (!m_layoutCache.shown.isEmpty() && m_layoutCache.layout != nullptr) {
        m_layoutCache.layout->draw(&painter, QPointF(0, 0));
    }

    const QRect toggle = toggleRect();
    if (toggle.isValid()) {
        const QString label = m_expanded ? QStringLiteral("收起 ▴") : QStringLiteral("展开全文 ▾");
        card_text::paintLinkRow(painter, toggle, label, m_toggleHovered);
    }
}

void CardText::mousePressEvent(QMouseEvent *event)
{
    if (hasToggle() && toggleRect().contains(event->position().toPoint())) {
        emit toggleRequested();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void CardText::mouseMoveEvent(QMouseEvent *event)
{
    const bool hovered = hasToggle() && toggleRect().contains(event->position().toPoint());
    if (hovered != m_toggleHovered) {
        m_toggleHovered = hovered;
        setCursor(hovered ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void CardText::leaveEvent(QEvent *event)
{
    if (m_toggleHovered) {
        m_toggleHovered = false;
        setCursor(Qt::ArrowCursor);
        update();
    }
    QWidget::leaveEvent(event);
}

} // namespace jiwei
