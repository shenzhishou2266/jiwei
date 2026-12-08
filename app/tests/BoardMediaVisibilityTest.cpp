// 板内视频浮层的**五条可见性**（实现票 05）：
// 在播、媒体矩形完整在视口、卡片在媒体中心最上层、缩放 ≥ 50%、没有平移/缩放/拖动。
//
// 为什么值得单测：原生 `QVideoWidget` 不会被 `QGraphicsView` 裁剪，也不会被别的卡遮住；
// 任何一条漏判的结果都是"画面浮在别的卡上面"，而普通截图很难稳定复现。这里把判据本身
// 钉住，窗口只负责把真实输入喂进来。
#include "windows/BoardMediaVisibility.h"

#include <QRect>
#include <QtTest>

using namespace jiwei::board_media;

namespace
{

HostVisibilityInputs visibleInputs()
{
    HostVisibilityInputs inputs;
    inputs.active = true;
    inputs.fullyInViewport = true;
    inputs.topmost = true;
    inputs.zoom = 1.0;
    inputs.interacting = false;
    return inputs;
}

} // namespace

class BoardMediaVisibilityTest : public QObject
{
    Q_OBJECT

private slots:
    void allFiveConditionsMustHold()
    {
        const HostVisibility shown = hostVisibilityFor(visibleInputs());
        QVERIFY(shown.visible);
        QCOMPARE(shown.reason, HostHiddenReason::None);

        HostVisibilityInputs inputs = visibleInputs();
        inputs.active = false;
        QVERIFY(!hostVisibilityFor(inputs).visible);
        QCOMPARE(hostVisibilityFor(inputs).reason, HostHiddenReason::Inactive);

        inputs = visibleInputs();
        inputs.fullyInViewport = false;
        QVERIFY(!hostVisibilityFor(inputs).visible);
        QCOMPARE(hostVisibilityFor(inputs).reason, HostHiddenReason::OutOfViewport);

        inputs = visibleInputs();
        inputs.topmost = false;
        QVERIFY(!hostVisibilityFor(inputs).visible);
        QCOMPARE(hostVisibilityFor(inputs).reason, HostHiddenReason::NotTopmost);

        inputs = visibleInputs();
        inputs.interacting = true;
        QVERIFY(!hostVisibilityFor(inputs).visible);
        QCOMPARE(hostVisibilityFor(inputs).reason, HostHiddenReason::Interacting);
    }

    void zoomThresholdIsFiftyPercent()
    {
        HostVisibilityInputs inputs = visibleInputs();
        inputs.zoom = 0.5;
        QVERIFY(hostVisibilityFor(inputs).visible);

        inputs.zoom = 0.4999;
        QVERIFY(!hostVisibilityFor(inputs).visible);
        QCOMPARE(hostVisibilityFor(inputs).reason, HostHiddenReason::TooSmall);
    }

    void hostIsInsetOnePixel()
    {
        const QRect media(100, 50, 200, 112);
        const QRect host = insetHostRect(media);
        QCOMPARE(host, QRect(101, 51, 198, 110));

        // 小到两侧各让不出 1 px：宁可隐藏，也不返回负尺寸。
        QVERIFY(insetHostRect(QRect(0, 0, 2, 2)).isEmpty());
    }

    void reasonsHaveStableProbeNames()
    {
        QCOMPARE(QString::fromLatin1(hostHiddenReasonName(HostHiddenReason::None)),
                 QStringLiteral("none"));
        QCOMPARE(QString::fromLatin1(hostHiddenReasonName(HostHiddenReason::TooSmall)),
                 QStringLiteral("tooSmall"));
        QCOMPARE(QString::fromLatin1(hostHiddenReasonName(HostHiddenReason::Interacting)),
                 QStringLiteral("interacting"));
    }
};

QTEST_MAIN(BoardMediaVisibilityTest)
#include "BoardMediaVisibilityTest.moc"
