// 全应用**唯一**的媒体播放模型（决定票 04 / 07）：时间线语音、板内视频、独立视频窗
// 都走这一个模型、一个后端、一个 id 空间。
//
// 需求那一格原话：语音是"内联播放条：播放/暂停 + 可拖的进度 + 时长"，并且**同一时间只有一条
// 在响**——点另一条时前一条自动停。票里另有一条更硬的约束："**当前在响的是谁**要收在**一处**，
// 不许散在各个行控件里（卡片会被复用、被退役，散着必出问题）"。
//
// 这个文件就是那"一处"。为什么不能是"每行一个 `QMediaPlayer`"：
//   - 卡片是会被**复用与退役**的（`RowHost` 按身份键换行、`clearFileRowArea` 把行 `deleteLater`），
//     播放状态住在行里就随行一起没了——列表滚一下、改一条内容、切一次筛选都会换掉行控件；
//   - "同一时刻只有一条在响"若散在 N 个行里，就要两两对账（"点 B 之前先把 A 停掉"），
//     而漏掉任何一处都只表现为"两条一起响"——静默。
//
// 决定票 07 又补了一钉：**模型与后端住在 `AppContext`**，不是窗口成员。窗口只拿同一个指针、
// 只订阅；于是 `LiveInstances` 的"先停别处"循环退役——结构上只有一个实例，没有"别处"。
// 模型记下**起播的那扇窗**（`MediaPlaybackOwner`，稳定的 owner token，不是裸 QWidget 指针）：
// 关那扇窗才停，关别的窗不影响。
//
// 停播 / 切条 / 关窗**清 source**（`backend->stop()` 里 `setSource({})`，让 codec context 与
// 硬件表面一起释放）；暂停与拖动不清；同一条的再播不重新 load。**切条不丢进度**：
// 每条媒体在同一次运行内记一个续播点，切回来从那里接着放（ADR-0115；显式 stop 会清掉）。
// 视频源占用唯一解码名额
// （`MediaDecodeGate`），抽帧在播放期间让路。
//
// 后端的"不纯"这一步（真的开解码器）是可注入的口子（`MediaBackend`，与
// `data/SoundSources` 注入 `fileExists`、`AttachmentDrop.h` 注入 `FileFacts`、
// `VoiceRecorder` 注入输入设备同一条做法）：于是"只有一条在响 / owner / 拖动保持播放 /
// 别的文件的事件不许写坏这一条"这几条判定在单元测试里钉得住，而不必去开一个真的解码器。
// 真后端是 `MediaPlayerBackend`（QtMultimedia 那一层，单独一个 .cpp，单元测试不链接它）。
#pragma once

#include "durationtext.h" // formatMediaTime：时长/进度文案与视频角标、播放窗同一份口径
#include "windows/MediaDecodeGate.h" // 唯一解码名额：视频播放与抽帧共用
#include "windows/MediaFacts.h" // 时长可以先从容器头量出来，不必等解码器

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

class QVideoWidget;
class QGraphicsVideoItem;

namespace jiwei
{
namespace media_playback
{

/// 这一条是音频还是视频。**同一个 id 空间**（都是磁盘上的绝对位置），只是视频多一个画面出口、
/// 并且占唯一解码名额。
enum class MediaKind
{
    Audio,
    Video,
};

inline const char *kindName(MediaKind kind)
{
    return kind == MediaKind::Video ? "video" : "audio";
}

/// 后端报上来的播放状态（**裸枚举**：与 `voice_recording::Failure` 同一条理由——模型不必把
/// QtMultimedia 拖进来，否则单元测试也要跟着链它，而"状态 → 界面"这条映射照旧钉得住）。
enum class MediaPlaybackState
{
    NoMedia, // 什么也没装（也是"没有在响的那一条"）
    Loading, // 装了，还没量出时长（这一段里进度还不知道是多少）
    Ready,   // 装好了、可以放（暂停时就是它）
    Playing,
    Stopped,
};

/// 播放状态的**稳定名字**（探针与端到端脚本按它断言：中文文案会随界面改，脚本不该跟着改）。
inline const char *stateName(MediaPlaybackState state)
{
    switch (state) {
    case MediaPlaybackState::NoMedia: return "noMedia";
    case MediaPlaybackState::Loading: return "loading";
    case MediaPlaybackState::Ready: return "ready";
    case MediaPlaybackState::Playing: return "playing";
    case MediaPlaybackState::Stopped: return "stopped";
    }
    return "noMedia";
}

/// **起播窗的稳定身份**：窗口持有一个成员，起播时把指针交给模型；关窗时 `stopIfOwner(this)`。
/// 用对象身份（不是 id 数值）比较，窗口析构后指针也不会被复用成"另一扇窗"。
class MediaPlaybackOwner
{
public:
    MediaPlaybackOwner() = default;
    MediaPlaybackOwner(const MediaPlaybackOwner &) = delete;
    MediaPlaybackOwner &operator=(const MediaPlaybackOwner &) = delete;

    /// 探针/日志用：只为读得懂，不参与判定。
    quint64 id() const { return m_id; }

private:
    quint64 m_id = ++s_nextId;
    inline static quint64 s_nextId = 0;
};

/// `id` 那一条此刻**在不在响**：判据是"它是当前那一条"**且**"后端说它在放"。
///
/// 两个条件缺一不可：只有 `currentId == id` 会把"暂停着的那一条"说成在响（界面上就会一直显示
/// 暂停图标），只有"后端在放"又会在换了文件、旧事件迟到时说错是哪一条。
inline bool isPlayingMedia(const QString &id, const QString &currentId, MediaPlaybackState state)
{
    return !id.isEmpty() && id == currentId && state == MediaPlaybackState::Playing;
}

/// 播放条按钮上的字（需求：播放/暂停**同一颗按钮**）。
inline QString buttonTextFor(const QString &id, const QString &currentId, MediaPlaybackState state)
{
    return isPlayingMedia(id, currentId, state) ? QStringLiteral("暂停") : QStringLiteral("播放");
}

inline QString playTooltip() { return QStringLiteral("播放这一段语音"); }
inline QString pauseTooltip() { return QStringLiteral("暂停这一段语音"); }

inline QString buttonTooltipFor(const QString &id, const QString &currentId,
                                MediaPlaybackState state)
{
    return isPlayingMedia(id, currentId, state) ? pauseTooltip() : playTooltip();
}

/// 进度滑块的取值：**只有当前那一条**有自己的位置，其余一律 0。
///
/// 其余行一律 0 是要紧的：把别人的位置画在自己身上，用户看到的是"没点它，它却像在放"。
/// 位置被夹在 `[0, rangeMax]` 里（`rangeMax` 就是滑块的最大值 = 时长；时长还没量出来时它是 0）
/// ——不夹的话模型里会留下一个越界的数，下一次"从滑块取值去定位"就照着它跳。
inline qint64 progressValueFor(const QString &id, const QString &currentId, qint64 positionMs,
                               qint64 rangeMax)
{
    if (id.isEmpty() || id != currentId) {
        return 0;
    }
    return qBound<qint64>(0, positionMs, qMax<qint64>(0, rangeMax));
}

/// 时长/位置文案（`"0:09"` / `"1:05"` / `"1:02:03"`，量不出来是 `"--:--"`）——
/// 与视频角标、播放窗是**同一份**（`formatMediaTime`）。
inline QString durationText(qint64 milliseconds)
{
    return formatMediaTime(milliseconds);
}

/// 播放条上那个标签（`"0:03 / 1:05"`，与视频播放窗同一种读法）。
///
/// 位置传什么就写什么（调用方已经用 `progressValueFor` 挑过"是不是当前那一条"）；`durationMs`
/// 为负 = 还没量出来 → 那一半是 `"--:--"`（不是 `0:00`：后者会被读成"它就是 0 秒"）。
inline QString positionText(qint64 positionMs, qint64 durationMs)
{
    return QStringLiteral("%1 / %2").arg(formatMediaTime(positionMs), formatMediaTime(durationMs));
}

/// 模型的**只读快照**：行控件、视频窗与探针读的就是它（一次拿齐，不会读到两次变化之间的半截状态）。
struct MediaPlaybackModel
{
    QString currentId;   // 现在装着的是哪一条（空 = 没有）；id = 那条媒体的**稳定身份**
    qint64 position = 0; // 当前那一条放到的位置（ms）；没有在响的那一条时恒为 0
    qint64 duration = -1; // 当前那一条的总长（ms）；**负数 = 还没量出来**（0 是真的 0 秒）
    MediaPlaybackState state = MediaPlaybackState::NoMedia;
    MediaKind kind = MediaKind::Audio;
    QString error; // 打不开 / 播放失败时的那句话（空 = 没出错）
};

/// 某一行**该长什么样**：按钮上的字与提示、时间标签、进度条的取值与范围、在不在放。
///
/// 它是纯函数（`presentationFor`：行进去、这几样出来），而且是那一行**唯一**的呈现口径——
/// 控件只负责把这几样摆上去。这样做有一个直接好处：探针报的"这一行现在什么样"与界面上画的
/// 是同一份计算，不会出现"探针说在放、画的是暂停"。
struct MediaPlaybackPresentation
{
    QString buttonText;
    QString tooltip;
    bool playing = false;
    qint64 progressValue = 0;
    qint64 progressMax = 0; // 滑块的最大值 = 时长（时长未知时是 0）
    qint64 durationMs = -1; // 负 = 还没量出来（时间标签那一半是 `--:--`）
};

/// `fileDurationMs` = **这一条音频文件有多长**（由调用方量好喂进来，见
/// `windows/MediaFacts.h`）。
///
/// 为什么要这个参数：播放器同一时刻只装着**一条**，所以只有它知道自己的时长；其余每一行都得
/// 从文件本身量（否则一屏语音里除了一条以外全写着 `--:--`，而需求那一格要的是"内联播放条：
/// 播放/暂停 + 进度 + **时长**"）。当前那一条一旦从解码器量到更准的值，就用解码器那个。
inline MediaPlaybackPresentation presentationFor(const QString &id, const MediaPlaybackModel &model,
                                                 qint64 fileDurationMs = -1)
{
    MediaPlaybackPresentation presentation;
    const bool active = !id.isEmpty() && id == model.currentId;
    const qint64 duration = active && model.duration > 0 ? model.duration : fileDurationMs;
    presentation.progressMax = qMax<qint64>(0, active ? duration : -1);
    presentation.progressValue =
        progressValueFor(id, model.currentId, model.position, presentation.progressMax);
    presentation.durationMs = duration;
    presentation.playing = isPlayingMedia(id, model.currentId, model.state);
    presentation.buttonText = buttonTextFor(id, model.currentId, model.state);
    presentation.tooltip = buttonTooltipFor(id, model.currentId, model.state);
    return presentation;
}

/// 两份呈现态是不是**画出来一模一样**。
///
/// 语音行用它决定"这一拍要不要重画"：位置回调每秒约十次，但只有**当前那一条**的
/// `progressValue` 会变；其余行的呈现态在整段播放里是常量。没有这条判断，每一行都会
/// 跟着每一次回调重做图标光栅化、样式表、时间文案与整行重绘（见 `VoicePlayerRow::render`）。
inline bool samePresentation(const MediaPlaybackPresentation &left,
                             const MediaPlaybackPresentation &right)
{
    return left.playing == right.playing && left.progressValue == right.progressValue
           && left.progressMax == right.progressMax && left.durationMs == right.durationMs
           && left.buttonText == right.buttonText && left.tooltip == right.tooltip;
}

/// 媒体播放的**后端**（真的开解码器的那一层）。
///
/// 它**不持有状态**："在不在放 / 放到哪了 / 有多长"由它通过回调报给模型（模型是唯一的事实源
/// ——两边各存一份就会出现"后端说在放、界面画成暂停"）。
///
/// 所有回调的第一个参数都是 **id**（装上那一条的身份）：换文件时旧那一条的收尾事件会**晚到**
/// （实测：`stop()` 或换 `source` 之后还会来一拍 `positionChanged`），模型据此把它们丢掉。
class MediaBackend
{
public:
    virtual ~MediaBackend() = default;

    /// 装上一条媒体（`id` = 稳定身份，`path` = 磁盘上的绝对位置，`kind` = 音频/视频）。
    /// 装好之后模型另调 `play()`。视频时模型会先调 `setVideoHost()`。
    virtual void load(const QString &id, const QString &path, MediaKind kind) = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    /// 停下并**清 source**（决定票 04 第 4 条：让 codec context 与硬件表面一起释放）。
    virtual void stop() = 0;
    /// 定位到 `positionMs`（拖动进度）。**它不该改变"在不在放"**（真后端里 `setPosition`
    /// 会把状态推到暂停，那一步由模型补回来，见 `MediaPlayback::seek`）。
    virtual void seek(qint64 positionMs) = 0;
    /// 此刻是不是真的在放。模型用它对齐自己那份状态（`setBackend` 与第一次按需建后端时各问一次）。
    virtual bool isPlaying() const = 0;

    /// 画面宿主出口（决定票 04 第 2 条）：视频时把解码器的 display output 挂到这块
    /// `QVideoWidget`；`nullptr` = 摘掉。音频后端可以什么也不做。
    virtual void setVideoHost(QVideoWidget *host) { Q_UNUSED(host); }
    /// 画面出口的另一档：分析板把视频画成场景里的 `QGraphicsVideoItem`（可以随板缩放，
    /// 控件也能用带 alpha 的 QGraphicsItem 压在画面上，做出真正的 H5 覆盖层）。
    virtual void setVideoItem(QGraphicsVideoItem *item) { Q_UNUSED(item); }

    virtual void setVolume(double volume) { Q_UNUSED(volume); }
    virtual double volume() const { return 0.8; }

    std::function<void(const QString &id, MediaPlaybackState state)> onState;
    std::function<void(const QString &id, qint64 durationMs)> onDuration;
    std::function<void(const QString &id, qint64 positionMs)> onPosition;
    std::function<void(const QString &id, const QString &message)> onError;
};

/// "现在在响的是谁"——**唯一那一处**（票 10 的最后一条验收：它可被测试或探针问出来）。
///
/// 生命周期：**应用级**（`AppContext::playback`），第一次真要播时建后端。行控件/窗口来去、
/// 列表整批重建都不影响它；它自己持有后端，所以"行都退役了还在放"是正确的。
class MediaPlayback : public QObject
{
    Q_OBJECT

public:
    explicit MediaPlayback(QObject *parent = nullptr) : QObject(parent)
    {
        updateBackendCallbacks();
    }

    /// 唯一解码名额（`AppContext` 持有并同时交给抽帧 loader）。可为空（单测/无抽帧）。
    void setDecodeGate(std::shared_ptr<MediaDecodeGate> gate) { m_gate = std::move(gate); }

    /// 装上有声音的后端（测试装假的；应用第一次真要播时用工厂建）。
    void setBackend(std::unique_ptr<MediaBackend> backend)
    {
        releaseVideoGate();
        m_backendFactory = nullptr;
        m_backend = std::move(backend);
        if (m_backend != nullptr) {
            m_backend->setVolume(m_volume);
        }
        m_state = m_backend != nullptr && m_backend->isPlaying() ? MediaPlaybackState::Playing
                                                                 : MediaPlaybackState::NoMedia;
        updateBackendCallbacks();
        announce();
    }

    /// 装上后端的**工厂**（应用启动时调一次；测试仍用 `setBackend` 直接装假后端）。
    ///
    /// 工厂**不是**后端：这里不建任何东西，第一次真的要放某一条时才调它（ADR-0082）。
    void setBackendFactory(std::function<std::unique_ptr<MediaBackend>()> factory)
    {
        m_backendFactory = std::move(factory);
    }

    /// 音量（视频窗与语音共用同一个后端，所以只有一个口径）。默认 0.8。
    void setVolume(double volume)
    {
        m_volume = qBound(0.0, volume, 1.0);
        if (m_backend != nullptr) {
            m_backend->setVolume(m_volume);
        }
    }
    double volume() const { return m_volume; }

    /// "点这一条"：没在响的 → 装上并**从头开始放**；正在响的 → 暂停 / 接着放（**不重新 load**）。
    ///
    /// 换一条之前先把前一条 `stop()`：只 load 新的、不叫停旧的在部分后端上会变成两条一起响
    /// （而"同一时间只有一条在响"正是这一票的验收）。换一条也**清旧 source**。
    ///
    /// `durationHintMs`：这一行已经从容器头量到的时长（`>=0` 时不再 probe）；`-1` = 不知道。
    void toggle(const MediaPlaybackOwner *owner, const QString &id, const QString &path,
                MediaKind kind = MediaKind::Audio, qint64 durationHintMs = -1)
    {
        if (id.isEmpty() || ensureBackend() == nullptr) {
            return;
        }
        if (isCurrent(id)) {
            if (m_state == MediaPlaybackState::Playing) {
                m_backend->pause();
            } else {
                m_backend->play();
            }
            return;
        }
        start(owner, id, path, kind, durationHintMs);
    }

    /// 从别处**请求播放**这一条（视频窗打开就播走这里）：同一条已经在响时不再从头 load，
    /// 只把 owner 与画面宿主接到这一扇窗（两个窗看同一个文件时由 07 的后续票细化）。
    void play(const MediaPlaybackOwner *owner, const QString &id, const QString &path,
              MediaKind kind, qint64 durationHintMs = -1)
    {
        if (id.isEmpty() || ensureBackend() == nullptr) {
            return;
        }
        if (isCurrent(id)) {
            m_owner = owner;
            if (m_state != MediaPlaybackState::Playing) {
                m_backend->play();
            }
            return;
        }
        start(owner, id, path, kind, durationHintMs);
    }

    /// 拖动进度：定位到 `positionMs`。**没在响的那一条**忽略（模型里只有一个后端，
    /// 照着别的路径定位会把它拖走）。
    ///
    /// 定位之后把"在放"补回来：`QMediaPlayer::setPosition()` 会把状态推到暂停（实测），
    /// 于是"拖了进度就静音了"——而"拖到哪就从哪播"是这一票的验收。
    void seek(const QString &id, qint64 positionMs)
    {
        if (m_backend == nullptr || id.isEmpty() || id != m_currentId) {
            return;
        }
        const bool wasPlaying = m_state == MediaPlaybackState::Playing;
        m_resumePendingMs = -1; // 用户自己定位了：不再压着换条续播那一拍
        m_backend->seek(positionMs);
        // 位置在模型里**立刻**对上：后端报回来的那一拍可能晚于这一帧的绘制
        // （探针在拖动之后同拍读位置，读到的该是拖到的那个地方）。
        m_position = qMax<qint64>(0, positionMs);
        rememberPosition();
        if (wasPlaying) {
            m_backend->play();
        }
        announce();
    }

    /// 停掉并放下这一条（换数据目录 / 关窗口 / 这一条被删掉时调）：后端真的被叫停，
    /// **source 清掉**，模型回到 `NoMedia`。
    void stop()
    {
        if (m_backend != nullptr) {
            if (m_kind == MediaKind::Video) {
                m_backend->setVideoHost(nullptr); // 先摘画面出口，再清 source
            }
            m_backend->stop();
        }
        releaseVideoGate();
        // 显式停止（关窗 / Esc / 关闭播放）不保留续播点：下一次点它是"重新开始"。
        // **切换**走 `start()`，它在换条之前把位置记进 `m_positions`，所以不受影响。
        m_positions.remove(m_currentId);
        m_currentId.clear();
        m_owner = nullptr;
        m_kind = MediaKind::Audio;
        // 后端已经 stop 并摘掉出口；模型这边也把裸指针清掉，宿主控件/场景 item 随后
        // 可能被销毁，不能留一个指向已析构 item 的指针给下一次 `start()`。
        m_videoHost = nullptr;
        m_videoItem = nullptr;
        m_state = MediaPlaybackState::NoMedia;
        m_position = 0;
        m_duration = -1;
        m_resumePendingMs = -1;
        m_error.clear();
        m_sourceCleared = true;
        announce();
    }

    /// 没有任何一条在响时，把后端对象也放掉（`QMediaPlayer` + `QAudioOutput` 约 25 MB）。
    ///
    /// 应用级模型仍留在这里，下一次真正要播时由工厂重建。时间线播放窗关掉后本来就会
    /// 回到基线；分析板关板时也要把这一份还掉，不能让“播过视频”的进程一直挂着后端。
    /// 只在该模型确实空闲时调用，别的窗还在放时什么也不做。
    void releaseBackendIfIdle()
    {
        if (m_currentId.isEmpty() && m_state == MediaPlaybackState::NoMedia) {
            releaseVideoGate();
            m_backend.reset();
        }
    }

    /// 关窗时调：**只有起播的那扇窗**才停。别的窗关掉不影响播放（决定票 07 第 4 条）。
    void stopIfOwner(const MediaPlaybackOwner *owner)
    {
        if (owner == nullptr || m_owner != owner) {
            return;
        }
        stop();
    }

    /// 这一条**还在数据里吗**（`reload()` 里用）：当前在响的那一条被删掉 / 换了记录时就停下。
    ///
    /// 只有 **owner 窗**有权判——应用级模型只有一份，非 owner 窗的 reload 不该去停
    /// 另一扇窗正在放的东西（比如时间线 reload 时把独立视频窗的视频停掉）。
    void dropIfNotIn(const MediaPlaybackOwner *owner,
                     const std::function<bool(const QString &id)> &stillReferenced)
    {
        if (m_currentId.isEmpty()) {
            return;
        }
        if (owner != nullptr && m_owner != owner) {
            return;
        }
        if (!stillReferenced(m_currentId)) {
            stop();
        }
    }

    /// 视频画面宿主（`VideoPlayerWindow` / 05 的板内浮层）。模型**不持有像素**，只把出口
    /// 转给后端；停播时摘要已在 `stop()` 里做。
    void attachVideoHost(QVideoWidget *host)
    {
        m_videoHost = host;
        m_videoItem = nullptr;
        if (m_backend != nullptr && m_kind == MediaKind::Video && !m_currentId.isEmpty()
            && m_state != MediaPlaybackState::NoMedia) {
            m_backend->setVideoHost(host);
        }
    }

    /// 宿主窗口关闭：只摘自己那一个（别的宿主已经接手时不动）。
    void detachVideoHost(QVideoWidget *host)
    {
        if (m_videoHost != host) {
            return;
        }
        m_videoHost = nullptr;
        if (m_backend != nullptr && m_kind == MediaKind::Video) {
            m_backend->setVideoHost(nullptr);
        }
    }

    /// 分析板的场景画面出口（与 `attachVideoHost` 同一件事，出口是 `QGraphicsVideoItem`）。
    /// 同时只能有一个出口：挂 item 时清掉 widget，反过来源一样。
    void attachVideoItem(QGraphicsVideoItem *item)
    {
        m_videoItem = item;
        m_videoHost = nullptr;
        if (m_backend != nullptr && m_kind == MediaKind::Video && !m_currentId.isEmpty()
            && m_state != MediaPlaybackState::NoMedia) {
            m_backend->setVideoItem(item);
        }
    }

    void detachVideoItem(QGraphicsVideoItem *item)
    {
        if (m_videoItem != item) {
            return;
        }
        m_videoItem = nullptr;
        if (m_backend != nullptr && m_kind == MediaKind::Video) {
            m_backend->setVideoItem(nullptr);
        }
    }

    QString currentId() const { return m_currentId; }
    qint64 position() const { return m_position; }
    /// 这一条记下的续播点（`-1` = 没有）：探针/测试核对"换条之前真的记下了"。
    qint64 rememberedPosition(const QString &id) const { return m_positions.value(id, -1); }
    qint64 duration() const { return m_duration; }
    MediaPlaybackState state() const { return m_state; }
    MediaKind kind() const { return m_kind; }
    QString error() const { return m_error; }
    const MediaPlaybackOwner *owner() const { return m_owner; }
    bool isPlaying(const QString &id) const { return isPlayingMedia(id, m_currentId, m_state); }

    /// 探针（票 07）：上一次 `stop()` / 换条之后 source 真的清了没有。模型自己记这一笔，
    /// 不去问后端（`MediaBackend` 没有读 source 的口子，而验收要的是"停播这一条路径跑了"）。
    bool sourceCleared() const { return m_sourceCleared; }

    /// 当前画面出口挂在哪块宿主上（测试 / 探针）：`nullptr` = 已经摘掉。
    /// 板内视频用它判断"筛掉再恢复"时是否还需要重新 `attachVideoHost`。
    QVideoWidget *videoHost() const { return m_videoHost; }

    /// 行控件、视频窗与探针读的那一份（只读）。
    MediaPlaybackModel snapshot() const
    {
        MediaPlaybackModel model;
        model.currentId = m_currentId;
        model.position = m_position;
        model.duration = m_duration;
        model.state = m_state;
        model.kind = m_kind;
        model.error = m_error;
        return model;
    }

signals:
    /// 任何一处状态变了就发一次（位置在走时每来一拍发一次）：视图按它刷新。
    ///
    /// 不用 `Q_PROPERTY` + 逐字段信号，是因为视图要的永远是**整份**状态
    /// （按钮的字 + 进度 + 时长 + 高亮四样必须一次对齐），逐字段发反而允许"只更了一半"的中间态。
    void changed();

private:
    bool isCurrent(const QString &id) const
    {
        return m_currentId == id && m_state != MediaPlaybackState::NoMedia
            && m_state != MediaPlaybackState::Stopped;
    }

    /// 换到 `id` 这一条：先停旧的（清 source），位置归零，时长用调用方给的那一份或容器头。
    void start(const MediaPlaybackOwner *owner, const QString &id, const QString &path,
               MediaKind kind, qint64 durationHintMs)
    {
        // 换条之前把**旧那一条**放到哪了记下来：切回来时从那里接着放，而不是从头开始。
        rememberPosition();
        // 旧那一条停止时的收尾事件（尤其 `setSource({})` 带出的 positionChanged(0)）
        // 会带着旧 id 在 `m_currentId` 还没切过去时到达；不清掉会把刚记下的续播点抹成 0。
        m_switching = true;
        m_backend->stop(); // 清旧 source：视频的解码器/硬件表面在这里归还
        releaseVideoGate();
        resetFor(id, path, durationHintMs);
        m_switching = false;
        m_owner = owner;
        m_kind = kind;
        m_state = MediaPlaybackState::Loading;
        m_sourceCleared = false;
        if (kind == MediaKind::Video) {
            // 画面出口先挂好再 load（QMediaPlayer 的 display output 与 source 的顺序无关，
            // 但先挂上可以让首帧直接落到宿主上）。分析板用场景 item，独立播放窗用 QVideoWidget。
            if (m_videoItem != nullptr) {
                m_backend->setVideoItem(m_videoItem);
            } else {
                m_backend->setVideoHost(m_videoHost);
            }
            acquireVideoGate();
        } else {
            m_backend->setVideoHost(nullptr);
            m_backend->setVideoItem(nullptr);
        }
        m_backend->load(id, path, kind);
        // 这一条以前停在哪儿，就先把它摆回那里再放。后端若还在 loading，会把这一次
        // 定位挂起来、等 mediaStatus 到 Loaded/Buffered 时再落到解码器上。
        if (m_position > 0) {
            m_backend->seek(m_position);
        }
        announce();
        m_backend->play();
    }

    /// 摆好这一条的位置、时长**先从容器头量一遍**（见 `windows/MediaFacts.h`）。
    ///
    /// 先量一遍的用处不是"省一次解码"而是**稳定**：解码器报时长要等媒体加载完（几十到几百毫秒），
    /// 而那一行从挂上到报出时长之间会写着 `--:--`——探针在真机上抓到的正是这个空窗。
    /// 行控件已经量过的那一份经 `durationHintMs` 传进来，于是点播放不再读第二次。
    void resetFor(const QString &id, const QString &path, qint64 durationHintMs)
    {
        m_currentId = id;
        m_duration = durationHintMs >= 0 ? durationHintMs : media_facts::probeDurationMs(path);
        // 切回这一条时从上次停下的地方接着放（同一次运行内）。**不拿这里的时长做
        // "是不是已经到末尾"的判断**：这一拍拿到的是容器头的粗读，可能比真实时长短
        // （实测有的 WAV 6 秒被读成 0.7 秒），会把有效的续播点误判成"播完了"。
        // 末尾由后端 `EndOfMedia` 明确报成 0，`rememberPosition()` 会删掉那一条。
        const qint64 resume = qMax<qint64>(0, m_positions.value(id, 0));
        m_position = resume;
        m_resumePendingMs = resume > 0 ? resume : -1;
        m_error.clear();
    }

    /// 把当前这一条的位置记进"续播点"。只记**真的停在中途**的位置：
    /// 0 与已经到末尾的那一拍都不记（回到末尾时点播放应当从头放）。
    void rememberPosition()
    {
        if (m_currentId.isEmpty()) {
            return;
        }
        if (m_state == MediaPlaybackState::NoMedia || m_state == MediaPlaybackState::Stopped) {
            m_positions.remove(m_currentId);
            return;
        }
        const qint64 position = qMax<qint64>(0, m_position);
        // 只由**位置本身**判断：末尾那一拍由后端明确报成 0（`EndOfMedia`），不拿时长算
        // ——容器头的粗读可能短得离谱（实测 6 秒 WAV 读成 0.7 秒），会把中途位置误删。
        if (position <= 0) {
            m_positions.remove(m_currentId);
            return;
        }
        m_positions.insert(m_currentId, position);
    }

    void announce() { emit changed(); }

    void acquireVideoGate()
    {
        if (m_gate != nullptr && !m_videoGateActive) {
            m_gate->setPlaybackActive(true);
            m_videoGateActive = true;
        }
    }

    void releaseVideoGate()
    {
        if (m_gate != nullptr && m_videoGateActive) {
            m_gate->setPlaybackActive(false);
            m_videoGateActive = false;
        }
    }

    /// 第一次真的要放某一条时才建后端（来源 = `setBackendFactory`）。
    ///
    /// **建不出来返回 nullptr**：模型保持“没有在响的那一条”，不假装在放，也不崩
    /// （`aFactoryThatYieldsNothingLeavesTheModelIdle`）。已经有后端时原样返回。
    MediaBackend *ensureBackend()
    {
        if (m_backend != nullptr) {
            return m_backend.get();
        }
        if (!m_backendFactory) {
            return nullptr;
        }
        m_backend = m_backendFactory();
        if (m_backend == nullptr) {
            return nullptr;
        }
        // 与 `setBackend` 同一口径：模型只认后端报上来的事实（正常新建的后端是“没在放”；
        // 工厂也可能交回一个已经装好/在放的实例）。
        m_backend->setVolume(m_volume);
        m_state = m_backend->isPlaying() ? MediaPlaybackState::Playing
                                         : MediaPlaybackState::NoMedia;
        updateBackendCallbacks();
        return m_backend.get();
    }

    void updateBackendCallbacks()
    {
        if (m_backend == nullptr) {
            return;
        }
        m_backend->onState = [this](const QString &id, MediaPlaybackState state) {
            if (m_switching || id != m_currentId) {
                return; // 换文件时旧那一条的收尾事件：丢掉
            }
            m_state = state;
            announce();
        };
        m_backend->onDuration = [this](const QString &id, qint64 durationMs) {
            if (m_switching || id != m_currentId) {
                return;
            }
            m_duration = durationMs;
            announce();
        };
        m_backend->onPosition = [this](const QString &id, qint64 positionMs) {
            if (m_switching || id != m_currentId) {
                return;
            }
            const qint64 position = qMax<qint64>(0, positionMs);
            // 换条续播：定位落下之前解码器会先报一拍 0（加载期）。丢掉它，
            // 否则界面上的进度会先跳回 0 再跳回续播点。
            if (m_resumePendingMs > 0) {
                if (position + 250 < m_resumePendingMs) {
                    return;
                }
                m_resumePendingMs = -1;
            }
            m_position = position;
            rememberPosition();
            announce();
        };
        m_backend->onError = [this](const QString &id, const QString &message) {
            if (m_switching || id != m_currentId) {
                return;
            }
            releaseVideoGate(); // 打不开的视频不占着解码名额
            m_resumePendingMs = -1;
            m_state = MediaPlaybackState::Stopped;
            m_error = QStringLiteral("播放失败：%1").arg(message);
            announce();
        };
    }

    std::unique_ptr<MediaBackend> m_backend;
    /// 后端的**按需**来源（`setBackendFactory`）：第一次要放某一条时才调（ADR-0082）。
    /// `setBackend` 装的是现成对象，会把这一份清掉。
    std::function<std::unique_ptr<MediaBackend>()> m_backendFactory;
    std::shared_ptr<MediaDecodeGate> m_gate;
    bool m_videoGateActive = false;
    QString m_currentId;
    const MediaPlaybackOwner *m_owner = nullptr;
    MediaKind m_kind = MediaKind::Audio;
    qint64 m_position = 0;
    qint64 m_duration = -1;
    /// 每条媒体**上一次停下的位置**（id = 绝对路径；只在这一次运行内有效）。
    /// 切换语音/视频时旧那一条先记在这里，切回来从它接着放；显式 `stop()` 会清掉。
    QHash<QString, qint64> m_positions;
    /// 换条续播的定位还没落到解码器上时，先压住加载期那一拍 0（`<0` = 没有挂起的续播）。
    qint64 m_resumePendingMs = -1;
    /// `start()` 正在换条：旧后端停止时带出的状态/位置/时长一律丢掉（它们会在
    /// `m_currentId` 还没切过去时冒充"当前这一条"的事件）。
    bool m_switching = false;
    MediaPlaybackState m_state = MediaPlaybackState::NoMedia;
    QString m_error;
    bool m_sourceCleared = true;
    double m_volume = 0.8;
    QVideoWidget *m_videoHost = nullptr;
    QGraphicsVideoItem *m_videoItem = nullptr;
};

} // namespace media_playback
} // namespace jiwei
