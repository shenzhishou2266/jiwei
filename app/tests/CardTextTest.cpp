// 卡片正文那一层：**换行口径**与**"最多几行 + 省略号"**的纯函数（`controls/CardText.h` 的判定）。
//
// 为什么单测它：这两条错了都不会报错——换行方式错了表现成"超长英文词跑出卡片"（用户报过），
// 截断算错了表现成"该有省略号的地方没有"或"截掉了一个字"。而它们又只有一份实现（控件画的就是
// 这里算的），所以把判定钉住就等于把屏幕上的样子钉住了。
#include "controls/CardText.h"

#include <QFont>
#include <QtTest>

using namespace jiwei;

namespace
{

const QFont kFont = []() {
    QFont font;
    font.setPixelSize(14);
    return font;
}();

} // namespace

class CardTextTest : public QObject
{
    Q_OBJECT

private slots:
    // 短文本：一行、不截断、没有省略号
    void shortTextFitsInOneLine()
    {
        const card_text::Fitted fitted =
            card_text::fit(QStringLiteral("短"), 400, 4, kFont);
        QCOMPARE(fitted.shown, QStringLiteral("短"));
        QVERIFY(!fitted.truncated);
        QCOMPARE(fitted.lineCount, 1);
        QCOMPARE(fitted.shownLines, 1);
        QCOMPARE(card_text::naturalLines(QStringLiteral("短"), 400, kFont), 1);
    }

    // 空文本：没有行，也没有 shown。
    void emptyTextHasNoLines()
    {
        const card_text::Fitted fitted = card_text::fit(QString(), 400, 4, kFont);
        QVERIFY(fitted.shown.isEmpty());
        QVERIFY(!fitted.truncated);
        QCOMPARE(fitted.lineCount, 0);
        QCOMPARE(fitted.shownLines, 0);
    }

    // **超长英文词也会断**（`QLabel` 的 WordWrap 不会——那正是用户报的那条）
    void aSingleLongWordStillWraps()
    {
        const QString word(200, QLatin1Char('a'));
        QVERIFY(card_text::naturalLines(word, 120, kFont) > 1);
    }

    // 中文按字断：200 个字在 120px 宽下要好几行
    void cjkBreaksEverywhere()
    {
        const QString text = QStringLiteral("这是一条特别长的记录内容").repeated(8);
        QVERIFY(card_text::naturalLines(text, 200, kFont) >= 4);
    }

    // 超过上限：只留前 N 行、最后一行以省略号收尾，而且**放得下**（不溢出）
    void overTheLimitEndsWithAnEllipsis()
    {
        const QString text = QStringLiteral("这是一条特别长的记录内容").repeated(20);
        const card_text::Fitted fitted = card_text::fit(text, 200, 3, kFont);
        QVERIFY(fitted.truncated);
        QVERIFY(fitted.shown.endsWith(QStringLiteral("…")));
        QCOMPARE(card_text::naturalLines(fitted.shown, 200, kFont), 3);
        // 行数从同一次排版带出，不再为 shown 重排：整段行数照报，shown 正好占上限。
        QCOMPARE(fitted.lineCount, card_text::naturalLines(text, 200, kFont));
        QCOMPARE(fitted.shownLines, 3);
        QVERIFY(fitted.shown.length() < text.length());
    }

    // `maxLines <= 0` = 展开态：整段都在，不截断
    void zeroLimitMeansNoTruncation()
    {
        const QString text = QStringLiteral("这是一条特别长的记录内容").repeated(20);
        const card_text::Fitted fitted = card_text::fit(text, 200, 0, kFont);
        QCOMPARE(fitted.shown, text);
        QVERIFY(!fitted.truncated);
        QCOMPARE(fitted.lineCount, card_text::naturalLines(text, 200, kFont));
        QCOMPARE(fitted.shownLines, fitted.lineCount);
    }

    // 正好等于上限：不截断（不能平白多一个省略号）
    void exactlyAtTheLimitIsNotTruncated()
    {
        const QString text = QStringLiteral("这是一条特别长的记录内容").repeated(20);
        const int lines = card_text::naturalLines(text, 200, kFont);
        const card_text::Fitted fitted = card_text::fit(text, 200, lines, kFont);
        QVERIFY(!fitted.truncated);
        QCOMPARE(fitted.shown, text);
    }

    // 宽度越小行数越多（截断判定与宽度真的挂钩）
    void narrowerWidthNeedsMoreLines()
    {
        const QString text = QStringLiteral("这是一条特别长的记录内容").repeated(4);
        QVERIFY(card_text::naturalLines(text, 120, kFont)
                > card_text::naturalLines(text, 400, kFont));
    }
};

QTEST_MAIN(CardTextTest)
#include "CardTextTest.moc"
