// 待存图片的**后台小图解码**。
//
// 为什么要有它：票 07 的批量入口（一次拖 / 挑很多图片）以前在 UI 线程逐张
// `QImageReader::read()`，几十张 24MP 照片就能把界面停住几秒；而且解出来的**原图**全部
// 跟待存列表一起常驻内存。现在 `AttachmentPipeline::pendingFromFiles()` 只读文件头并摆
// 占位格，像素交给这里的工作线程：
//
//   - 小图按 `pending_preview::kMaxWidth x kMaxHeight` 解（`setScaledSize`，JPEG 在解码阶段
//     就降采样），回来经 `PreviewReady` 补进那一格；
//   - 原图**不在挂上来时解**，保存那一刻才由 `resolvePendingDetailed()` 解并写 PNG；
//   - 每项用构造时的稳定 `token` 认项：结果回来时用户可能已经删掉前面几项，不能按下标回填；
//   - 取消只置一个共享标志，工作线程在解码前后各看一次；**不等待线程结束**（窗口关闭时不能
//     因为一张大图把退出流程卡住）。
//
// 与界面无关：本类不碰控件，只回调（调用方在自己的槽里更新预览）。放 app 目标而不是
// `jiwei_app_common`，因为它依赖 QtConcurrent；纯口径的小图解码仍在 `AttachmentStore`。
#pragma once

#include "windows/TimelineRows.h"

#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

template <typename T>
class QFutureWatcher;

namespace jiwei
{

class AttachmentImageLoader : public QObject
{
public:
    struct Result
    {
        quint64 token = 0;
        QString path;
        QImage preview; // 空 = 解不开（调用方据此把这一项从待存列表里撤掉并报被拒）
    };

    /// 一项小图解好了（token = `PendingAttachment::token`）。
    using Ready = std::function<void(quint64 token, const QImage &preview)>;
    /// 一项解不开（path = 原路径；调用方负责给可见反馈）。
    using Failed = std::function<void(quint64 token, const QString &path)>;
    /// 本批在途任务全部结束（取消的不算，按 `cancelAll()` 之后的语义）。
    using Idle = std::function<void()>;

    explicit AttachmentImageLoader(QObject *parent = nullptr);
    ~AttachmentImageLoader() override;

    void setCallbacks(Ready ready, Failed failed, Idle idle = {});

    /// 为**还需要解小图**的项起任务：非图片 / 小图已就绪 / 没有原路径 / 已在途的都跳过。
    /// 可以反复调用（先加的一批还在跑时又添了新一批），不会为同一 token 起两个任务。
    void loadPreviews(const QList<PendingAttachment> &pending);

    bool isBusy() const { return !m_tasks.isEmpty(); }
    int pendingCount() const { return m_tasks.size(); }

    /// 取消**当前这一代**任务（面板关闭 / 编辑取消 / 窗口析构）：在途结果回来后会丢弃。
    /// 之后新起的任务照常工作。
    void cancelAll();

private:
    using Watcher = QFutureWatcher<Result>;

    Ready m_ready;
    Failed m_failed;
    Idle m_idle;
    QHash<quint64, Watcher *> m_tasks;
    QSet<quint64> m_inFlight;
    /// 当前一代的取消位（`cancelAll()` 换一个新对象；旧任务仍看旧对象）。
    std::shared_ptr<std::atomic<bool>> m_cancel;
};

} // namespace jiwei
