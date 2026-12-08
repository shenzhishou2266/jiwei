// 板内媒体运行时：板窗这一侧的「谁在响、画面贴哪、每张卡显示什么」。
//
// 它收五样东西：应用级播放模型（唯一「谁在响」）、视频浮层（画面与控件）、
// 板播放判据（`BoardPlayback`：角色 / 计划 / 卡面）、媒体事实（`MediaCaches`）、
// 卡面与画布（`BoardScene` / `BoardView`，用来取媒体矩形与起播时的视口）。
// 窗口只说三件事：**文档/来源变了、选中变了、卡的几何变了**；用户意图由视图/场景的
// 信号直接进来。翻遍整个播放特性只需要读这一份，不再在窗口、浮层、卡面、场景之间跳。
//
// 它**不持有文档**（`BoardEdit` 持有），只记最近一次交进来的那份与 dataPath；
// 媒体事实只在 `documentChanged()` 时重算，播放模型每拍只重算走带与 faces（ADR-0122）。
#pragma once

#include <QObject>
#include <QRectF>
#include <QSet>
#include <QString>

#include <functional>

#include "data/BoardModel.h"
#include "windows/BoardPlayback.h"
#include "windows/MediaPlayback.h"

class QTimer;
class QVideoSink;

namespace jiwei
{

class BoardCardItem;
class BoardScene;
class BoardView;
class BoardVideoOverlay;
struct MediaCaches;

namespace attachment_file_facts
{
class RoundFacts;
} // namespace attachment_file_facts

class BoardMediaRuntime : public QObject
{
    Q_OBJECT

public:
    BoardMediaRuntime(BoardView &view, BoardScene &scene, media_playback::MediaPlayback *playback,
                      MediaCaches *media, QObject *parent = nullptr);
    ~BoardMediaRuntime() override;

    /// 全屏 / 独立窗口：板窗接上「打开这张卡的独立视频窗」。
    void setFullscreenHandler(std::function<void(const QString &cardId)> handler);

    /// 文档 / 来源变了：重算媒体事实（路径、在不在、时长、续播点），再刷新一拍。
    /// `fileFacts` 是板窗这一轮的事实表（可为空；空时本函数自己量一次）。
    void documentChanged(const BoardDocument &document, const QString &dataPath,
                         const attachment_file_facts::RoundFacts *fileFacts = nullptr);
    /// 选中变了：只重算 Space / Esc 归属（不重建媒体事实、不碰卡面）。
    void selectionChanged(const QString &selectedCardId);
    /// 卡的几何变了（拖动 / 缩放 / 展开 / 编辑高度）：只把新的媒体矩形喂给浮层。
    void cardGeometryChanged();

    /// 播放模型这一拍变了（位置/状态/时长）：重算走带、活动卡、卡面与键盘归属。
    void refresh();

    /// 点这张卡的播放键：视频 → 起播/暂停；语音 → 起播/暂停。返回是否受理。
    bool toggleCard(const QString &cardId);
    /// Space：在播的那条暂停/继续，否则起播选中的那张。
    bool toggleCurrent();
    /// 语音进度条松手：只有「在播的那条语音」才接受。
    void seekVoice(const QString &cardId, qint64 positionMs);
    /// 显式停止（Esc / 右键「关闭播放」）。
    void stop();

    /// owner 窗关闭：停自己起的媒体并清画面出口。关别的窗不停。
    void shutdown();

    bool spaceOwned() const;
    bool escapeOwned() const;

    // ---- 探针面（窗口/探针只读）----
    BoardVideoOverlay *overlay() const { return m_overlay; }
    QVideoSink *videoSink() const;
    const media_playback::MediaPlaybackOwner *owner() const { return &m_owner; }
    QString activeCardId() const { return m_activeCardId; }
    QString probeFields() const;
    void debugClickPlayPause();

    /// 候选 01：装配成本只在这里计时；`debugSetSyncTiming(false)` 时生产路径零开销。
    struct SyncStats
    {
        qint64 count = 0;
        qint64 totalMicros = 0;
        qint64 maxMicros = 0;
    };
    void debugSetSyncTiming(bool enabled) { m_syncTiming = enabled; }
    void debugResetSyncStats() { m_syncStats = SyncStats(); }
    SyncStats debugSyncStats() const { return m_syncStats; }

private:
    void rebuildFacts();
    void syncTransport();
    void applyFaces();
    /// 只跟着位置走的这一拍：只更新在播语音卡的进度，不重建 faces。
    void applyActiveFacePosition();
    void applyKeyboard();
    void updateActiveCard();
    void updateOverlayGeometry();
    /// 手势（拖卡/改大小/拖区域/平移/缩放）期间把视频画面收起来：
    /// 视频层每帧要 CPU 回读整帧，留在手势里会把 16ms 帧预算挤爆（ADR-0114）。
    void suspendPictureForGesture(bool startResumeTimer);
    void resumePictureAfterGesture();
    bool videoCardIsTopmost(const BoardCardItem *item) const;
    /// 板窗不可见/最小化时不做媒体 UI 刷新；重新上屏时补一拍。
    bool boardWindowHidden() const;
    /// 除位置之外，这一拍与上一拍是否完全一样（卡表、走带、活动卡）。
    bool transportIsUnchanged() const;
    void playVideo(const BoardPlaybackPlan &plan);
    void playVoice(const BoardPlaybackPlan &plan);

    BoardView &m_view;
    BoardScene &m_scene;
    media_playback::MediaPlayback *m_playback = nullptr;
    MediaCaches *m_media = nullptr;
    BoardVideoOverlay *m_overlay = nullptr;
    /// 最后一次手势输入之后 300ms 再把画面贴回（ADR-0114 的同一条）。
    QTimer *m_pictureResumeTimer = nullptr;
    media_playback::MediaPlaybackOwner m_owner;
    BoardPlayback m_boardPlayback;
    BoardPlaybackState m_state;
    const BoardDocument *m_document = nullptr;
    /// 板窗这一轮的事实表；只在 `documentChanged()` 到下一次之前有效（不拥有）。
    const attachment_file_facts::RoundFacts *m_fileFacts = nullptr;
    QString m_dataPath;
    QString m_activeCardId;
    QSet<QString> m_faceIds;
    /// 上一次喂给浮层的媒体矩形/卡 id；位置 tick 不必再查场景遮挡。
    QString m_overlayCardId;
    QRectF m_overlayRect;
    bool m_overlayGeometrySet = false;
    bool m_geometryDirty = true;
    /// 上一拍除位置外的走带状态：相同就只骗语音进度，不重建 faces。
    bool m_transportPrimed = false;
    bool m_facesDirty = true;
    QString m_lastCurrentId;
    bool m_lastOwner = false;
    bool m_lastPlaying = false;
    bool m_lastStopped = true;
    qint64 m_lastDurationMs = -1;
    int m_lastCardCount = 0;
    QString m_lastActiveCardId;
    std::function<void(const QString &)> m_fullscreenHandler;
    bool m_syncTiming = false;
    SyncStats m_syncStats;
};

} // namespace jiwei
