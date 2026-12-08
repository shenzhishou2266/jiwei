// 媒体播放的**真后端**：QtMultimedia 的 `QMediaPlayer` + `QAudioOutput`（视频时再加
// `QVideoWidget` 画面出口），实现 `media_playback::MediaBackend`（见 `windows/MediaPlayback.h`
// 里那份接口与理由）。
//
// 它只做六件事（装上 / 放 / 暂停 / 停 / 定位 / 挂画面宿主）并把解码器报上来的四样
// （状态、时长、位置、错误）转成模型的回调。**判定一条都不在这儿**：什么时候放、换一条之前
// 要不要先停、拖了进度还放不放，全在模型里（那是唯一能测到的一层）。
//
// 与 `audio/VoiceRecorder` 对称的一处：那个写 m4a，这个读 m4a——语音从录下来到放出来是同一条
// 链路（`recordings/<id>.m4a`）。视频走的也是它（决定票 04：一个模型、一个后端、一个 id 空间），
// 区别只是 `kind == Video` 时把 `setVideoOutput()` 挂到宿主上。
#pragma once

#include "windows/MediaPlayback.h"

#include <QObject>
#include <QString>

class QAudioOutput;
class QMediaPlayer;
class QVideoWidget;
class QGraphicsVideoItem;

namespace jiwei
{
namespace media_playback
{

/// 真的开解码器的后端。**不自动播**（装上之后等模型叫 `play()`）：见 .cpp 顶部那段理由。
///
/// **它被创建 = 真的要放某一条**（ADR-0082）：应用启动时只把工厂交给 `AppContext::playback`，
/// 不建这个对象——于是只有文字/图片的时间线完全不装载 QtMultimedia。
class MediaPlayerBackend : public QObject, public MediaBackend
{
    Q_OBJECT

public:
    explicit MediaPlayerBackend(QObject *parent = nullptr);
    ~MediaPlayerBackend() override;

    void load(const QString &id, const QString &path,
              MediaKind kind = MediaKind::Audio) override;
    void play() override;
    void pause() override;
    void stop() override;
    void seek(qint64 positionMs) override;
    bool isPlaying() const override;
    void setVideoHost(QVideoWidget *host) override;
    void setVideoItem(QGraphicsVideoItem *item) override;
    void setVolume(double volume) override;
    double volume() const override;

    /// 解码器此刻报的位置（毫秒）。测试与探针用它核对"定位真的跳了"——**不是**模型里那份
    /// （那是我们写进去的数）：只有解码器自己说出来的位置才证明这一步真的到了播放器。
    qint64 position() const;
    /// 解码器量出来的总长（毫秒）；`<=0` = 还没量出来。
    qint64 duration() const;

private:
    void reportState(MediaPlaybackState state);
    void reportDuration();
    void reportPosition(qint64 positionMs);
    void reportError(const QString &message);
    /// 把解码器**当下**的播放状态报给模型（`Playing` / 其余两态 → `Ready`）。
    ///
    /// 单独抽出来的理由：加载状态（`mediaStatusChanged`）与播放状态是**两件事**，早先混着报
    /// 出现过"位置在走、模型说 ready"（`play()` 之后媒体状态还会走到 `BufferedMedia`）——
    /// 探针实测抓到的，所以现在状态只有这一个来源。
    void syncPlaybackState();

    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audio = nullptr;
    QVideoWidget *m_videoHost = nullptr;
    QGraphicsVideoItem *m_videoItem = nullptr;
    MediaKind m_kind = MediaKind::Audio;
    QString m_id;    // 现在装着的是哪一条（回调里原样带回去）
    QString m_error; // 已经报过的那一句（`InvalidMedia` 别把它盖成第二句）
    /// 换条时模型会在 `load()` 后立刻要求回到上次的位置：这时 source 往往还在 loading，
    /// `setPosition()` 会被丢掉。先把目标记下来，等 Loaded/Buffered 那一拍再落到解码器上。
    qint64 m_pendingSeekMs = -1;
    /// `play()` 在挂起的续播定位之前就来了：等定位落到解码器上再真的开始放，
    /// 否则会先从 0 播一小段再跳（换条续播时听得到的"从头一响"）。
    bool m_playAfterPendingSeek = false;
};

} // namespace media_playback
} // namespace jiwei
