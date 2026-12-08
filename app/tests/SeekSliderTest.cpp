// 可定位进度条的**纯口径**（`seek_slider::positionForX`）：鼠标 x → 取值。
//
// 为什么要单测它：这一条是"点一下跳到哪里"的全部判定（含两端夹住与轨道太窄时退化）。
// 控件那一层只负责把鼠标位置喂进来、把信号发出去；判定错了的表现是
// "点右边却跳到左边"或"点最右到不了末尾"——都是静默的（不会报错，只看手感）。
#include "controls/SeekSlider.h"

#include <QtTest>

using namespace jiwei;

namespace
{

/// 轨道 200 宽、滑块 12 长（与视频窗那一颗的实际几何同数量级）。
const QRect kGroove(0, 20, 200, 4);
constexpr int kHandle = 12;

} // namespace

class SeekSliderTest : public QObject
{
    Q_OBJECT

private slots:
    // 两端：最左 = 最小值，最右 = 最大值（"拖到底"与"点到底"都要真的到底）
    void edgesHitTheEnds()
    {
        QCOMPARE(seek_slider::positionForX(0, kGroove, kHandle, 0, 6000), 0);
        QCOMPARE(seek_slider::positionForX(199, kGroove, kHandle, 0, 6000), 6000);
        QCOMPARE(seek_slider::positionForX(200, kGroove, kHandle, 0, 6000), 6000);
        // 轨道之外也夹住（鼠标拖出控件时不越界）
        QCOMPARE(seek_slider::positionForX(-40, kGroove, kHandle, 0, 6000), 0);
        QCOMPARE(seek_slider::positionForX(900, kGroove, kHandle, 0, 6000), 6000);
    }

    // 中点：滑块**中心**的行程中点是轨道中心，那边正好是一半。
    //
    // 注意不是"控件几何中心"：滑块中心从 `left + handle/2` 走到 `right - handle/2`，
    // 所以行程中点比几何中心偏半个滑块（这一条被上面的 `edgesHitTheEnds` 一起钉住）。
    void middleIsHalf()
    {
        const int travelMiddle = kGroove.left() + kHandle / 2 + (kGroove.width() - kHandle) / 2;
        QCOMPARE(seek_slider::positionForX(travelMiddle, kGroove, kHandle, 0, 6000), 3000);
    }

    // 滑块中心那一条口径：起点不是 x=0 而是 handle/2（两端的滑块半径也要走满）
    void travelStartsHalfAHandleIn()
    {
        QCOMPARE(seek_slider::positionForX(kHandle / 2, kGroove, kHandle, 0, 100), 0);
        QCOMPARE(seek_slider::positionForX(200 - kHandle / 2, kGroove, kHandle, 0, 100), 100);
    }

    // 非零起点/终点的范围（音量那种 0..100 之外的用法也要对）
    void respectsNonZeroRange()
    {
        QCOMPARE(seek_slider::positionForX(0, kGroove, kHandle, 1000, 2000), 1000);
        QCOMPARE(seek_slider::positionForX(199, kGroove, kHandle, 1000, 2000), 2000);
    }

    // 时长还没量出来（max == min）：不给"能定位"的假象
    void emptyRangeStaysAtMinimum()
    {
        QCOMPARE(seek_slider::positionForX(0, kGroove, kHandle, 0, 0), 0);
        QCOMPARE(seek_slider::positionForX(199, kGroove, kHandle, 0, 0), 0);
    }

    // 轨道窄到放不下滑块：退化成左半 / 右半，不除以零、不返回越界值
    void narrowGrooveDegradesToHalves()
    {
        const QRect narrow(0, 0, 8, 4);
        QCOMPARE(seek_slider::positionForX(0, narrow, 12, 0, 6000), 0);
        QCOMPARE(seek_slider::positionForX(7, narrow, 12, 0, 6000), 6000);
    }

    // 一套数、两处滑块（视频进度 / 语音进度 / 音量那颗读同一份样式表）
    void styleSheetIsOneWritingForBothSliders()
    {
        const QString sheet = seek_slider::styleSheet();
        QVERIFY(sheet.contains(QStringLiteral("height: 4px")));
        QVERIFY(sheet.contains(QStringLiteral("width: 8px")));
        QVERIFY(sheet.contains(QStringLiteral("margin: -2px 0")));
    }

    // **轨道居中**、读数只在上面放得下时才画（用户点名过"偏底部"与"读数太贴"两件事）
    void trackIsCenteredAndReadoutOnlyWhenThereIsRoom()
    {
        // 紧凑档（语音播放条那一行）：轨道在本体正中，读数放不下 → 由调用方写进时间标签
        QCOMPARE((seek_slider::kCompactHeight - seek_slider::kTrackHeight) / 2, 6);
        QVERIFY((seek_slider::kCompactHeight - seek_slider::kTrackHeight) / 2
                < seek_slider::kReadoutHeight + seek_slider::kReadoutGap);
        // 有读数档（视频播放窗）：轨道仍然居中，上方留白正好放得下"气泡 + 空隙"
        const int tallTop = (seek_slider::kHeightWithReadout - seek_slider::kTrackHeight) / 2;
        QVERIFY(tallTop >= seek_slider::kReadoutHeight + seek_slider::kReadoutGap);
        QVERIFY(tallTop - seek_slider::kReadoutHeight >= 4); // 读数与滑块之间的实空 ≥ 4
        QVERIFY(seek_slider::kTrackHeight >= seek_slider::kHandleSize); // 滑块整条装得下
    }

    // 真控件上也核一遍：轨道 y 就是"居中"那一条（几何判据，不是常量判据）
    void trackSitsCenteredInTheBody()
    {
        SeekSlider slider;
        slider.setRange(0, 6000);
        slider.resize(400, seek_slider::kCompactHeight);
        // 尺寸变化事件在控件还没上屏时不会到，显式同步一次（与生产里 `valueAtX` 按需同步同一件事）
        slider.syncTrackGeometry();
        QVERIFY(slider.track() != nullptr);
        QCOMPARE(slider.track()->y(), (seek_slider::kCompactHeight - seek_slider::kTrackHeight) / 2);
        QCOMPARE(slider.track()->height(), seek_slider::kTrackHeight);
        QCOMPARE(slider.track()->width(), 400);
        QVERIFY(!slider.readoutFits()); // 28 高：气泡放不下

        slider.setFixedHeight(seek_slider::kHeightWithReadout);
        slider.syncTrackGeometry();
        QCOMPARE(slider.track()->y(),
                 (seek_slider::kHeightWithReadout - seek_slider::kTrackHeight) / 2);
        QVERIFY(slider.readoutFits()); // 48 高：气泡放得下
    }

    // 点一下 = 定位：按下 + 松手各一条语义（`previewed` 只报读数、`seekRequested` 才定位）
    void clickSeeksOnceAndPreviewsFirst()
    {
        SeekSlider slider;
        slider.setRange(0, 1000);
        slider.resize(200, seek_slider::kCompactHeight);
        QList<int> previews;
        QList<int> seeks;
        QObject::connect(&slider, &SeekSlider::previewed, [&previews](int v) { previews << v; });
        QObject::connect(&slider, &SeekSlider::seekRequested, [&seeks](int v) { seeks << v; });

        slider.debugClickAt(199); // 最右
        QCOMPARE(seeks.size(), 1);
        QCOMPARE(seeks.last(), 1000);
        QVERIFY(!previews.isEmpty());
        QCOMPARE(previews.last(), 1000);
    }

    // 读数文案走外面给的那份口径（控件自己不认"毫秒 → 0:03"）
    void readoutUsesTheInjectedFormatter()
    {
        SeekSlider slider;
        slider.setRange(0, 6000);
        slider.resize(200, seek_slider::kCompactHeight);
        QVERIFY(slider.readoutTextForX(0).isEmpty()); // 没装 formatter 时不编一个
        slider.setTimeFormatter([](qint64 ms) { return QStringLiteral("%1ms").arg(ms); });
        QCOMPARE(slider.readoutTextForX(0), QStringLiteral("0ms"));
        QCOMPARE(slider.readoutTextForX(199), QStringLiteral("6000ms"));
    }

    // 悬停也报一个"那一点是多少"（本体放不下气泡的那一处靠它把读数写进自己的时间标签）
    void hoverReportsTheValueUnderTheCursor()
    {
        SeekSlider slider;
        slider.setRange(0, 1000);
        slider.resize(200, seek_slider::kCompactHeight);
        QList<int> hovered;
        QObject::connect(&slider, &SeekSlider::hovered, [&hovered](int v) { hovered << v; });

        slider.debugClickAt(199);
        QVERIFY(!hovered.isEmpty());
        QCOMPARE(hovered.last(), 1000);
    }
};

QTEST_MAIN(SeekSliderTest)
#include "SeekSliderTest.moc"
