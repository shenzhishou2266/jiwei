#include "windows/RowHeight.h"

#include "controls/CardText.h" // fit / naturalLines / toggleHeight（正文那一块的口径只有一份）

#include <QFontMetrics>
#include <QStringList>

namespace jiwei
{
namespace row_height
{

int textHeight(const QString &text, int width, int maxLines, const QFont &font)
{
    if (text.isEmpty()) {
        return 0;
    }
    const int wrapWidth = qMax(1, width);
    const card_text::Fitted fitted = card_text::fit(text, wrapWidth, maxLines, font);
    int height = 0;
    if (!fitted.shown.isEmpty()) {
        height = card_text::naturalLines(fitted.shown, wrapWidth, font)
                 * QFontMetrics(font).lineSpacing();
    }
    if (fitted.truncated) {
        height += card_text::toggleHeight(font);
    }
    return height;
}

int approximateTextHeight(const QString &text, int width, int maxLines, const QFont &font)
{
    if (text.isEmpty()) {
        return 0;
    }
    const QFontMetrics metrics(font);
    // 12.5% 的余量：按词换行会让实际行数比"总宽 / 行宽"多一两行，宁可把行高估高。
    const int usable = qMax(1, width - qMax(1, width / 8));
    const int latin = qMax(1, metrics.averageCharWidth());
    const int cjk = qMax(latin, metrics.horizontalAdvance(QStringLiteral("中")));
    const int space = qMax(1, metrics.horizontalAdvance(QChar(QLatin1Char(' '))));

    // 按显式换行切段；每个空段也占一行（与 `QTextLayout` 对结尾换行的处理同向，且只会偏高）。
    const QStringList paragraphs = text.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    int lines = 0;
    for (const QString &paragraph : paragraphs) {
        int advance = 0;
        for (const QChar ch : paragraph) {
            if (ch == QLatin1Char('\t')) {
                advance += 4 * space;
            } else if (ch.unicode() < 128) {
                advance += latin;
            } else {
                advance += cjk;
            }
        }
        lines += qMax(1, (advance + usable - 1) / usable);
    }

    bool truncated = false;
    if (maxLines > 0 && lines > maxLines) {
        lines = maxLines;
        truncated = true;
    }
    int height = lines * metrics.lineSpacing();
    if (truncated) {
        height += card_text::toggleHeight(font);
    }
    return height;
}

int thumbnailStripHeight(int stripWidth, const QList<QSize> &bodies, int itemMargin)
{
    if (bodies.isEmpty() || stripWidth <= 0) {
        return 0;
    }
    // 与 `FlowLayout::doLayout` 逐字相同的一段：项之间无间距（间距由每项自己的
    // `itemMargin` 让出），折行判据是 `x + w > 右缘`，而 `rect.right()` = 宽度 - 1。
    const int right = stripWidth - 1;
    int x = 0;
    int y = 0;
    int lineHeight = 0;
    for (const QSize &body : bodies) {
        const int width = body.width() + itemMargin;
        const int height = body.height() + itemMargin;
        if (x + width > right && lineHeight > 0) {
            y += lineHeight;
            x = 0;
            lineHeight = 0;
        }
        x += width;
        lineHeight = qMax(lineHeight, height);
    }
    return y + lineHeight;
}

int rowHeight(const VisibleParts &parts, const CardMetrics &metrics)
{
    // 卡片里的加法就是 `buildCardBody` 那几行：时间戳 → 8 → [正文 → 8] → 附件区，
    // 外面再套卡片自己的内边距 + 阴影余量（上下各一份）。
    int height = 2 * metrics.cardInset + metrics.timestampHeight + metrics.gap;
    if (parts.textHeight > 0) {
        height += parts.textHeight + metrics.gap;
    }
    height += thumbnailStripHeight(parts.stripWidth, parts.thumbnailBodies);
    height += parts.attachmentRows * metrics.attachmentRowHeight;
    if (parts.hasMoreLink) {
        height += metrics.linkRowHeight;
    }
    return height;
}

} // namespace row_height
} // namespace jiwei
