// 目标卡片换主题后的字色（2026-11）。
//
// 用户报的两个现象：
//   1. 切主题后卡片标题不跟着变（甚至看不见）；
//   2. 暗色下白字压在彩色底上。
//
// 根因是两套"跟不跟主题"的规则混在一张卡上：
//   - 完成/失败/搁置卡的**底色**是固定色（浅绿/浅粉/浅黄），标题固定黑、时长/展开钮
//     现在也固定灰——这三张卡整块不跟主题；
//   - 进行中卡的底色是主题卡片色，标题/时长跟着主题走。
//
// 而 `Theme::apply` 换主题时只做"样式表里的旧主题色字面替换"。固定黑 `#000000` 恰好等于
// 暗色主题的**页面底色**，暗→浅会被换成 `#F9FAFB`——黄底上 1.03:1，等于看不见；并且
// `GoalCard::applyStatusColors` 被状态守卫着，状态不变就永远不会重算。修法是把这三处标成
// 固定色（替换跳过），再登记 `onThemeChanged` 按当前状态整体重算。
//
// 另一条：选中页签的白字由 `chipLabelStyleSheet` 写成 `#ffffff`，它同时是浅色 `CardBackground`
// 与暗色 `TextPrimary`，换主题必被改色。这里钉住"纯白/纯黑必须写成 QSS 关键字"。
//
// 判据是标签样式表里的颜色字符串：要钉的正是"谁去重算"，不是像素。
#include "pages/GoalCard.h"
#include "theme/Theme.h"

#include <QColor>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QWidget>
#include <QtTest>

using namespace jiwei;

namespace
{
GoalRow makeRow(const QString &title, int status)
{
    GoalRow row;
    row.id = QStringLiteral("goal-under-test");
    row.title = title;
    row.status = status;
    row.elapsedWithChildren = 3661; // 非零：时长标签才有文案可找
    return row;
}

/// 取控件样式表里 `color:` 的值（`#rrggbb` 或 `white` / `black` 关键字）。
QString inkOf(const QWidget *widget)
{
    static const QRegularExpression re(QStringLiteral("color:\\s*([^;]+)\\s*;"));
    const QRegularExpressionMatch match = re.match(widget->styleSheet());
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}

QLabel *titleLabel(GoalCard &card, const QString &title)
{
    const QList<QLabel *> labels = card.findChildren<QLabel *>();
    for (QLabel *label : labels) {
        if (label->text() == title) {
            return label;
        }
    }
    return nullptr;
}

QLabel *durationLabel(GoalCard &card)
{
    const QList<QLabel *> labels = card.findChildren<QLabel *>();
    for (QLabel *label : labels) {
        if (label->text().startsWith(QStringLiteral("⏱"))) {
            return label;
        }
    }
    return nullptr;
}

QPushButton *expandButton(GoalCard &card)
{
    const QList<QPushButton *> buttons = card.findChildren<QPushButton *>();
    for (QPushButton *button : buttons) {
        if (button->text() == QStringLiteral("▲") || button->text() == QStringLiteral("▼")) {
            return button;
        }
    }
    return nullptr;
}
} // namespace

class GoalCardThemeTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_originalDark = Theme::isDark();
    }

    void cleanupTestCase() { Theme::apply(m_originalDark); }

    // 完成/失败/搁置：底色固定 → 标题必须一直是黑，暗→浅尤其不能变成页面底色。
    void fixedBodyCardKeepsBlackTitleWhenSwitchingBackToLight()
    {
        Theme::apply(true); // 从暗色开始：黑字在这边本来是正确的
        QWidget host;
        GoalCard card(makeRow(QStringLiteral("已完成的目标"), 1), QString(), &host);
        card.setExpanded(false); // 让展开钮带上 ▲，顺带覆盖它的字色

        QLabel *title = titleLabel(card, QStringLiteral("已完成的目标"));
        QVERIFY(title != nullptr);
        QCOMPARE(inkOf(title), QStringLiteral("#000000"));

        // 修前：`#000000` = 暗色页面底 → 被字面替换成 `#F9FAFB`（黄/绿/粉底上 1.0~1.6:1）
        Theme::apply(false);
        QCOMPARE(inkOf(title), QStringLiteral("#000000"));
    }

    // 固定亮底上的次级文字（时长、展开钮）固定灰，浅暗两套主题下都不变。
    void fixedBodyCardKeepsFixedMutedInk()
    {
        Theme::apply(false);
        QWidget host;
        GoalCard card(makeRow(QStringLiteral("已搁置的目标"), 3), QString(), &host);
        card.setExpanded(false);

        QLabel *duration = durationLabel(card);
        QPushButton *expand = expandButton(card);
        QVERIFY(duration != nullptr);
        QVERIFY(expand != nullptr);
        QCOMPARE(inkOf(duration), Theme::color(ThemeColor::Gray600).name());
        QCOMPARE(inkOf(expand), Theme::color(ThemeColor::Gray600).name());

        Theme::apply(true);
        QCOMPARE(inkOf(duration), Theme::color(ThemeColor::Gray600).name());
        QCOMPARE(inkOf(expand), Theme::color(ThemeColor::Gray600).name());
    }

    // 进行中：底色跟主题 → 标题/时长也跟着主题（修法不能把这一档也钉死）。
    void inProgressCardInkFollowsTheTheme()
    {
        Theme::apply(false);
        QWidget host;
        GoalCard card(makeRow(QStringLiteral("进行中的目标"), 0), QString(), &host);

        QLabel *title = titleLabel(card, QStringLiteral("进行中的目标"));
        QLabel *duration = durationLabel(card);
        QVERIFY(title != nullptr);
        QVERIFY(duration != nullptr);
        QCOMPARE(inkOf(title), Theme::lightTheme().textPrimary.name());
        QCOMPARE(inkOf(duration), Theme::lightTheme().textTertiary.name());

        Theme::apply(true);
        QCOMPARE(inkOf(title), Theme::darkTheme().textPrimary.name());
        QCOMPARE(inkOf(duration), Theme::darkTheme().textTertiary.name());
    }

    // 选中页签的白字不能写成 `#ffffff`：它同时是浅色卡片底与暗色主文字。
    void activeChipInkIsAKeywordNotAThemeColor()
    {
        const QString sheet =
            chipLabelStyleSheet(QColor(0x3b, 0x82, 0xf6), QColor(Qt::white), 10);
        QVERIFY2(sheet.contains(QStringLiteral("color: white")), qPrintable(sheet));
        QVERIFY2(!sheet.contains(QStringLiteral("#ffffff")), qPrintable(sheet));
        QVERIFY2(chipLabelStyleSheet(QColor(0x3b, 0x82, 0xf6), QColor(Qt::black), 10)
                     .contains(QStringLiteral("color: black")),
                 "纯黑也要走关键字");
    }

private:
    bool m_originalDark = false;
};

QTEST_MAIN(GoalCardThemeTest)
#include "GoalCardThemeTest.moc"
