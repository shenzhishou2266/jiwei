// 分析板探针的**夹具**（候选 05 的第一步）：压力板与被引用卡片的纯生成。
//
// 夹具一旦和测量流程混在窗口里，"改夹具"就要动生产文件；这里只回答
// 「500 卡 / 1000 线的板长什么样」，不碰控件、不读磁盘、不写报告。
// 缩略图那张 PNG 由调用方落到夹具数据目录，路径从这里传进来。
#pragma once

#include <QString>
#include <QStringList>

#include "data/BoardModel.h"

namespace jiwei
{
namespace probes
{

struct StressBoardSpec
{
    /// 六个区域铺满压力网格（3 × 2）。
    int frames = 6;
    /// 20 张附件卡共用同一张图片，用来量缩略图解码。
    int imageCards = 20;
    /// 其余便签：默认 480，合计 500 张卡。
    int notes = 480;
    /// 便签每行几张（默认 16 列）。
    int columns = 16;
    /// 附件卡的图片文件（空 = 没有缩略图，卡片回落到占位）。
    /// `thumbnailPaths` 为空时 20 张附件卡共用这一张（旧夹具的口径，逐字保留）。
    QString thumbnailPath;
    /// **每张附件卡一张不同图片**（候选 09）：非空时按下标取，超出的回落到 `thumbnailPath`。
    /// 同一张图会让 `imageDecodesVisible=1` 掩盖"首帧解 N 张不同照片"的问题。
    QStringList thumbnailPaths;
};

/// 生成压力板。`goalId` 写进文档；卡 id 是 `stress-card-N`，线是 `stress-link-N`。
BoardDocument makeStressBoard(const QString &goalId, const StressBoardSpec &spec);

} // namespace probes
} // namespace jiwei
