// **一个媒体容器里有什么**：时长与显示尺寸——读容器头就够了，不装载解码器。
//
// 为什么要有这个模块（对着 `QMediaPlayer` 说）：解码器**每一个**都是要写事件的（一次
// "能不能打开 / 有没有音频 / 时长"的往返），而这两处地方只想知道自己那点事：
//   - **语音那一行**：时长（不然每一行都写着 `--:--`，用户分不清"这段没声音"还是"还没装载"）；
//   - **视频在卡片上的几何**：这一段画出来是什么比例——**这决定那一行多高**，而卡片是**同步
//     构建**的（尺寸当场定下来）、时间线还要"只建屏幕上的行"（ADR-0046）：不先知道尺寸，
//     视频行就只能整行建出来（ADR-0033 的代价）。读容器头拿到显示尺寸之后，两件事都成立。
//
// 它只做一件"不纯"的事：**读文件的一小段**（头一段；mp4 的 `moov` 在末尾时再读尾一段）。
// 读得出来就说得出，读不出来一律 -1 / 无效尺寸——那不是错误，是一种呈现（时长 `--:--`、
// 尺寸回落成 16:9 兜底盒 + 到画的时候再抽帧）。
//
// **不整段读进来**（架构审查候选 4）：`moov` 在末尾是 mp4 的常态（ffmpeg 默认），所以不能只读头；
// 但也**不该为量一个时长把整段录音读进内存**（用户在应用里录的是时长不受限的：10 分钟 ≈ 9 MB）。
// 于是读**头一段 + 尾一段**（各 64 KB，见实现）；`moov` 自身比尾窗口还大、两段都没盖住 `mvhd`
// 时，再按**顶层 box 长度**跳到 `moov` 开头读它头一段（同样只读几十 KB，`mdat` 直接跳过）。
//
//   - **WAV**（录音后端写出来的那种）：走一遍 chunk，`fmt ` 的字节率与 `data` 的长度 → 时长；
//     没有"显示尺寸"这个概念（无效）。
//   - **MP4 家族**（m4a / mp4 / m4v / mov / 3gp）：`moov` 里的 `mvhd` → 时长，
//     `trak/tkhd` 的 16.16 定点宽高（矩阵表示 90/270 度旋转时**宽高互换**）→ 显示尺寸。
//     tkhd 的宽高就是**画出来的尺寸**，与解码出来的帧同一个比例——所以卡片的几何拿它当准。
//   其余容器（mkv / avi / webm…）：读不出**显示尺寸**（时长也读不出）→ 无效，回落成兜底那一路。
//
// 判读全部是"扫字节 + 认字段"，不完整走 box 树：理由与取舍见 `mvhdDurationMs` 的注释。
#pragma once

#include <QByteArray>
#include <QSize>
#include <QString>

namespace jiwei
{
namespace media_facts
{

/// 从容器头里读出来的事实。量不出来的那一项保持无效（`durationMs < 0` / `displaySize` 无效）。
struct Facts
{
    /// 毫秒；读不出来 **-1**（调用方显示 `--:--`，**不要** `0:00`——后者会被读成"长度为 0"）。
    qint64 durationMs = -1;
    /// 显示尺寸（tkhd 的宽高，含 90/270 度旋转的互换）。读不出来时无效。
    QSize displaySize;
};

/// 一段**已经在手上的字节** → 事实。`probeFacts` 的纯那一半，测试直接喂字节。
Facts factsFromBytes(const QByteArray &bytes);

/// 探针读文件时**头 / 尾各读多少字节**（见文件头"不整段读"）。超过 `头 + 尾` 的文件，读入量
/// 也就到这里为止——判据（探针 `--debug-voice-player` 与单测）靠 `bytesRead` 看它是不是
/// **与文件大小无关**。`moov` 比尾窗口还大时另读它头一段（`MediaFacts.cpp` 的 `kMoovHeadBytes`，
/// 同样是 64 KB 封顶），仍然不随文件大小增长。
constexpr qint64 kProbeHeadBytes = 64 * 1024;
constexpr qint64 kProbeTailBytes = 64 * 1024;

/// 一个媒体文件 → 事实（文件不在 / 读不出来 → 全无效）。只读**头一段**，mp4 的 `moov` 不在
/// 头一段里时再读**尾一段**；两段都没盖住 `mvhd`（`moov` 自己很大）时按顶层 box 跳到它开头，
/// 只读头一段（上限见上）。
///
/// `bytesRead`（可空）报**这一次从盘上真读了多少字节**：判据用它证明"读入量与文件大小无关"
/// （大文件的 `moov` 在末尾时最多 `kProbeHeadBytes + kProbeTailBytes`，再加 `moov` 头一段与
/// 顶层 box 的几十字节头）。
Facts probeFacts(const QString &absolutePath, qint64 *bytesRead = nullptr);

/// 时长（毫秒）——`probeFacts` 的窄形态，语音那一行只关心这一个数。
qint64 probeDurationMs(const QString &absolutePath);

/// 这个扩展名是不是我们能读头的容器（探针用它说明"这是什么格式"、"哪个文件读不出来"；
/// `name` 是文件名或路径，只看最后一段的最后一个点）。
bool isKnownContainer(const QString &name);

} // namespace media_facts
} // namespace jiwei
