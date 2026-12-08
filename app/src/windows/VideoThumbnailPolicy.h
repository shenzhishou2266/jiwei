// 视频抽帧的**唯一闸门**（纯口径）：只按容器头报出的像素数决定"抽不抽"。
//
// 口径来自决定票 03（2026-10-29）：**只按像素、上限 1080p**。
//   - 文件多大与"解一帧要多少内存"无关：84 MB 的 1080p 录屏只值 ~1 秒、~+170 MB，
//     以前被 64 MB 的文件大小闸门整档挡掉（票 02 的验收夹具就是它）。
//   - 4K / 3200×2000 这类超上限的录屏回落成**图标 + 时长**：这是为了把峰值压在
//     ~+170 MB，而不是 4K 外推的 ~+400 MB；它们仍然可以正常播放（播放不走这条闸门）。
//
// **闸门只有一处**：`video_thumbs::grabVideoThumbnail` 内部（抽帧线程上）读容器头再判。
// 调用点（时间线卡片 / 分析板卡）不再各判一次——否则同一个视频在两个窗口会得到两种结论。
//
// 读不出 `displaySize`（mkv / avi / webm / 无视频轨）→ **放行**，由解码器自己去试；
// 试不出来就按失败记录（本次会话只试一次，见 `VideoThumbnailMemo`）。
#pragma once

#include <QSize>
#include <QtGlobal>

namespace jiwei
{
namespace video_thumbnail_policy
{

/// 唯一的上限：1920×1080 = 2,073,600 像素。恰好这一档放行，超过一像素也跳过
/// （判断用的是 `width * height > kMaxPixels`，不是"宽或高"）。
constexpr qint64 kMaxPixels = 1920LL * 1080;

/// 容器头显示尺寸 → 值不值得解一帧。**尺寸无效 = 放行**（让解码器自己试）。
inline bool worthDecoding(const QSize &displaySize)
{
    if (displaySize.width() <= 0 || displaySize.height() <= 0) {
        return true;
    }
    return qint64(displaySize.width()) * qint64(displaySize.height()) <= kMaxPixels;
}

} // namespace video_thumbnail_policy
} // namespace jiwei
