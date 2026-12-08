// 附件那两件"给用户一个交代"的事（票 12 从时间线窗口提出来，**两个窗口共用**）：
//
//   1. **挂不上的那些文件**（文件夹 / 零字节 / 读不了 / 不在了 / 图片解不开）——文案由纯口径
//      `attachment_drop::rejectionText` 给（"哪个文件、为什么"），这里只负责把它弹出来；
//   2. **弹框的时机**：延到下一拍。
//
// 为什么要延一拍：这一句很可能就在拖放事件的处理器里（`QDropEvent` → `insertFromMimeData`
// → 文件接收器），而在拖放还没收尾时开一个嵌套模态循环会把拖放方（资源管理器）卡住。
// 延一拍之后拖放已经收尾、附件也已经在面板里画出来了——用户点掉框就看到东西挂上了
// （先挂上、再说清哪几个没上）。
//
// 为什么单独一个模块：快速记录窗与时间线窗都要这一句，而各写一份必然分家（一处延一拍、
// 一处当场弹；一处抑制模态、一处忘了）——那些分家不会报错，只会在某一条路上把拖放卡住。
#pragma once

#include "controls/ConfirmDialog.h" // 提示框
#include "windows/AttachmentDrop.h"

#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <functional>

namespace jiwei
{
namespace attachment_feedback
{

/// 被拒那一批的**框标题**（探针报告与两个窗口同一句）。
inline QString rejectedTitle()
{
    return QStringLiteral("有些文件没能挂上");
}

/// 被拒的一批 → 记下那段话（返回值）并给可见反馈。一个都没被拒时返回空串、什么都不弹。
///
/// `suppressed` 每次用的时候**重新问一遍**（不是取一次快照）：探针可能在"延后那一拍"里才装上
/// 抑制（离屏探针点不了模态框，弹出来会把进程挂住）。抑制的是**动作**，判定与文案照跑
/// （与 `AttachmentFileRow::debugSetSuppressSystemActions` 同一条约定）。
inline QString reportRejected(const QVector<attachment_drop::RejectedFile> &rejected,
                              const std::function<bool()> &suppressed, QWidget *owner)
{
    const QString text = attachment_drop::rejectionText(rejected);
    if (text.isEmpty() || (suppressed && suppressed())) {
        return text;
    }
    QTimer::singleShot(0, owner, [text, suppressed, owner]() {
        if (suppressed && suppressed()) {
            return; // 这一拍里装上了抑制：判定与文案照跑，只是不弹
        }
        MessageBoxWindow::information(owner, rejectedTitle(), text);
    });
    return text;
}

} // namespace attachment_feedback
} // namespace jiwei
