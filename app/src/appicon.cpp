#include "appicon.h"

#include <QImageReader>

namespace jiwei
{

/// 应用图标：把 exe 图标（app.rc 的 `1 ICON resources/icon/jiwei.ico`）里的每一帧
/// 都加进 QIcon，供 `QApplication::setWindowIcon` 使用——所有窗口的标题栏与任务栏
/// 因此与桌面快捷方式/资源管理器里那张图完全同源。
///
/// 为什么不直接 `QIcon(":/resources/icon/jiwei.ico")`：多帧 .ico 经 QPixmap 只会
/// 取回一帧（QIcon 也就只有那一个尺寸），标题栏要 16/32 时就退化成"拿最大那帧现缩"，
/// 小字号下笔画糊成一团——正是这次要修的东西。逐帧 addPixmap 之后，Qt 取哪个尺寸
/// 都能命中 .ico 里对应的那一张。
///
/// 这个 .ico 由 `scripts/make-icon.py` 从 `resources/icon/jiwei.png` 按各档位生成，
/// 每档带 AND 掩码（小档位上靠它保住时钟的笔画）。
QIcon appWindowIcon()
{
    QIcon icon;
    QImageReader reader(QStringLiteral(":/resources/icon/jiwei.ico"));
    const int frames = reader.imageCount();
    for (int i = 0; i < frames; ++i) {
        if (!reader.jumpToImage(i)) {
            continue;
        }
        const QImage frame = reader.read();
        if (!frame.isNull()) {
            icon.addPixmap(QPixmap::fromImage(frame));
        }
    }
    if (icon.availableSizes().isEmpty()) {
        // 兜底：ICO 插件缺失时至少用同一张图的高分辨率版本，图案不会不一致
        icon.addFile(QStringLiteral(":/resources/icon/jiwei.png"));
    }
    return icon;
}


} // namespace jiwei
