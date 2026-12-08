// 悬停提示不该继承被悬停控件的样式表（`controls/TooltipStyle.h`）。
//
// 这一条**没有别的观测手段**：提示泡会照常出现、位置也对，只是背景变成透明——在桌面上就是
// 一条黑条（深色字压在黑色上）。时间线附件行的文件名标签写着
// `background: transparent; border: none;`，用户看到的就是这个。
//
// 这里钉住"背景仍然不透明、颜色取自主题"，而且**两种主题都跟**。提示泡会真的弹一下（随后
// 立刻隐藏）——这与既有测试里开窗口是同一条代价；不弹就验不到。
#include "controls/TooltipStyle.h"
#include "theme/Theme.h"

#include <QApplication>
#include <QHelpEvent>
#include <QLabel>
#include <QPalette>
#include <QTest>
#include <QToolTip>

using namespace jiwei;

class TooltipStyleTest : public QObject
{
    Q_OBJECT

private:
    /// 造一个"带样式表、挂着 tooltip 的子标签"，模拟附件行那个文件名标签。
    static QWidget *makeStyledHost(QWidget &host)
    {
        host.resize(240, 80);
        auto *label = new QLabel(QStringLiteral("缺失的说明文档.pdf"), &host);
        label->move(8, 8);
        label->setStyleSheet(
            QStringLiteral("color: %1; font-size: 12px; background: transparent; border: none;")
                .arg(Theme::current().textTertiary.name()));
        label->setToolTip(QStringLiteral("缺失的说明文档.pdf"));
        host.show();
        host.activateWindow();
        host.raise();
        return label;
    }

    /// 让 Qt 发一次真的 ToolTip 事件（与鼠标停留时同一条入口），再读提示泡的调色板。
    static QWidget *showTooltipFor(QWidget *target)
    {
        QToolTip::hideText();
        QHelpEvent help(QEvent::ToolTip, target->rect().center(),
                        target->mapToGlobal(target->rect().center()));
        QApplication::sendEvent(target, &help);
        QTest::qWait(50);
        for (QWidget *top : QApplication::topLevelWidgets()) {
            if (top->windowType() == Qt::ToolTip) {
                return top;
            }
        }
        return nullptr;
    }

private slots:
    void initTestCase() { tooltip_style::install(); }

    void styledChildTooltipKeepsOpaqueThemedBackground()
    {
        Theme::apply(false);
        QWidget host;
        QWidget *label = makeStyledHost(host);
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        QWidget *tip = showTooltipFor(label);
        QVERIFY2(tip != nullptr, "ToolTip event should show a tip");
        const QPalette palette = tip->palette();
        // 透明 = 用户看到的黑条（窗口的底透出来）。修复前这里是 alpha 0。
        QCOMPARE(palette.color(QPalette::ToolTipBase).alpha(), 255);
        QCOMPARE(palette.color(QPalette::ToolTipText), QApplication::palette().color(QPalette::ToolTipText));
        QVERIFY2(palette.color(QPalette::ToolTipBase).lightness() > 128,
                 "light theme should use the light card color");
        QToolTip::hideText();
    }

    void tooltipFollowsTheDarkTheme()
    {
        Theme::apply(true);
        QWidget host;
        QWidget *label = makeStyledHost(host);
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        QWidget *tip = showTooltipFor(label);
        QVERIFY2(tip != nullptr, "ToolTip event should show a tip");
        const QPalette palette = tip->palette();
        QCOMPARE(palette.color(QPalette::ToolTipBase).alpha(), 255);
        QVERIFY2(palette.color(QPalette::ToolTipBase).lightness() < 128,
                 "dark theme should use the dark card color");
        QToolTip::hideText();
        Theme::apply(false);
    }
};

QTEST_MAIN(TooltipStyleTest)
#include "TooltipStyleTest.moc"
