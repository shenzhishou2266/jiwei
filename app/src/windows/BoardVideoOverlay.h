// 板内视频的**原生画面出口**：视频用 `QVideoWidget`（RHI/D3D11 直采纹理，不做逐帧
// GPU→CPU 回读），控制条仍是场景里的 `BoardVideoControlsItem`——它只覆盖媒体矩形底部
// 那一条，原生宿主让出这条高度，于是 H5 那一套控件的样子与命中路径保持不变。
//
// 为什么不用 `QGraphicsVideoItem`：它每帧 `QVideoFrame::paint → toImage()` 走 CPU 回读，
// 并把解码/转换缓冲留在进程里；实测同一段 1080p，时间线视频窗关后约 83 MB，板内
// `QGraphicsVideoItem` 关板后约 235 MB。换回原生宿主就是为了把这一百多 MB 还掉。
//
// 代价（ADR-0114 同一条）：原生子窗不能被 `QGraphicsView` 裁剪/缩放跟随。所以：
// - 它只覆盖“媒体矩形减去底部控制条”的那一块，控制条仍是场景 item；
// - 平移/缩放/拖卡时由板窗收起画面，停手 300 ms 再贴回；
// - 卡片被别的卡盖住（不再是最上层）时隐藏画面，卡面回落 poster/占位。
#pragma once

#include "windows/MediaPlayback.h"

#include <QImage>
#include <QObject>
#include <QRect>
#include <QRectF>
#include <QString>

#include <memory>

#include <functional>

class QLabel;
class QTimer;
class QEvent;
class QVideoFrame;
class QVideoSink;
class QVideoWidget;
class QWidget;

namespace jiwei
{

class BoardView;

class BoardVideoOverlay : public QObject
{
    Q_OBJECT

public:
    BoardVideoOverlay(BoardView *view, media_playback::MediaPlayback *playback,
                      media_playback::MediaPlaybackOwner *owner, QObject *parent = nullptr);
    ~BoardVideoOverlay() override;

    /// 播放这张卡的视频（已在放就暂停/继续）。`path` 是磁盘绝对位置，也是模型里的 id。
    void toggleCard(const QString &cardId, const QString &path, qint64 durationHintMs = -1);
    void toggleCurrent();
    void stop();
    /// 板窗关闭 / 销毁：把画面出口整个拆掉（视频 item 与控件 item 一并删除）。
    /// `stop()` 只 hide 不删，item 自己的 sink 会一直握着最后一整帧；关板时不能只靠
    /// `deleteLater`，要在这一拍把这份像素还掉。
    void releaseResources();
    /// 手势中让画面让位（ADR-0114）：隐藏 item 与控制条，声音与模型状态都不动。
    /// 停手后由板窗调 `false`，画面再贴回。
    void setPictureSuspended(bool suspended);
    bool pictureSuspended() const { return m_pictureSuspended; }
    /// 把当前画面出口里最后一帧交出去（切走/停播前调用）。没有可见画面时什么也不做。
    void captureLastFrame();

    /// 当前播放卡在场景里的**媒体矩形**（卡片的媒体本体）。板窗在模型变化、视图变化、
    /// 拖卡/改大小后各喂一次。
    void setCardGeometry(const QString &cardId, const QRectF &mediaSceneRect, bool topmost);
    /// 筛选 / 临时隐藏把这张卡从画面上收起来：**只收 placement**，不摘宿主、不清 sink。
    /// 卡重新可见时由 `setCardGeometry()` 把同一块宿主贴回去；真正清卡（删除 / 停播 /
    /// 切去语音）仍走 `clearCard()`。
    void hideCardPicture();
    void clearCard();

    bool active() const;
    QString activePath() const;
    QString activeCardId() const;
    /// 探针口径：画面 item 是否可见、它在视口里的矩形。
    bool hostVisible() const;
    QRect hostRect() const;
    QRect controlRect() const;
    QString probeFields() const;
    /// 抽帧探针要拿首帧：直接读视频 item 的 sink。
    QVideoSink *videoSink() const;
    /// 全屏/独立窗口：板窗接上"打开这张卡的独立视频窗"。
    void setFullscreenHandler(std::function<void(const QString &cardId)> handler)
    {
        m_fullscreenHandler = std::move(handler);
    }
    /// 探针：在画面中心点一下（走控件 item 的同一条鼠标路径，验证反复播放/暂停）。
    void debugClickPlayPause();
    /// 探针：把进度条悬停读数摆到指定位置并亮出控制条（截图核对气泡不被按钮挡住）。
    void debugHoverProgress(qint64 positionMs);
    /// 探针：这一进程里真正落到原生窗口的几何/可见性调用次数。
    int debugNativeOpCount() const { return m_nativeOpCount; }
    void debugResetNativeOpCount() { m_nativeOpCount = 0; }
    /// 探针：画面宿主与播放器当前的附着关系（筛掉再恢复的回归用）。
    QVideoWidget *debugVideoHost() const { return m_host; }
    bool debugHostAttached() const
    {
        return m_host != nullptr && m_playback != nullptr && m_playback->videoHost() == m_host;
    }

signals:
    void pictureVisibilityChanged();
    /// 离开这张卡那一刻的画面：板窗把它交给卡片当 poster，卡面不再回落到最初的缩略图。
    void lastFrameCaptured(const QString &cardId, const QImage &frame, qint64 positionMs);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void buildItems();
    void applyModelState();
    /// 把媒体矩形换算成视口里的宿主矩形并摆好；返回宿主现在是否可见。
    bool updateGeometry();
    void updateControlsState();
    /// 一帧真正要落到的原生几何与可见性。`applyPlacement()` 只执行与上一份的差集：
    /// 位置 tick 不该每拍 `show/raise`，窗口移动也不该每个事件重建 `QRegion`。
    struct Placement
    {
        bool hostVisible = false;
        QRect hostRect;
        int radius = 8;
        bool frameVisible = false;
        QRect frameRect;
        bool controlsVisible = false;
        QRect controlsRect;
        bool controlsFit = false;
    };
    Placement computePlacement() const;
    void applyPlacement(const Placement &placement);
    /// 把宿主 sink 里最后一帧清掉，停播/关板时不再由它攥着整帧。
    void clearVideoFrame();
    bool belongsToThisBoard() const;
    /// 媒体矩形底部控制条的高度（与场景控制条的绘制口径同一份）。
    qreal controlBarHeight(const QSizeF &mediaSize) const;
    void showReadout(qint64 positionMs, int xInControls);
    void hideReadout();

    BoardView *m_view = nullptr;
    media_playback::MediaPlayback *m_playback = nullptr;
    media_playback::MediaPlaybackOwner *m_owner = nullptr;

    QVideoWidget *m_host = nullptr;
    QWidget *m_frame = nullptr;
    QWidget *m_controls = nullptr;
    QWidget *m_readout = nullptr;
    QTimer *m_hideTimer = nullptr;
    bool m_controlsHidden = false;
    /// 手势中画面让位：item 仍在，但 hide + 不跟位置重绘；停手 300ms 由板窗放开。
    bool m_pictureSuspended = false;
    /// 筛选 / 临时隐藏把卡从画面上收起来（见 `hideCardPicture`）：保持到下一次
    /// `setCardGeometry()` / `toggleCard()`。只看 placement 不够——窗口激活/尺寸事件
    /// 也会走 `updateGeometry()`，没有这一道闸会把原生画面重新 show 在已筛掉的卡上。
    bool m_cardHidden = false;
    /// 鼠标是否在画面/控制条上：暂停时控制条只跟它进出，不做超时自动收起。
    bool m_hoverInside = false;
    bool m_lastPlaying = false;
    bool m_hostVisible = false;
    double m_lastVolume = 0.8;
    /// 最后一拍已知的播放位置；真正 hide 之前模型已经被清掉时，仍要拿它写进 poster。
    qint64 m_lastPositionMs = 0;
    /// 最近的解码帧：切源的那一刻 sink 里可能已经是空的，留一份引用当 poster 的兜底。
    std::shared_ptr<QVideoFrame> m_latestFrame;
    /// 这一次源已经交过 poster：模型随后每一拍 `positionChanged` 都还会走 `applyModelState`，
    /// 不设这一道闸就会按音频/位置的频率反复把同一帧发给卡片。
    bool m_frameCaptured = false;

    QString m_cardId;
    QString m_path;
    QRectF m_mediaSceneRect;
    bool m_topmost = false;
    bool m_placementValid = false;
    Placement m_placement;
    bool m_windowActive = true;
    int m_nativeOpCount = 0;
    std::function<void(const QString &cardId)> m_fullscreenHandler;
};

} // namespace jiwei
