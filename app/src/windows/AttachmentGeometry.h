// **缩略图附件的几何计划**：窗口外的行只拿占位盒，进入窗口/真正要建时才解析真实尺寸。
//
// 为什么要有这一条（P1-5）：`TimelineWindow::buildRows()` 过去在**计划阶段**为每一行、每一个
// 附件读图片文件头（`ImageThumbnailMemo::sizeOf`）或视频容器头（`MediaFactsMemo::get`）。
// 这份尺寸只用于"这一行多高"，而窗口外的行根本不建控件——首开于是变成 N 次文件 I/O，
// 坏视频（容器头读不出几何）还会被 `needsFrameForGeometry` 强制整条时间线都建出来。
//
// 现在计划里只记**这一项现在知道多少**：
//   - `Deferred`：还没问过（窗口外）。估高用**保守的整盒**（180x120）——它不小于任何按
//     `KeepAspectRatio` 缩进这个盒子的本体尺寸，所以可见行解析出真实尺寸之后只会更矮，
//     差额由下空档吸收（ADR-0055 / ADR-0058 的稳定总高模型因此不会被撑破）；
//   - `Known`：真实本体尺寸（图片文件头 / 视频容器头）；
//   - `Unavailable`：问过了，但读不出几何（mkv / avi / 坏文件）。按**固定的 16:9 兜底盒**
//     处理，不再为了估算去抽帧；真正可见时卡片照旧抽一帧、下一轮用控件真实高度校正。
//
// 本文件是**纯口径**（只碰 `QSize` / `QList`），不读磁盘、不建控件——于是"未知 / 已知 /
// 不可用"三档与"占位盒是保守的"这两条能直接单测（`tests/AttachmentGeometryTest.cpp`）。
#pragma once

#include "data/TimelineAttachments.h"
#include "windows/video_thumb_paint.h" // 16:9 兜底盒的**唯一算式**（估高与呈现共用）

#include <QList>
#include <QSize>
#include <QtGlobal>

namespace jiwei
{
namespace attachment_geometry
{

/// 一项缩略图此刻的几何状态。
enum class State
{
    /// 还没解析（窗口外）：估高用占位盒。
    Deferred,
    /// 已读到真实本体尺寸（`body` 有效）。
    Known,
    /// 问过了，读不出几何（mkv / avi / 坏文件）：估高用固定的 16:9 兜底盒。
    Unavailable,
};

/// 计划里的一项缩略图。`attachmentIndex` 指回 `TimelineRow::attachments`，解析时按它取路径。
struct Item
{
    int kind = AttachmentKind::kImage;
    int attachmentIndex = -1;
    State state = State::Deferred;
    /// `Known` 时是真实本体尺寸；其余状态无效。
    QSize body;
};

/// 视频"抽不出帧 / 尺寸读不出来"时那个**兜底盒**的本体尺寸（宽 180、16:9）。
///
/// 算式只有一份：`windows/video_thumb_paint.h` 的 `videoThumbFallbackBody`（票 06 起
/// 时间线的真控件与板卡也读它）。这里只转调——本文件估高，那边真的画，两边一旦分家
/// 估出来的高度就会与真值漂开。
inline QSize videoFallbackBody(const QSize &box)
{
    return video_thumb_paint::videoThumbFallbackBody(box);
}

/// 还没解析时用的**保守占位盒**。
///
/// 取整个 `box` 而不是某一类的典型比例：任何按 `KeepAspectRatio` 缩进盒子的本体，宽高都不会
/// 超过盒子。于是"先占位、可见后解析"只会把行估高、不会估矮——容器总高（稳定模型）因此
/// 不会因为某一行解析出更矮的尺寸而缩短，也不会因为解析出更高的尺寸而跳（ADR-0055）。
inline QSize placeholderBody(const QSize &box)
{
    return box.width() > 0 && box.height() > 0 ? box : QSize();
}

/// 已知读不出几何（`Unavailable`）时的固定占位：
/// 视频取 16:9 兜底盒（与卡片 "图标 + 时长" 那一支同形），其余取保守整盒。
inline QSize unavailableBody(int kind, const QSize &box)
{
    return kind == AttachmentKind::kVideo ? videoFallbackBody(box) : placeholderBody(box);
}

/// 这一项**估高时**该按多大算。无效的 `Known`（理论上不该有）退回保守占位，而不是返回空尺寸。
inline QSize estimatedBody(const Item &item, const QSize &box)
{
    if (item.state == State::Known && item.body.isValid()) {
        return item.body;
    }
    return item.state == State::Unavailable ? unavailableBody(item.kind, box)
                                            : placeholderBody(box);
}

/// 一组缩略图的**几何指纹**：跨 plan 的精确行高缓存靠它判断"尺寸变没变"。
///
/// 计划重建时每一项先回到 `Deferred`，可见行解析后又变成 `Known` / `Unavailable`——只按
/// "几个缩略图"配平会把旧尺寸的高度当成新的。指纹把状态与本体尺寸都混进去（FNV-1a，
/// 只用于比较相等，不做安全用途）。
inline quint64 signature(const QList<Item> &items)
{
    quint64 hash = 1469598103934665603ULL;
    const auto mix = [&hash](quint64 value) {
        hash ^= value;
        hash *= 1099511628211ULL;
    };
    for (const Item &item : items) {
        mix(quint64(quint32(item.kind)));
        mix(quint64(quint32(item.state)));
        mix(quint64(quint32(item.body.width())));
        mix(quint64(quint32(item.body.height())));
    }
    return hash;
}

} // namespace attachment_geometry
} // namespace jiwei
