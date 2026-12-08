// **生产缩略图的来源**：Windows Shell 的进程外缩略图（实现票 13 / 研究票 12）。
//
// 为什么换掉 `grabVideoThumbnail`：进程内 QtMultimedia 抽一帧的媒体栈成本是**进程级**的
// （关板后 +90 软 / +190 硬 MB，见票 10），对象释放后也还不回来。Shell 的缩略图由系统的
// `dllhost.exe`（`Thumbnail Cache Class Factory for Out of Proc Server`）解码，本进程只做
// 一次 COM 调用、拿一张 360px 位图，private 峰值 +3.6～+8.1 MB，返回后基本归零。
//
// 口径（研究票 12 的施工结论）：
//   - `SHCreateItemFromParsingName` + `IShellItemImageFactory::GetImage(SIZE{360,360},
//     THUMBNAILONLY | RESIZETOFIT)`。**不带 `BIGGERSIZEOK`**（会返回 1280×720 原图），
//     也不带图标回落（`audio` / 坏文件会拿到系统图标，产品自己画“图标 + 时长”）。
//   - 在**抽帧线程**上 `CoInitializeEx(MTA)`；`RPC_E_CHANGED_MODE` 就沿用已有套间。
//     `IShellItemImageFactory` 不是 agile 接口：在哪条线程创建就在哪条线程 `GetImage`，
//     不跨线程传。
//   - 时长先走 `MediaFacts`（只读容器头，WAV / MP4 家族）；读不出来时向 Shell 的属性系统要
//     `System.Media.Duration`（mkv / avi / webm…）——同样在进程外，不加载 Qt 解码器。
//     Shell 只给图与元数据，没有位置控制，也不要求首帧。
//   - Shell 失败（包括纯黑/纯色）一律 `SkipReason::Failed` → 卡片回落“图标 + 时长”。
//     **不做进程内兜底**：那会把票 10 的进程级成本请回来。
//   - 不占 `MediaDecodeGate`：它不在本进程解码，播放期间也可以出图（见 `main.cpp` 的装配）。
#pragma once

#include "windows/video_thumbs.h"

#include <QImage>
#include <QString>

namespace jiwei
{
namespace shell_thumbs
{

/// 请求的位图边长（180 逻辑像素 × 2 倍屏）。与 `VideoThumbnailMemo::kThumbnailMaxSide`
/// 同一个数：备忘不会再缩，也不会放大。
constexpr int kRequestPixels = 360;

/// 一次 Shell 取图的结果 + 探针用的诊断字段。
struct Result
{
    /// 交回卡片/备忘的那一份：`frame` 为空 = 失败（图标 + 时长）。
    video_thumbs::VideoThumbnail thumbnail;

    /// `SHCreateItemFromParsingName` 的 HRESULT（没走到那一步时为 0）。
    long createHr = 0;
    /// `GetImage` 的 HRESULT（没走到那一步时为 0）。
    long getImageHr = 0;
    /// 两段的耗时（ms）；-1 = 没走到那一步。
    qint64 createMs = -1;
    qint64 getImageMs = -1;
    /// Shell 返回的位图尺寸（`GetObject`），失败时 0。
    int bitmapWidth = 0;
    int bitmapHeight = 0;
    /// 拿到了图，但近黑/近白且几乎没有起伏，已按失败处理。
    bool nearBlack = false;
};

/// 取一张缩略图 + 诊断。**只能在已经 `CoInitializeEx` 过的线程上调用**（本函数自己会
/// 尝试初始化 MTA，已有套间时沿用）。
Result grabShellThumbnailDetailed(const QString &absolutePath);

/// 生产路径用的窄形态：只要 `VideoThumbnail`。挂到 `VideoThumbnailMemo` 的 `Decoder` 上。
video_thumbs::VideoThumbnail grabShellThumbnail(const QString &absolutePath);

} // namespace shell_thumbs
} // namespace jiwei
