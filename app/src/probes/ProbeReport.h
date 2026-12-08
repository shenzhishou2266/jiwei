// 探针报告的**共用写法**（票 12 从 `TimelineWindow.cpp` 的匿名命名空间提到这里）。
//
// 为什么值得一个头文件：时间线窗与快速记录窗都在写探针报告，而"报告里的字"是端到端脚本断言
// 的对象——两处各写一份格式化，就会出现"一个探针报 `painted=`、另一个忘了 grab 所以恒为 0"
// 这类漂移（票 05/06 都踩过：屏幕外的行一次都没画过，不 `grab()` 的话 `painted=0` 是假阴性）。
//
// 它只服务探针（`--debug-*`），不进任何产品路径。
#pragma once

#include <QFile>
#include <QLabel>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QWidget>

namespace jiwei
{

/// 报告落盘（多行文本 + 收尾换行）。
inline void writeProbeReport(const QString &path, const QStringList &lines)
{
    QFile out(path);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.write("\n");
    }
}

/// 一行"其它文件"在报告里的那行字：几何 + 图标/角色 + 存在与否 + **屏幕上真的写着的**文件名、
/// 大小与"文件找不到了"那句 + 真实绘制次数 + 路径。
///
/// 名字、大小与丢失那一句读的都是那几个 `QLabel` 的**文本**（不是属性里的副本——属性再抄一份
/// 只会多一个会漂的副本）：中间省略有没有生效、大小文案对不对、"文件找不到了"有没有真的画出来，
/// 只有它说得清。各写一份就会漂移成"一个探针说 A、另一个说 B"。
///
/// **画过几次只在探针里装**（架构审查候选 06）：生产里 `paintEvent` 不写任何计数属性，
/// 否则每一行、每一帧都付一次 QVariant 写。第一次读到某个控件时打上标记并真的画一次——
/// 屏幕外的行本来就没画过，不逼这一下 `painted=0` 是假阴性（票 05/06 的老坑）。
inline void armFileRowPaints(QWidget *fileRow)
{
    if (fileRow == nullptr || fileRow->property("jiweiFileRowPaints").isValid()) {
        return;
    }
    fileRow->setProperty("jiweiFileRowPaints", 0);
    fileRow->grab(); // 真实绘制一次（离屏也可以 render），此后计数才说明"画出来了"
}

inline int fileRowPaints(QWidget *fileRow)
{
    armFileRowPaints(fileRow);
    return fileRow != nullptr ? fileRow->property("jiweiFileRowPaints").toInt() : 0;
}

/// 同上，视频缩略图那一份（`windows/ThumbnailWidgets.h` 的 `VideoThumb`）。
inline void armVideoThumbPaints(QWidget *thumb)
{
    if (thumb == nullptr || thumb->property("jiweiVideoThumbPaints").isValid()) {
        return;
    }
    thumb->setProperty("jiweiVideoThumbPaints", 0);
    thumb->grab();
}

inline int videoThumbPaints(QWidget *thumb)
{
    armVideoThumbPaints(thumb);
    return thumb != nullptr ? thumb->property("jiweiVideoThumbPaints").toInt() : 0;
}

inline QString describeFileRowLine(const QString &tag, QWidget *fileRow, const QWidget *origin)
{
    const auto *nameLabel = fileRow->findChild<QLabel *>(QStringLiteral("jiweiFileName"));
    const auto *sizeLabel = fileRow->findChild<QLabel *>(QStringLiteral("jiweiFileSize"));
    const auto *missingLabel = fileRow->findChild<QLabel *>(QStringLiteral("jiweiFileMissing"));
    const QPoint at = origin != nullptr ? fileRow->mapTo(origin, QPoint(0, 0)) : QPoint(0, 0);
    // 隐藏的丢失标签报**空串**（不是 `<none>`）：`QLabel` 的文本在隐藏时照样读得到，而
    // **屏幕上没有它**——报告里必须区分"写着这一句"与"这一句此刻没画出来"
    // （前者会让"文件在"的行也带着那句话）。这条口径与票 08 那一版逐字一致，端到端脚本按它断言。
    const QString missing = missingLabel != nullptr && !missingLabel->isHidden()
                                ? missingLabel->text()
                                : QString();
    return QStringLiteral("%1 geom=%2x%3@%4,%5 icon=%6 role=%7 exists=%8 name=%9 size=%10 "
                          "missing=%11 painted=%12 path=%13")
        .arg(tag)
        .arg(fileRow->width())
        .arg(fileRow->height())
        .arg(at.x())
        .arg(at.y())
        .arg(fileRow->property("jiweiFileRowIcon").toString())
        .arg(fileRow->property("jiweiFileRowRole").toString())
        .arg(fileRow->property("jiweiFileRowExists").toBool() ? 1 : 0)
        .arg(nameLabel != nullptr ? nameLabel->text() : QString())
        .arg(sizeLabel != nullptr ? sizeLabel->text() : QString())
        .arg(missing)
        .arg(fileRowPaints(fileRow))
        .arg(fileRow->property("jiweiFileRowPath").toString());
}

} // namespace jiwei
