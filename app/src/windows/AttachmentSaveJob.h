// 待存附件 → 可落盘附件列表的**后台准备工作**（解原图 + 写 PNG）。
//
// 为什么单拿出来：`resolvePendingDetailed()` 会把磁盘来源的图片按原分辨率解出来，再编码成
// PNG 写进数据目录。十几张 24MP 照片在 UI 线程做这件事，就是"点保存之后窗口停住几秒"。
// 这个类把这段放到工作线程，UI 只负责：
//   - 开始前把调用方的待存列表**复制**一份（QImage 隐式共享，不复制像素）；
//   - 完成后在 UI 线程继续写记录（`GoalRepository::Edit` 仍只在 UI 线程调）；
//   - 失败 / 取消时按 `ResolveResult` 的名单回滚，不写坏附件。
//
// 取消语义：`cancel()` 只置共享位，不等待工作线程（窗口关闭不能因为一张大图卡住）。工作线程
// 在每张图前后检查；已经写出的文件由 `resolvePendingDetailed()` 自己删掉。
#pragma once

#include "windows/AttachmentPipeline.h"
#include "windows/TimelineRows.h"

#include <QList>
#include <QObject>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

template <typename T>
class QFutureWatcher;

namespace jiwei
{

class AttachmentSaveJob : public QObject
{
public:
    using Result = attachment_pipeline::ResolveResult;
    using Done = std::function<void(const Result &)>;

    explicit AttachmentSaveJob(QObject *parent = nullptr);
    ~AttachmentSaveJob() override;

    /// 起一次准备任务。已在跑时返回 false（调用方应已用忙碌位拦住重复保存）。
    bool start(const QString &dataPath, const QList<PendingAttachment> &pending, Done done);

    bool isRunning() const { return m_running; }

    /// 进度（只对图片计数）：完成几张 / 一共几张。UI 用定时器读这两个原子值画进度圈；
    /// 工作线程只写原子，不碰控件、不跨线程回调。
    int progressDone() const;
    int progressTotal() const;

    /// 取消当前任务：在途结果不会再回调；工作线程会把这一次写出的图片删掉。
    void cancel();

private:
    QFutureWatcher<Result> *m_watcher = nullptr;
    std::shared_ptr<std::atomic<bool>> m_cancel;
    std::shared_ptr<std::atomic<int>> m_progressDone;
    std::shared_ptr<std::atomic<int>> m_progressTotal;
    QString m_dataPath;
    Done m_done;
    bool m_running = false;
};

} // namespace jiwei
