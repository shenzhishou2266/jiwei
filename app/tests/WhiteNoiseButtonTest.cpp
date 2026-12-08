// 白噪音按钮呈现口径的测试。
//
// 覆盖的是三处（番茄钟页 / 计时器页 / 小组件）此前各写一遍的决策——可见性由设置决定、
// 提示文案由播放状态决定、播放中给翠绿。三份里任意一份漂移都不会有人发现，
// 而这类"谁改了一处忘了另一处"的问题截图探针看不出来。
//
// 颜色断言只断言"播放中 = 语义绿"与"未播放 = 传入的那个色"，不去比具体色值：
// 未播放色本来就是三处有意的差异（两页主题次要色 / 小组件固定 #6B7280）。

#include "controls/WhiteNoiseButton.h"

#include "theme/Theme.h"

#include <QTest>

namespace jiwei
{

class WhiteNoiseButtonTest : public QObject
{
    Q_OBJECT

private slots:
    /// 可见性只跟"设置里启用了白噪音"走，与播放状态无关。
    void visibilityFollowsEnabledOnly()
    {
        const QColor inactive(0x6B, 0x82, 0x80);
        QVERIFY(session::whiteNoisePresentation(true, false, inactive).visible);
        QVERIFY(session::whiteNoisePresentation(true, true, inactive).visible);
        QVERIFY(!session::whiteNoisePresentation(false, false, inactive).visible);
        // 未启用但在播放（理论上不该发生）：可见性仍按设置走，不因播放而"冒出来"
        QVERIFY(!session::whiteNoisePresentation(false, true, inactive).visible);
    }

    /// 提示说的是"点下去会发生什么"：播放中→暂停，未播放→播放。
    void tooltipDescribesNextAction()
    {
        const QColor inactive(0x6B, 0x82, 0x80);
        QCOMPARE(session::whiteNoisePresentation(true, false, inactive).tooltip,
                 QStringLiteral("播放白噪音"));
        QCOMPARE(session::whiteNoisePresentation(true, true, inactive).tooltip,
                 QStringLiteral("暂停白噪音"));
        // 不可见时提示同样算得出来（调用方不必用，但值应自洽）
        QCOMPARE(session::whiteNoisePresentation(false, true, inactive).tooltip,
                 QStringLiteral("暂停白噪音"));
    }

    /// 播放中用语义绿，不看调用方给的未播放色。
    void playingUsesSemanticGreen()
    {
        const QColor green = Theme::color(ThemeColor::StatusGreen);
        const QColor weirdInactive(Qt::magenta); // 传入什么都不影响"播放中"那一支
        QCOMPARE(session::whiteNoisePresentation(true, true, weirdInactive).color, green);
        QCOMPARE(session::whiteNoisePresentation(false, true, weirdInactive).color, green);
    }

    /// 未播放色由调用方给——这正是三处有意保留的差异。
    void notPlayingUsesCallerColor()
    {
        const QColor widgetGray(0x6B, 0x82, 0x80);
        QCOMPARE(session::whiteNoisePresentation(true, false, widgetGray).color, widgetGray);

        const QColor pageColor = Theme::color(ThemeColor::TextSecondary);
        QCOMPARE(session::whiteNoisePresentation(true, false, pageColor).color, pageColor);
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::WhiteNoiseButtonTest)

#include "WhiteNoiseButtonTest.moc"
