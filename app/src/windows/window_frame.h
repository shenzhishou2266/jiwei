// "整窗尺寸 → QWidget 的客户区尺寸"这**一件折算**的唯一实现。
//
// 为什么要折算：`Window.宽/高` 是**整窗含边框**，而 `QWidget::resize()` 设的是
// **客户区**；直接 `resize(800, 600)` 会让窗口比早期实现大一圈（图片查看窗实测踩到，见它的注释）。
// 边框厚度只能问系统：Qt 的 `frameGeometry()` 在 Windows 上不可靠（实测报左右边框为 0，
// 而真实值是 `SM_CXSIZEFRAME + SM_CXPADDEDBORDER`）。
//
// 此前有三处各写一遍（图片查看窗、时间线窗、视频播放窗）。这里收成一份，**只收口径相同的
// 那两个**：图片查看窗与视频播放窗——都是"可缩放 + 一个固定初始尺寸"的独立窗。
//
// **时间线窗刻意不用它**：那一处的窗口尺寸与参考截图逐值核对过（550x660 → 客户区
// 537x631），它的折算额外按 `devicePixelRatioF()` 除了一次。两边各自对着自己的实测数字，
// 合并之前得先把两边重新量一遍——这张欠条留在注释里，别当成漏掉的重复。
#pragma once

class QWidget;

namespace jiwei
{

/// 按系统度量把"整窗 WxH"折算成客户区并 `resize`。
///
/// 用 `resize` 而**不是** `setFixedSize`：这几个窗在这里都是 `可缩放`，
/// 写成固定尺寸后最大化会失效（实测只剩一个"最大化"的 774x529 窗口）。
void applyFrameSize(QWidget *window, int frameWidth, int frameHeight);

} // namespace jiwei
