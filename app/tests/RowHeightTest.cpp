// `windows/RowHeight.h` 的测试：把"这一行多高"钉在**实测的真值**上。
//
// 这一层守的是**静默的**错误：算错一个像素，画面上只是"这一条比印象里高一点"，
// 没有任何东西会报错——而将来虚拟化要靠它摆放窗口外的行与滚动范围，错了就是滚动位置
// 偏掉（用户滚到一半发现内容对不上）。所以这里不拿"自己算一遍再比"当判据，
// 而是拿 `--card-attachments-probe` 几何清单里**真量出来的三个数**：
//
// | 这一条 | 卡片高 |
// | --- | --- |
// | 只有一条正文（1 行） | 93 |
// | 挂 2 张图（1 行缩略图） | 221 |
// | 挂 12 张图（收起：3 行缩略图 + 3 行文件 + 「展开更多」） | 630 |
// | 同一条**展开**（6 行缩略图 + 12 行文件） | 1410 |
//
// 夹具（`build/tools/test-card-attachments.py`）：图片 400x300、卡片缩略图框 180x120 →
// 本体 160x120、项 168x128 → 排面宽 409 时**一行 2 张**（第 3 张要 504 放不下）。
#include "windows/RowHeight.h"

#include <QtTest>

using namespace jiwei;

namespace
{

/// 夹具里那种图：本体 160x120（400x300 按 180x120 的框缩）；项尺寸 = 本体 + 边距 8。
QSize fixtureBody() { return QSize(160, 120); }

/// 正文 1 行（14px 字体实测行距 18）。
constexpr int kOneLineText = 18;

} // namespace

class RowHeightTest : public QObject
{
    Q_OBJECT

private slots:
    /// 流式布局的复刻：**一行放几张**与折行后的总高都要与真值相同。
    void stripHeightMatchesTheFlowLayout()
    {
        const QSize body(160, 120); // 项 168x128
        // 排面 409（卡片内容列实测）：一行 2 张（168 + 168 ≤ 408，第 3 张 504 > 408）
        QCOMPARE(row_height::thumbnailStripHeight(409, {body}), 128);
        QCOMPARE(row_height::thumbnailStripHeight(409, {body, body}), 128);
        QCOMPARE(row_height::thumbnailStripHeight(409, {body, body, body}), 256);
        // 收起时看得见的 6 张 → 3 行（真值 384）
        QCOMPARE(row_height::thumbnailStripHeight(409, {body, body, body, body, body, body}), 384);
        // 展开时 12 张 → 6 行（真值 768）
        QList<QSize> twelve;
        for (int i = 0; i < 12; ++i) {
            twelve.append(body);
        }
        QCOMPARE(row_height::thumbnailStripHeight(409, twelve), 768);
        // 一项都没有 → 0（调用方据此不摆这一块）
        QCOMPARE(row_height::thumbnailStripHeight(409, {}), 0);
        // 排面变窄 → 一行一张；变宽 → 一行三张（168*3 = 504 ≤ 宽-1）
        QCOMPARE(row_height::thumbnailStripHeight(160, {body, body}), 256);
        QCOMPARE(row_height::thumbnailStripHeight(600, {body, body, body}), 128);
    }

    /// 便宜的正文估高：**不排版**，但必须**偏高**（低估会让滚动范围短于内容）。
    ///
    /// 判据不是"与精确值相等"——它就是故意不相等；判据是 `approximate >= exact`，且高出的量
    /// 有上限（否则窗口外的行会把滚动条撑得太长）。三档：短中文、长中文、ASCII 混排。
    void approximateTextHeightIsConservativeButBounded()
    {
        QFont font;
        font.setPixelSize(14);
        const int lineSpacing = QFontMetrics(font).lineSpacing();
        const QString shortChinese = QStringLiteral("第 1 条记录：跑通了");
        const QString longChinese =
            QStringLiteral("这是一段比较长的正文，用来让换行行数不一样。").repeated(4);
        const QString ascii =
            QStringLiteral("The quick brown fox jumps over the lazy dog. ").repeated(4);
        const QString mixed = QStringLiteral("第一条：first line\n第二条：second line\n")
                              + longChinese;
        const QStringList texts = {shortChinese, longChinese, ascii, mixed};

        for (const QString &text : texts) {
            for (int maxLines : {4, 0}) {
                const int exact = row_height::textHeight(text, 409, maxLines, font);
                const int approx = row_height::approximateTextHeight(text, 409, maxLines, font);
                QVERIFY2(approx >= exact, qPrintable(QStringLiteral("低估了：exact=%1 approx=%2")
                                                         .arg(exact)
                                                         .arg(approx)));
                QVERIFY2(approx <= exact + 3 * lineSpacing,
                         qPrintable(QStringLiteral("高得太多：exact=%1 approx=%2")
                                        .arg(exact)
                                        .arg(approx)));
            }
        }

        // 短到一行放得下的中文：估计与精确一致（没有多余的空白行）
        QCOMPARE(row_height::approximateTextHeight(shortChinese, 409, 4, font),
                 row_height::textHeight(shortChinese, 409, 4, font));
        // 空正文仍是 0（调用方据此不摆正文那一块）
        QCOMPARE(row_height::approximateTextHeight(QString(), 409, 4, font), 0);
        // 显式换行：至少两行（不能把两段压成一行）
        QVERIFY(row_height::approximateTextHeight(QStringLiteral("a\nb"), 409, 4, font)
                >= 2 * lineSpacing);
    }

    /// 三个**实测**的行高（收起态）与一个展开态：口径一分不差。
    void rowHeightsMatchTheMeasuredValues()
    {
        // 只有一条正文：44（上下内边距与阴影余量）+ 15（时间戳）+ 8 + 18（正文 1 行）+ 8 = 93
        row_height::VisibleParts textOnly;
        textOnly.textHeight = kOneLineText;
        QCOMPARE(row_height::rowHeight(textOnly), 93);

        // 挂 2 张图：93 + 一排缩略图 128 = 221
        row_height::VisibleParts twoImages;
        twoImages.textHeight = kOneLineText;
        twoImages.thumbnailBodies = {fixtureBody(), fixtureBody()};
        twoImages.stripWidth = 409;
        QCOMPARE(row_height::rowHeight(twoImages), 221);

        // 挂 12 张图、收起：93 + 3 行缩略图 384 + 3 行文件 132 + 「展开更多」21 = 630
        row_height::VisibleParts collapsed;
        collapsed.textHeight = kOneLineText;
        for (int i = 0; i < 6; ++i) { // 看得见的只有 6 张（collapsedThumbnailLimit）
            collapsed.thumbnailBodies.append(fixtureBody());
        }
        collapsed.stripWidth = 409;
        collapsed.attachmentRows = 3;
        collapsed.hasMoreLink = true;
        QCOMPARE(row_height::rowHeight(collapsed), 630);

        // 同一条**展开**：6 行缩略图 768 + 12 行文件 528 + 「收起」21 → 93 + 1317 = 1410
        row_height::VisibleParts expanded;
        expanded.textHeight = kOneLineText;
        for (int i = 0; i < 12; ++i) {
            expanded.thumbnailBodies.append(fixtureBody());
        }
        expanded.stripWidth = 409;
        expanded.attachmentRows = 12;
        expanded.hasMoreLink = true;
        QCOMPARE(row_height::rowHeight(expanded), 1410);
    }

    /// 没有正文也没有附件时，卡片只剩时间戳那一行（44 + 15 + 那一条**无条件**的 8 间距 = 67）
    /// ——这是它的下界，虚拟化拿它当"最矮的一行"。
    ///
    /// 那 8 是**无条件**的：`buildCardBody` 里 `cardLayout->addSpacing(8)` 紧跟在时间戳之后，
    /// 与有没有正文无关（正文那一支自己再补一个 8）。少了它这一档就会与真值差 8。
    void emptyRowIsJustTheTimestamp()
    {
        QCOMPARE(row_height::rowHeight(row_height::VisibleParts{}), 67);
    }

    /// 一个**排面的边界**：项宽度正好等于排面宽减一（`x + w > 宽度 - 1` 的那一条判据、
    /// 不是 `>=`）——差一个像素就会在这里表现成"一行放 2 张还是 1 张"。109 = 宽 168+1+... 不，
    /// 取"宽 168 时第一项放得下、第二项放不下"这一档：168 ≤ 167? 否 → 换行。
    void stripWrapsAtTheExactBoundary()
    {
        const QSize body(160, 120); // 项宽 168
        // 宽 168：第一项 nextX = 168 > 168-1 → 但 lineHeight 还是 0，所以不换行、直接摆
        QCOMPARE(row_height::thumbnailStripHeight(168, {body}), 128);
        // 宽 168 放两项：第二项换行
        QCOMPARE(row_height::thumbnailStripHeight(168, {body, body}), 256);
        // 宽 169：还是放不下第二项（168 + 168 = 336 > 168）
        QCOMPARE(row_height::thumbnailStripHeight(169, {body, body}), 256);
        // 宽 336：两项正好并排（336 > 335 → 第二项换行！）—— 差一的边界就在这儿
        QCOMPARE(row_height::thumbnailStripHeight(337, {body, body}), 128);
    }
};

QTEST_MAIN(RowHeightTest)
#include "RowHeightTest.moc"
