#include "dictation/TextRules.h"

#include <QChar>

namespace jiwei
{
namespace dictation
{
namespace text_rules
{

namespace
{

bool isCjk(QChar ch)
{
    const ushort code = ch.unicode();
    return (code >= 0x3400 && code <= 0x4DBF)   // 扩展 A
           || (code >= 0x4E00 && code <= 0x9FFF) // 基本区
           || (code >= 0xF900 && code <= 0xFAFF) // 兼容
           || (code >= 0x3040 && code <= 0x30FF) // 日文假名：按 CJK 处理空格
           || (code >= 0xAC00 && code <= 0xD7AF); // 韩文
}

bool isLatinOrDigit(QChar ch)
{
    return ch.isLetterOrNumber() && !isCjk(ch);
}

bool isSentenceEnd(QChar ch)
{
    // 中文标点必须用码位：QLatin1Char 装不下 U+3002。
    return ch == QChar(0x3002) // 。
           || ch == QChar(0xFF01) // ！
           || ch == QChar(0xFF1F) // ？
           || ch == QLatin1Char('!') || ch == QLatin1Char('?');
}

bool isCommaLike(QChar ch)
{
    return ch == QChar(0xFF0C) // ，
           || ch == QChar(0x3001) // 、
           || ch == QChar(0xFF1B) // ；
           || ch == QChar(0xFF1A) // ：
           || ch == QLatin1Char(',') || ch == QLatin1Char(';') || ch == QLatin1Char(':');
}

bool isJoinablePunct(QChar ch)
{
    return isSentenceEnd(ch) || isCommaLike(ch);
}

void dropLeadingCommas(QString &text)
{
    while (!text.isEmpty() && isCommaLike(text.front())) {
        text.remove(0, 1);
    }
}

void dropTrailingCommas(QString &text)
{
    while (!text.isEmpty() && isCommaLike(text.back())) {
        text.chop(1);
    }
}

} // namespace

QString cleanSegment(const QString &raw)
{
    // simplified()：把所有空白段折成一个空格，并去掉首尾空白。
    const QString text = raw.simplified();
    if (text.isEmpty()) {
        return QString();
    }
    for (QChar ch : text) {
        if (ch.isLetterOrNumber()) {
            return text;
        }
    }
    return QString(); // 纯标点/符号
}

QString joinSegments(const QString &left, const QString &right)
{
    QString head = left;
    QString tail = cleanSegment(right);
    if (head.isEmpty()) {
        return tail;
    }
    if (tail.isEmpty()) {
        return head;
    }

    if (isSentenceEnd(head.back())) {
        // 前段已经句末：后段开头的逗号类与重复句末都去掉。
        dropLeadingCommas(tail);
        if (!tail.isEmpty() && isSentenceEnd(tail.front())) {
            tail.remove(0, 1);
        }
    } else if (isCommaLike(head.back())) {
        if (isSentenceEnd(tail.front())) {
            // `，。` → `。`：把前段末尾的逗号收掉。
            dropTrailingCommas(head);
        } else if (isJoinablePunct(tail.front())) {
            // `，，` → 一个。
            dropLeadingCommas(tail);
        }
    }

    if (tail.isEmpty()) {
        return head;
    }
    return head + tail;
}

QString joinSegments(const QStringList &segments)
{
    QString result;
    for (const QString &segment : segments) {
        result = joinSegments(result, segment);
    }
    return result;
}

QString insertionFor(const QString &left, const QString &dictation, const QString &right)
{
    QString text = cleanSegment(dictation);
    if (text.isEmpty()) {
        return QString();
    }

    // 左边界是句末、结果以逗号类开头：那个逗号是多余的。
    if (!left.isEmpty() && isSentenceEnd(left.back())) {
        dropLeadingCommas(text);
        if (!text.isEmpty() && isSentenceEnd(text.front())) {
            text.remove(0, 1);
        }
    }
    if (text.isEmpty()) {
        return QString();
    }

    QString prefix;
    if (!left.isEmpty()) {
        const QChar before = left.back();
        const QChar first = text.front();
        if (!before.isSpace() && !first.isSpace() && isLatinOrDigit(before) && isLatinOrDigit(first)) {
            prefix = QStringLiteral(" ");
        }
    }

    QString suffix;
    if (!right.isEmpty()) {
        const QChar last = text.back();
        const QChar after = right.front();
        if (!last.isSpace() && !after.isSpace() && isLatinOrDigit(last) && isLatinOrDigit(after)) {
            suffix = QStringLiteral(" ");
        }
    }

    return prefix + text + suffix;
}

} // namespace text_rules
} // namespace dictation
} // namespace jiwei
