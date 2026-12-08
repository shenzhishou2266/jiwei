// 视频的"时长 + 一帧缩略图"：卡片上那两样东西的**类型与回落口径**。
//
// 对应规格《时间线多种附件》第 16 条：**视频在导入时抽一帧**做缩略图，抽不出来时回落成
// "图标 + 时长"，**不阻塞挂载**。
//
// **生产路径已经不走本文件的 `grabVideoThumbnail`**（实现票 13）：卡片 / 编辑卡 / 待存预览 /
// 添加面板的帧来自 `windows/ShellThumbnailProvider.{h,cpp}`（Windows Shell，进程外解码）。
// 这里保留的进程内 Qt 解码器只服务**遗留探针/单测**：`--probe-video-thumb`、策略测试与
// 一些对照实验。生产路径的进程内 Qt 解码数必须是 0（票 10 的进程级媒体栈成本）。
//
// **卡片的那条路是异步的**（ADR-0084）：帧在一条专门的抽帧线程上取，UI 线程只发请求、
// 收回调。卡片第一次绘制只画"图标 + 时长"（时长来自容器头），帧回来时由回调让那一格
// `update()`。三处渲染点（卡片、编辑卡、待存预览）与添加/拖入都**不在 UI 线程取帧**。
//
// **遗留进程内解码的安全阀**（决定票 03，已被 12/13 收窄）：`grabVideoThumbnail` 内部先
// `probeFacts`，容器头像素数超过 1920×1080 就直接返回 `SkipReason::OverPixels`（连
// `QMediaPlayer` 都不建）。**生产 Shell 路径不再用这个闸门**：4K / 1440p 由 Shell 试着出图，
// 失败才回落图标 + 时长。
//
// 抽哪一帧（仅遗留路径）：**取时长的 10%，上限 3 秒**。取到黑帧时再换一个位置并重新定位
// （见 .cpp 的 `isNearBlack`），等不到就回落。Shell 没有位置控制，用系统挑的帧。
//
// 抽帧时序（遗留路径，决定票 03 / 研究票 01）：**装好 → `pause()` → `setPosition()` →
// 等一帧**。探针 `--probe-video-thumb` 报 `frames=` 用来确认"真的只出一帧"。
#pragma once

#include <QImage>
#include <QString>

#include <functional>

namespace jiwei
{
namespace video_thumbs
{

/// 抽帧结果的三档（探针口径，见决定票 03）：`ok` 出帧；`overPixels` 容器头像素数超上限，
/// 连解码器都没建（**只属于遗留的进程内路径**，生产 Shell 已不用像素闸门）；
/// `failed` 没拿到帧（损坏 / 只有音轨 / 超时 / Shell 失败 / Shell 给了纯色）。
/// **界面不靠它区分**——卡片上 overPixels 与 failed 都回落成"图标 + 时长"。
enum class SkipReason
{
    Ok,
    OverPixels,
    Failed,
};

/// 探针报告里那个字符串（`ok` / `overPixels` / `failed`）。
inline QString skipReasonText(SkipReason reason)
{
    switch (reason) {
    case SkipReason::OverPixels:
        return QStringLiteral("overPixels");
    case SkipReason::Failed:
        return QStringLiteral("failed");
    case SkipReason::Ok:
        break;
    }
    return QStringLiteral("ok");
}

/// 一个视频的缩略信息。`frame` 为空 = **没有抽到帧**（这时卡片回落成"图标 + 时长"，
/// 挂载照样成功——"抽不出帧"不是错误，是一种呈现）。
struct VideoThumbnail
{
    QImage frame;
    /// 毫秒；-1 = 未知（解码器还没报出来，或这个文件根本不是视频）。
    qint64 durationMs = -1;
    /// 没抽到帧时的原因（只服务探针/排查：界面上只有"回落"这一种表现）。
    QString note;
    /// 三档结论（只服务探针；界面只认 `hasFrame()`）。
    SkipReason skipReason = SkipReason::Ok;
    /// 这一次实际收到几帧——只服务探针：确认 `pause()` + `setPosition()` 真的"一帧就停"
    /// （拿到内容帧就是 1；黑场会再定位一次，见 `grabVideoThumbnail`）。
    int framesDelivered = 0;
    /// 这一次真的建过 `QMediaPlayer` 吗（只服务探针：超像素上限必须停在解码器之前）。
    bool decoderBuilt = false;

    bool hasFrame() const { return !frame.isNull(); }
};

/// 异步取帧的回调：参数是**缩略图那一档**的结果（`hasFrame()` 假 = 抽不出；`durationMs`
/// 与 `skipReason` 一并交回，卡片据此补角标、探针据此报结论）。只在请求方的线程（UI 线程）
/// 上被调用一次。
using FrameReady = std::function<void(const video_thumbs::VideoThumbnail &)>;
/// 取消一次还没送达的取帧。**幂等**，可以晚于回调调用。
using FrameCancel = std::function<void()>;
/// 绑好路径的异步取帧器：调用一次 → 返回取消函数（空 = 已经就绪 / 不需要取消）。
using AsyncFrameLoader = std::function<FrameCancel(FrameReady)>;
/// "按绝对路径造一个 `AsyncFrameLoader`"：调用方（附件区）在**建控件时**绑路径，
/// 控件在第一次绘制时才真的请求。应用级抽帧备忘把它接到同一个队列上，所以同一路径只解一次。
using AsyncFrameProvider = std::function<AsyncFrameLoader(const QString &)>;

/// "这一帧是不是几乎什么都没画"——**全黑场与全白场都算**（均值贴两头且方差极低）。
///
/// 遗留的进程内解码用它决定"换个位置再要一帧"；Shell 源没有位置控制，命中就按失败处理
/// （`ShellThumbnailProvider` 共用这一份判据，避免两处口径分叉）。
bool isNearBlack(const QImage &image);

/// 抽一帧 + 读时长（**遗留/探针路径**，实现票 13 之后不再服务卡片）。
/// `absolutePath` 是磁盘上的原路径（视频是**引用型**附件，见 ADR-0032）。
///
/// 时限（3 秒）与取帧位置（时长的 10%、上限 3 秒）都是**这个模块自己的口径**，不做成参数。
/// 生产缩略图走 `shell_thumbs::grabShellThumbnail`；保留本函数只为了让探针/单测能对照
/// "Qt 解码会给出什么"，以及在没有 Shell 的环境里做策略验证。
VideoThumbnail grabVideoThumbnail(const QString &absolutePath);

/// 本进程从启动起真的调用过几次 `grabVideoThumbnail`（= 起了几次进程内 Qt 解码）。
///
/// 只服务验收：08 修订要求**生产路径的进程内 Qt 解码数为 0**。探针把它写进报告，
/// 不用再靠“代码里没人调用”推断——卡片/编辑卡/待预览走错路时这个数会当场涨。
int qtDecoderCallCount();

} // namespace video_thumbs
} // namespace jiwei
