// 媒体播放的**真后端**（`windows/MediaPlayerBackend`）：QtMultimedia 那一层。
//
// 与 `audio/VoiceRecorder.cpp` 同一条分工：判定与文案都在纯口径里（`windows/MediaPlayback.h`，
// 有单测），这一层只剩"把 Qt 的媒体播放器接上、把它的信号端成模型的回调"。它也是**唯一**
// 需要 QtMultimedia 的媒体播放代码——所以它单独一个库，别的测试不必去链解码器。
//
// 为什么装上之后**不自动播**：模型管"什么时候放"（`toggle` / `seek` 之后补一次 `play()`）。
// 后端自作主张地播，会出现"拖了进度就自己从头放"这类对不上的行为，而且模型不知道。
#include "windows/MediaPlayerBackend.h"

#include <QAudioOutput>
#include <QFileInfo>
#include <QGraphicsVideoItem>
#include <QMediaPlayer>
#include <QUrl>
#include <QVideoWidget>

namespace jiwei
{
namespace media_playback
{

MediaPlayerBackend::MediaPlayerBackend(QObject *parent) : QObject(parent)
{
    m_player = new QMediaPlayer(this);
    m_audio = new QAudioOutput(this);
    // 音量取 0.8：与视频播放窗同一个值（同一个应用里"播一段媒体"的响度不该有两个口径）。
    m_audio->setVolume(0.8);
    m_player->setAudioOutput(m_audio);

    connect(m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                switch (status) {
                case QMediaPlayer::LoadedMedia:
                case QMediaPlayer::BufferedMedia:
                    // **加载状态不是播放状态**：`play()` 之后媒体状态照样会走到
                    // `BufferedMedia`，那一刻若照上报 `Ready`，就把状态从 playing 打回了
                    // ready——探针实测抓到过（位置在走、模型说 ready、界面画成"播放"）。
                    // 所以这里只问时长，状态一律由 `syncPlaybackState()` 按解码器的真实状态报。
                    reportDuration();
                    // 换条续播：source 现在才真的可以 seek，把 `load()` 后挂起的那一次落下去。
                    if (m_pendingSeekMs >= 0) {
                        const qint64 pending = m_pendingSeekMs;
                        m_pendingSeekMs = -1;
                        m_player->setPosition(pending);
                        // **报意图位置，不读 `m_player->position()`**：`setPosition` 之后
                        // 解码器那拍读数可能还是 0（异步），照实报会把模型里的续播点抹成 0。
                        reportPosition(pending);
                        if (m_playAfterPendingSeek) {
                            m_playAfterPendingSeek = false;
                            m_player->play();
                        }
                    }
                    syncPlaybackState();
                    break;
                case QMediaPlayer::EndOfMedia:
                    // 放到头了：回到"装好了、等着放"（**不是**停止）——用户再点一下就从
                    // 头放这一条，而不是"这一条被卸掉了"。位置要跟着回到 0：否则进度条
                    // 停在末尾，而"再点一下"其实是从头放的。
                    m_player->setPosition(0);
                    reportPosition(0);
                    syncPlaybackState();
                    break;
                case QMediaPlayer::InvalidMedia:
                    if (m_error.isEmpty()) {
                        // 后端在文件不在时可能一个字都不给：那就自己说一句"打不开"
                        reportError(QStringLiteral("这个文件打不开"));
                    }
                    break;
                default:
                    break;
                }
            });
    connect(m_player, &QMediaPlayer::durationChanged, this,
            [this](qint64) { reportDuration(); });
    connect(m_player, &QMediaPlayer::positionChanged, this, [this](qint64 positionMs) {
        if (onPosition && !m_id.isEmpty()) {
            onPosition(m_id, positionMs);
        }
    });
    // **状态只有这一个来源**（`syncPlaybackState()` 把 Qt 的三态映射过来）。
    connect(m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState) { syncPlaybackState(); });
    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString &message) {
                reportError(message.isEmpty() ? QStringLiteral("播放失败") : message);
            });
}

MediaPlayerBackend::~MediaPlayerBackend() = default;

void MediaPlayerBackend::load(const QString &id, const QString &path, MediaKind kind)
{
    m_id = id;
    m_kind = kind;
    m_error.clear();
    m_pendingSeekMs = -1;
    m_playAfterPendingSeek = false;
    if (kind == MediaKind::Video) {
        m_player->setVideoOutput(m_videoItem != nullptr ? static_cast<QObject *>(m_videoItem)
                                                        : static_cast<QObject *>(m_videoHost));
    } else {
        m_player->setVideoOutput(nullptr);
    }
    // 文件不在时**照样**把 source 装上去：后端会走 `InvalidMedia` → 我们报一句"打不开"。
    // 这里先自己拦一道，是因为"文件不在"与"解码器打不开"给用户的话本来就该不一样
    // （`missing_attachment::missingText()` 是前者那句话）。
    if (!QFileInfo::exists(path)) {
        m_player->setSource(QUrl());
        reportError(QStringLiteral("文件找不到了"));
        return;
    }
    m_player->setSource(QUrl::fromLocalFile(path));
}

void MediaPlayerBackend::play()
{
    if (m_player->source().isEmpty()) {
        return; // 没装上（文件不在）：别去放一个空的 source
    }
    if (m_pendingSeekMs >= 0) {
        // 续播定位还挂着：等它落到解码器上再开始（见 mediaStatusChanged）。
        m_playAfterPendingSeek = true;
        return;
    }
    m_player->play();
}

void MediaPlayerBackend::pause()
{
    m_playAfterPendingSeek = false;
    m_player->pause();
}

void MediaPlayerBackend::stop()
{
    // 先把这一条的身份留下来：`stop()` 之后模型还要听那一拍"停了"（它据此把 playing 收掉）。
    // 报完再清，免得把自己这一条的状态说成"别人的"而被模型丢掉。
    reportState(MediaPlaybackState::Stopped);
    m_player->stop();
    m_pendingSeekMs = -1;
    m_playAfterPendingSeek = false;
    // **清 source**（决定票 04 第 4 条）：等价于销毁当前 playback engine，codec context
    // 与硬件解码表面一起释放。暂停/拖动不走这里，所以它们不清。
    m_player->setSource(QUrl());
    // 画面出口也摘掉：宿主控件可能马上要销毁，别留一个原生子窗指着它。
    m_player->setVideoOutput(nullptr);
    m_videoHost = nullptr;
    m_videoItem = nullptr;
    m_kind = MediaKind::Audio;
    m_id.clear();
    m_error.clear();
}

void MediaPlayerBackend::seek(qint64 positionMs)
{
    // 刚 `load()` 完、解码器还没走到 Loaded/Buffered 时 `setPosition()` 会被丢掉
    // （换条续播正是这一拍）：先挂起来，等媒体真正可 seek 再落下去。
    const QMediaPlayer::MediaStatus status = m_player->mediaStatus();
    if (status == QMediaPlayer::NoMedia || status == QMediaPlayer::LoadingMedia) {
        m_pendingSeekMs = qMax<qint64>(0, positionMs);
        return;
    }
    m_player->setPosition(qMax<qint64>(0, positionMs));
    // 位置**立刻**报一次：`setPosition` 之后那拍 `positionChanged` 有时要等到下一次解码
    // （暂停时尤其明显），而"拖到哪就从哪播"这条验收不该等它。
    if (onPosition && !m_id.isEmpty()) {
        onPosition(m_id, m_player->position());
    }
    // 定位会把状态推到暂停（Qt 的既定行为，实测）：这里照实报，让模型自己决定要不要接着放
    // （`MediaPlayback::seek` 里那一次 `play()` 就是为此）。
    syncPlaybackState();
}

bool MediaPlayerBackend::isPlaying() const
{
    return m_player->playbackState() == QMediaPlayer::PlayingState;
}

void MediaPlayerBackend::setVideoHost(QVideoWidget *host)
{
    m_videoHost = host;
    m_videoItem = nullptr;
    if (m_kind == MediaKind::Video && !m_id.isEmpty()) {
        m_player->setVideoOutput(host);
    }
}

void MediaPlayerBackend::setVideoItem(QGraphicsVideoItem *item)
{
    m_videoItem = item;
    m_videoHost = nullptr;
    if (m_kind == MediaKind::Video && !m_id.isEmpty()) {
        m_player->setVideoOutput(item != nullptr ? static_cast<QObject *>(item) : nullptr);
    }
}

void MediaPlayerBackend::setVolume(double volume)
{
    m_audio->setVolume(qBound(0.0, volume, 1.0));
}

double MediaPlayerBackend::volume() const
{
    return m_audio->volume();
}

qint64 MediaPlayerBackend::position() const
{
    return m_player->position();
}

qint64 MediaPlayerBackend::duration() const
{
    return m_player->duration();
}

void MediaPlayerBackend::syncPlaybackState()
{
    // Qt 的三态 → 模型的两态：**播放中**就是 playing；暂停与停止在模型里都是"没在放"
    // （模型那一侧关心的是"在不在响"这一个问题；"装好了"与"停下来了"的差别表现在时长/位置上）。
    switch (m_player->playbackState()) {
    case QMediaPlayer::PlayingState: reportState(MediaPlaybackState::Playing); break;
    case QMediaPlayer::PausedState:
    case QMediaPlayer::StoppedState: reportState(MediaPlaybackState::Ready); break;
    }
}

void MediaPlayerBackend::reportState(MediaPlaybackState state)
{
    if (onState && !m_id.isEmpty()) {
        onState(m_id, state);
    }
}

void MediaPlayerBackend::reportDuration()
{
    const qint64 duration = m_player->duration();
    if (onDuration && !m_id.isEmpty() && duration > 0) {
        onDuration(m_id, duration);
    }
}

void MediaPlayerBackend::reportPosition(qint64 positionMs)
{
    if (onPosition && !m_id.isEmpty()) {
        onPosition(m_id, positionMs);
    }
}

void MediaPlayerBackend::reportError(const QString &message)
{
    m_error = message;
    if (onError && !m_id.isEmpty()) {
        onError(m_id, message);
    }
}

} // namespace media_playback
} // namespace jiwei
