// **可定位进度条**（视频播放窗与语音内联播放条共用的那一颗）：它能拖、能**点一下跳到那里**、
// 还能**悬停读出那一点对应的时间**。
//
// 为什么要收成一个控件（而不是两处各接一个 QSlider）：
//   - "点一下跳过去"与"悬停读数"Qt 都没有现成开关（QSlider 默认把点击当翻页，也没有悬停读数），
//     两处各写一遍，一处改了另一处必然留着旧手感——本仓反复踩的就是这种**静默漂移**；
//   - "松手才定位"这条**两处必须一样**，而它属于这一颗控件的语义，不属于哪个窗口；
//   - 键盘（方向键 / PageUp / 滚轮）定位在视频窗此前**根本没有**，收进来之后两处一起有了。
//
// **轨道永远在本体里居中**（改过两次，这一条是用户点名的："加了读数之后进度条偏底部了，
// 居中最好"）：`trackY = (高 - 轨道带) / 2`，读数气泡画在**轨道上方**那条留白里。
// 于是"读数会不会压住滑块"变成一个**几何问题**：上面放得下（`kHeightWithReadout`）就画，
// 放不下（`kCompactHeight`，语音那一行）就**不画**——由调用方决定读数显示在哪
// （语音播放条把它写进自己那颗时间标签，见 `windows/VoicePlayerRow.h`）。
//
// 三条语义（唯一的判据都在这里，外面只连两个信号）：
//   1. 按下滑块（或点轨道上任意一点）→ 先把滑块摆到那一点，**只报读数**（`previewed`）；
//   2. 按住拖动 → 只更新读数（`previewed`），**不定位**——拖着的时候音频/视频不乱跳；
//   3. 松手 → 真的定位到那里（`seekRequested`）。**点一下**就是"按下即松手"，走同一条。
//
// **时间文案由外面给**（`setTimeFormatter`）：这一层不认识"毫秒 → 0:03"那条口径
// （那是 `formatMediaTime`，见 durationtext.h），与 `VoiceRecordBar` / `AttachmentPreviewArea`
// "控件不持有口径、只回报事件"同一条做法。
//
// 读数是**自绘在本体里**的（不是 `QToolTip`）：QToolTip 是另一个顶层窗口，
// `QWidget::grab()` 截不到它——而本仓核对观感靠的正是离屏截图（`--debug-dump-video` 那一类）。
// 松手之后读数**留到鼠标离开控件**（"我落到哪儿了"当场看得见；探针那张 `.seek.png` 就是它）。
#pragma once

#include <QRect>
#include <QSlider>
#include <QString>
#include <QWidget>

#include <functional>

#include "theme/Theme.h"

class QMouseEvent;
class QPaintEvent;
class QResizeEvent;

namespace jiwei
{
namespace seek_slider
{

/// 本体总高（**紧凑档**：放不下读数时用它，轨道仍然居中）。语音播放条那一行只有这么多地方。
inline constexpr int kCompactHeight = 28;
/// 轨道带（滑块 8 + 上下各 4 的余量）。
inline constexpr int kTrackHeight = 16;
/// 读数气泡的高度与"气泡下沿到滑块顶边"至少要留的空。
inline constexpr int kReadoutHeight = 12;
inline constexpr int kReadoutGap = 4;
/// **有读数档**：轨道居中时，上面正好放得下"气泡 + 空"（下面那一份是等量的留白，所以居中）。
/// 视频播放窗的进度条用它（控件条也跟着长到 10 + 48 + 10）。
inline constexpr int kHeightWithReadout = kReadoutHeight + kReadoutGap + 2 * kTrackHeight;
/// 轨道与滑块一套数（**两处滑块完全一样**：视频进度、语音进度、音量那颗也用这一份）。
///
/// 滑块 8 见方：大到看得清、小到能在 16 高的轨道带里留出上下各 4 的余量（读数因此不会压住它）。
inline constexpr int kGrooveHeight = 4;
inline constexpr int kHandleSize = 8;
inline constexpr int kHandleMargin = -(kHandleSize - kGrooveHeight) / 2;

/// 鼠标 x → 取值（**纯函数**，单测直接测它）：`groove` 是轨道矩形、`handleLength` 是滑块长度。
///
/// 与 `QStyle` 的同一条口径：滑块**中心**从 `groove.left() + handleLength/2` 走到
/// `groove.right() - handleLength/2`，两端之外夹住。轨道窄到放不下滑块时退化成"左半 / 右半"，
/// 不除以零、也不返回越界的值。
inline int positionForX(int x, const QRect &groove, int handleLength, int minimum, int maximum)
{
    if (maximum <= minimum) {
        return minimum;
    }
    const int span = groove.width() - handleLength;
    if (span <= 0) {
        return x >= groove.center().x() ? maximum : minimum;
    }
    const qreal ratio = qBound(0.0,
                              qreal(x - groove.left() - handleLength / 2.0) / qreal(span), 1.0);
    return minimum + int(qRound(ratio * qreal(maximum - minimum)));
}

/// 轨道的样子（QSS 写不出"已播部分"，用 `sub-page` 那一档）。
/// **只有这一套数**：进度两颗与音量那颗都读它——从前两处各有一份"同一套写法"的拷贝。
inline QString styleSheet()
{
    const Theme &theme = Theme::current();
    return QStringLiteral(
               "QSlider::groove:horizontal { height: %1px; background: %2; border-radius: %3px; }"
               "QSlider::sub-page:horizontal { background: %4; border-radius: %3px; }"
               "QSlider::add-page:horizontal { background: %2; border-radius: %3px; }"
               "QSlider::handle:horizontal { width: %5px; margin: -%6px 0; border-radius: %7px;"
               " background: %4; }")
        .arg(kGrooveHeight)
        .arg(theme.borderColor.name())
        .arg(kGrooveHeight / 2)
        .arg(theme.accentColor.name())
        .arg(kHandleSize)
        .arg(-kHandleMargin)
        .arg(kHandleSize / 2);
}

} // namespace seek_slider

/// 轨道（真正可交互的那一根 QSlider，住在 `SeekSlider` 的下半条带里）。
///
/// 它只做三件事、**不认识任何文案**：点一下 → 把滑块摆过去（Qt 默认是翻页，这是这一层存在的
/// 唯一理由）；按住拖 → 报"读数变了"；松手 → 报"定位到这里"。上面那一层决定怎么显示、
/// 定位到哪里。用回调而不是信号：这一层不需要 Q_OBJECT，也就不会多一个 moc。
class SeekSliderTrack : public QSlider
{
public:
    explicit SeekSliderTrack(QWidget *parent = nullptr);

    std::function<void(int)> onPreview;                 // 拖动/按下中：滑块到了这一点
    std::function<void(int)> onSeek;                    // 松手（含键盘）：定位到这里
    std::function<void(int x, bool inside)> onHover;    // 悬停位置（读数的落点）

    /// 探针：在 `x` 处**点一下**（与用户按下 + 松手走同一条路）。
    void debugClickAt(int x);

    /// 鼠标 x → 取值（公开给上面那一层算读数用：同一条口径，不另算一份）。
    int valueAtX(int x) const;

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void applyDrag(int x);
    void finishDrag();
    bool m_dragging = false;
};

/// 见文件头：轨道在本体里居中，读数气泡画在它上方那条留白里（放得下才画）。
class SeekSlider : public QWidget
{
    Q_OBJECT

public:
    explicit SeekSlider(QWidget *parent = nullptr);

    /// 毫秒 → 文案（悬停读数与拖动读数都用它）。
    void setTimeFormatter(std::function<QString(qint64)> formatter)
    {
        m_formatter = std::move(formatter);
    }

    /// 探针：屏幕上悬停在 `x` 处会显示什么（与真悬停**同一条计算**，不另算一份）。
    QString readoutTextForX(int x) { return readoutTextFor(valueAtX(x)); }

    /// 把轨道摆到本体**正中**（尺寸变化时自动调；尺寸变化事件还没到时会由 `valueAtX` 按需调一次
    /// ——测试与探针常在控件还没被布局过的时候就来问"x 对应多少"）。
    void syncTrackGeometry();

    /// 鼠标 x → 取值（读数是它算的，探针也走它）。
    int valueAtX(int x);

    /// 本体**放得下读数**吗（轨道上方留白 ≥ 气泡 + 空隙）。放不下就不画气泡，
    /// 由调用方把读数显示在别处（语音播放条写进时间标签）。
    bool readoutFits() const
    {
        const int trackY = trackTop();
        return trackY >= seek_slider::kReadoutHeight + seek_slider::kReadoutGap;
    }

    /// 探针：在 `x` 处**点一下**（与用户按下 + 松手走同一条路）。
    void debugClickAt(int x)
    {
        syncTrackGeometry(); // 探针常在控件还没被布局过时就来点（尺寸变化事件还没到）
        m_track->debugClickAt(x);
    }

    /// 探针：把滑块摆到某个取值并**定位**（与"拖到那里松手"同一条路）。
    void debugSeekToValue(int value)
    {
        if (maximum() > minimum()) {
            m_track->setValue(qBound(minimum(), value, maximum()));
        }
        emit seekRequested(this->value());
    }

    // ---- 转发给轨道（调用点与探针读的就是这几个，所以不必各自去摸 track()）----
    void setRange(int minimum, int maximum) { m_track->setRange(minimum, maximum); }
    void setPageStep(int step) { m_track->setPageStep(step); }
    void setValue(int value) { m_track->setValue(value); }
    int value() const { return m_track->value(); }
    int minimum() const { return m_track->minimum(); }
    int maximum() const { return m_track->maximum(); }
    bool isSliderDown() const { return m_track->isSliderDown(); }
    /// 那一根轨道（探针/测试要按几何断言"读数带没有压住轨道"时用）。
    SeekSliderTrack *track() const { return m_track; }

signals:
    /// 按住/拖动中：滑块摆到了这一点，**只更新读数**。
    void previewed(int value);
    /// 松手（含键盘定位）：真的定位到这里。
    void seekRequested(int value);
    /// 悬停在滑块上（没按键）：那一点对应多少。`-1` = 鼠标离开了。
    ///
    /// 给"本体放不下气泡"的那一处用：语音播放条把它写进自己那颗时间标签，
    /// 于是"悬停读数"这件事两处都有，只是画在不同的地方（那里没有多余的纵向空间）。
    void hovered(int value);

protected:
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QString readoutTextFor(int value) const;
    bool readoutVisible() const
    {
        return readoutFits() && m_hoverX >= 0 && maximum() > minimum();
    }
    /// 轨道带的顶边（本体坐标系）：**居中**。
    int trackTop() const { return (height() - seek_slider::kTrackHeight) / 2; }

    SeekSliderTrack *m_track = nullptr;
    std::function<QString(qint64)> m_formatter;
    int m_hoverX = -1; // 悬停位置（-1 = 没悬停；坐标是**本体**的，与轨道同一列）
};

} // namespace jiwei
