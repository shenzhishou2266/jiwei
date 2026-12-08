// 图片查看窗的显示预算（架构审查候选 6）。
//
// 查看窗过去收一张**原分辨率**的 QImage，又 `QPixmap::fromImage` 一份，长期同时留着
// QImage + QPixmap；一张 24MP（6000x4000x4B）就是 96 MB，开两个窗接近 200 MB。这一层只回答
// "要显示的那张位图该多大"：长边按预算缩（只缩不放）；怎么读文件（先问文件头再
// `setScaledSize`）也收在这里，查看窗与单测因此走同一份口径。
//
// **为什么是 2560**：24MP 缩到 2560x1707 约 17 MB，是原图的 1/6；查看窗的缩放上限仍是 5.0，
// 2560 的位图按 500% 画出来早超出常见屏幕的物理像素，再高的预算只是把"原图"换个名字常驻。
#pragma once

#include <QImage>
#include <QImageReader>
#include <QSize>
#include <QString>

#include <QtGlobal>

namespace jiwei
{
namespace image_viewer_sizing
{

// 显示位图的长边预算。24MP（6000x4000）缩到 2560x1707 约 17 MB——一张 24MP 原图是 96 MB。
inline constexpr int kDisplayMaxSide = 2560;

// 按长边预算等比缩小；**只缩不放**。源尺寸无效或预算非正时返回空 QSize。
//
// 宽高比用"两边各自按同一个比例取整"来保：长边正好落在预算上，短边四舍五入（Qt 的
// `QSize::scaled` 在长边除不尽时是截断，1707 会变成 1706——这里选四舍五入，更接近原比例）。
// 极端长宽比（100000x1）的短边会算成 0，钳到 1：退回一个无效尺寸会让调用方以为"没有图"。
inline QSize boundedSize(const QSize &source, int maxSide = kDisplayMaxSide)
{
    if (!source.isValid() || maxSide <= 0) {
        return QSize();
    }
    const qint64 width = source.width();
    const qint64 height = source.height();
    const qint64 longSide = qMax(width, height);
    if (longSide <= maxSide) {
        return source; // 只缩不放
    }
    const qint64 budget = maxSide;
    const int scaledWidth = int(qMax<qint64>(1, (width * budget + longSide / 2) / longSide));
    const int scaledHeight = int(qMax<qint64>(1, (height * budget + longSide / 2) / longSide));
    return QSize(scaledWidth, scaledHeight);
}

// 路径 → 显示位图：先读文件头尺寸，按预算 `setScaledSize` 解码，**不先解全图**。
// 读不出来 / 坏图返回空 QImage。
//
// 文件头读不出尺寸（很少见的格式）时才退回"整幅解一次再缩"：没有头就没有缩放比例，
// 而这条路只在查看窗打开一张图时走一次，不会成为常驻路径。
inline QImage loadBounded(const QString &absolutePath, int maxSide = kDisplayMaxSide)
{
    if (absolutePath.isEmpty()) {
        return QImage();
    }
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QSize source = reader.size();
    if (source.isValid()) {
        const QSize target = boundedSize(source, maxSide);
        if (target.isValid() && target != source) {
            reader.setScaledSize(target);
        }
        return reader.read();
    }
    const QImage full = reader.read();
    if (full.isNull()) {
        return QImage();
    }
    const QSize target = boundedSize(full.size(), maxSide);
    if (!target.isValid() || target == full.size()) {
        return full;
    }
    return full.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

// 路径 → 原图（"复制"那一刻才问一次，不长期留在内存）。读不出来返回空 QImage。
inline QImage loadOriginal(const QString &absolutePath)
{
    if (absolutePath.isEmpty()) {
        return QImage();
    }
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    return reader.read();
}

} // namespace image_viewer_sizing
} // namespace jiwei
