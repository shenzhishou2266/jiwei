// 听写文本规则（票 05）的测试：只做连接与空白，不改字。
#include "dictation/TextRules.h"

#include <QTest>

using namespace jiwei::dictation::text_rules;

class TextRulesTest : public QObject
{
    Q_OBJECT

private slots:
    void cleanCollapsesWhitespace()
    {
        QCOMPARE(cleanSegment(QStringLiteral("  今天\n做了\t事  ")),
                 QStringLiteral("今天 做了 事"));
    }

    void cleanDropsPunctuationOnly()
    {
        QCOMPARE(cleanSegment(QStringLiteral("。。")), QString());
        QCOMPARE(cleanSegment(QStringLiteral(" ， ")), QString());
        QCOMPARE(cleanSegment(QStringLiteral(" ... ")), QString());
        QCOMPARE(cleanSegment(QStringLiteral("嗯，那个")), QStringLiteral("嗯，那个"));
    }

    /// 重复/冲突标点折叠：`。。` 留一个、`，。` 留句号、`。，` 去掉逗号。
    void joinCollapsesPunctuation()
    {
        QCOMPARE(joinSegments(QStringLiteral("今天。"), QStringLiteral("。明天。")),
                 QStringLiteral("今天。明天。"));
        QCOMPARE(joinSegments(QStringLiteral("今天，"), QStringLiteral("。明天。")),
                 QStringLiteral("今天。明天。"));
        QCOMPARE(joinSegments(QStringLiteral("今天，"), QStringLiteral("，明天")),
                 QStringLiteral("今天，明天"));
        QCOMPARE(joinSegments(QStringLiteral("今天"), QStringLiteral("，明天")),
                 QStringLiteral("今天，明天"));
    }

    /// 段间**不插空格**：中文、英文都直接接（模型自己给的空格保留）。
    void joinDoesNotInsertSpaces()
    {
        QCOMPARE(joinSegments(QStringLiteral("今天"), QStringLiteral("做了")),
                 QStringLiteral("今天做了"));
        QCOMPARE(joinSegments(QStringLiteral("hello"), QStringLiteral("world")),
                 QStringLiteral("helloworld"));
    }

    void joinSkipsEmptySegments()
    {
        QCOMPARE(joinSegments(QStringList{QStringLiteral("第一段。"), QString(),
                                          QStringLiteral("第二段。")}),
                 QStringLiteral("第一段。第二段。"));
        QCOMPARE(joinSegments(QStringList{QString(), QStringLiteral("第一段。")}),
                 QStringLiteral("第一段。"));
    }

    /// 拉丁 ↔ 拉丁：补一个空格；已有空白就不重复加。
    void insertionAddsOneSpaceBetweenLatinWords()
    {
        QCOMPARE(insertionFor(QStringLiteral("meeting"), QStringLiteral("notes"), QString()),
                 QStringLiteral(" notes"));
        QCOMPARE(insertionFor(QStringLiteral("meeting "), QStringLiteral("notes"), QString()),
                 QStringLiteral("notes"));
        QCOMPARE(insertionFor(QString(), QStringLiteral("hello"), QStringLiteral("world")),
                 QStringLiteral("hello "));
    }

    /// 汉字 ↔ 拉丁/数字：不补空格（保留用户原话的排法）。
    void insertionKeepsCjkAndLatinTight()
    {
        QCOMPARE(insertionFor(QStringLiteral("今天做了"), QStringLiteral("PPT"), QString()),
                 QStringLiteral("PPT"));
        QCOMPARE(insertionFor(QStringLiteral("我用"), QStringLiteral("Excel"),
                              QStringLiteral("做")),
                 QStringLiteral("Excel"));
    }

    /// 左边界是句末、结果以逗号类开头：那个逗号多余。
    void insertionDropsLeadingCommaAfterSentenceEnd()
    {
        QCOMPARE(insertionFor(QStringLiteral("你好。"), QStringLiteral("，继续"), QString()),
                 QStringLiteral("继续"));
        QCOMPARE(insertionFor(QStringLiteral("你好。"), QStringLiteral("。继续"), QString()),
                 QStringLiteral("继续"));
    }

    /// 不改字：口头语、繁体、数字都原样留着。
    void insertionNeverRewritesWords()
    {
        QCOMPARE(insertionFor(QString(), QStringLiteral("嗯，那个……"), QString()),
                 QStringLiteral("嗯，那个……"));
        QCOMPARE(insertionFor(QString(), QStringLiteral("繁體 3 個"), QString()),
                 QStringLiteral("繁體 3 個"));
    }
};

QTEST_MAIN(TextRulesTest)
#include "TextRulesTest.moc"
