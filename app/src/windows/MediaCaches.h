// **应用级媒体缓存**（P1-6 第二半）：多个窗口共用同一份图片 / 视频 / 容器头备忘。
//
// 为什么需要它：三份备忘原本各自住在 `TimelineWindow`（`m_imageThumbs` / `m_videoThumbs` /
// `m_mediaFacts`）与 `QuickTimelineInputWindow` 里。同一个附件被两个窗口打开时，同一张图会
// 被读两次文件头、同一个视频容器头会被读两次，缓存也各留一份（实测多一个同目标时间线窗约
// **+7.4 MB private**，见 ADR-0060 的对照档）。
//
// **寿命用 `shared_ptr` 租约，而不是应用级常驻**：`MediaCacheStore` 只持有 `weak_ptr`；
// 窗口构造时 `acquire()` 拿一份租约，关窗时租约随窗口释放。最后一个租约消失时 `MediaCaches`
// 析构，缓存真的内存回收——于是 `--debug-timeline-mem` 的 `afterClose`（关窗后 private 下降）
// 仍然成立。下一个窗口再打开会拿到一份新的空缓存，而不是把上一次会话的位图常驻到进程退出。
//
// **线程**：这些缓存只在 GUI 线程用（建卡、绘制、探针），不做锁——与它们原来住在窗口里时
// 的调用面完全相同。若将来有后台线程读，先在这里加锁/线程断言，不要靠"反正只有主线程"。
#pragma once

#include "windows/ImageThumbnailMemo.h"
#include "windows/MediaBudget.h"
#include "windows/MediaDecodeGate.h"
#include "windows/MediaFactsMemo.h"
#include "windows/VideoThumbnailMemo.h"

#include <QtGlobal>

#include <memory>
#include <utility>

namespace jiwei
{

struct MediaCaches
{
    using Decoder = VideoThumbnailMemo::Decoder;

    /// **一份租约一个总预算**（ADR-0087）：图片位图、视频缩略图、容器头事实都从这本账里借。
    /// 48 MB 的来由见 `MediaBudget.h`（= 旧的单份图片上限；总上界 96 MB → 48 MB）。
    static constexpr qsizetype kMaxBytes = MediaBudget::kDefaultMaxBytes;

    /// 标识这一份租约（探针用：两个窗口报同一个 id = 真的共用同一份缓存）。
    const quint64 id;

    /// **总账**：三份备忘共用。声明在它们之前（先构造账本，指针才有效）。
    MediaBudget budget;

    ImageThumbnailMemo images;
    VideoThumbnailMemo videos;
    media_facts::MediaFactsMemo facts;

    /// 真解码器由**应用装配**注入（`main.cpp` 传 `&shell_thumbs::grabShellThumbnail`）；
    /// 单测可以传空，于是本头文件不必链 QtMultimedia / Shell，也不会在构造时抽帧。
    ///
    /// `maxBytes` 只给单测把账本压小（不必真塞 48 MB）；应用一律用默认值。
    /// `gate` 是唯一解码名额（决定票 07）：播放视频期间**进程内**抽帧在它上面等。
    /// `thumbnailOccupiesDecodeGate` 只有遗留的进程内解码器为真；Shell 源为假（08 修订）：
    /// 它不在本进程解码，播放期间也可以出图。
    explicit MediaCaches(Decoder decode = {}, qsizetype maxBytes = kMaxBytes,
                         std::shared_ptr<media_playback::MediaDecodeGate> gate = {},
                         bool thumbnailOccupiesDecodeGate = true)
        : id(++s_nextId)
        , budget(maxBytes)
        , images(&budget)
        , videos(std::move(decode), &budget, std::move(gate), thumbnailOccupiesDecodeGate)
        , facts(&budget, media_facts::probeAccounting())
    {
    }

    /// 媒体缓存此刻一共占了多少字节（≤ `maxBytes()`）——**一个总账**的答案。
    qsizetype usedBytes() const { return budget.usedBytes(); }
    qsizetype maxBytes() const { return budget.maxBytes(); }

private:
    inline static quint64 s_nextId = 0;
};

/// 应用上下文里的那一格：按需创建一份 `MediaCaches`，所有窗口共用；最后一个持有者释放后
/// 自动销毁（`weak_ptr` 不延长寿命）。
class MediaCacheStore
{
public:
    using Decoder = MediaCaches::Decoder;

    explicit MediaCacheStore(Decoder decode = {},
                             std::shared_ptr<media_playback::MediaDecodeGate> gate = {})
        : m_decode(std::move(decode))
        , m_gate(std::move(gate))
    {
    }

    /// 应用在**任何窗口 acquire 之前**注入真解码器（`main.cpp` 装
    /// `&shell_thumbs::grabShellThumbnail`）。测试/纯数据路径不装，缓存也仍可创建。
    /// 已经 acquire 出去的缓存不会被改写——它已经拿着旧 decoder 了，所以只在启动时调。
    ///
    /// `occupiesDecodeGate` 随解码器一起定：Shell 源不占名额（false），遗留的进程内
    /// `grabVideoThumbnail` 占（默认 true）。两者必须成对，否则会得到"Shell 在等播放"
    /// 或"进程内解码与播放叠加"之一。
    void setDecoder(Decoder decode, bool occupiesDecodeGate = true)
    {
        m_decode = std::move(decode);
        m_thumbnailOccupiesDecodeGate = occupiesDecodeGate;
    }

    /// 拿一份租约。当前已有人持有 → 返回同一份；没人持有 → 建一份新的。
    std::shared_ptr<MediaCaches> acquire()
    {
        if (auto existing = m_current.lock()) {
            return existing;
        }
        auto created = std::make_shared<MediaCaches>(m_decode, MediaCaches::kMaxBytes, m_gate,
                                                     m_thumbnailOccupiesDecodeGate);
        m_current = created;
        return created;
    }

    /// 此刻是否还有窗口拿着（探针/单测用；不改变寿命）。
    bool alive() const { return !m_current.expired(); }

private:
    Decoder m_decode;
    std::shared_ptr<media_playback::MediaDecodeGate> m_gate;
    /// 见 `setDecoder`：Shell 源不占进程内解码名额。
    bool m_thumbnailOccupiesDecodeGate = true;
    std::weak_ptr<MediaCaches> m_current;
};

} // namespace jiwei
