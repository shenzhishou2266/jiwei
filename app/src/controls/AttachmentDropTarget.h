// **整张输入卡都能接住拖进来的文件**（票 07 那条入口的接收面扩张）。
//
// 从前只有那一行文本框接得住（`TimelineTextEdit` 的视口，实测 457×50），而输入卡是 479×482：
// 卡片下面四百多像素高的地方——预览区、底部按钮行、卡片留白——拖上去**什么都不发生**。
// 用户的原话是"拖动文件添加到输入框的区域，区域感觉有点太窄了"。
//
// 做法：给卡片的**根控件** `setAcceptDrops(true)` + 装一个事件过滤器。Qt 的拖放事件按
// "鼠标下那个控件"派发，子控件**没接住**时会向上冒到父控件——于是卡片根接住一次，
// 整张卡（含预览区、按钮行、留白）就都成了接收面；而文本框那条老路（它自己接得住、
// 也自己处理位图与文件）照旧优先，**行为一点不变**。
//
// **为什么装在"卡片的根"而不是那个共用预览控件上**：卡片才是用户眼里的"输入框那一块"
// （边框圈起来的那一整块），装根上才真的是"整张卡"。
//
// **明确不做**（用户明确不要）：拖动经过时给卡片画一圈虚线高亮。所以这一版"区域变大"是
// **摸得到但看不见**的——反馈仍然只有两处老地方：挂上来的附件出现在预览里、
// 挂不上的弹"这些文件没能挂上"那句话。
#pragma once

#include "windows/AttachmentStore.h" // localFilesFromMime / imagesFromMime（与文本框同一条口径）

#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QImage>
#include <QList>
#include <QMimeData>
#include <QObject>
#include <QStringList>
#include <QWidget>

#include <functional>

namespace jiwei
{
namespace attachment_drop_target
{

/// 收文件 / 收位图两个落点（与 `TimelineTextEdit` 的两个 sink 同形，调用方通常直接转发）。
using FileSink = std::function<void(const QStringList &)>;
using ImageSink = std::function<void(const QList<QImage> &)>;

/// 装上之后盯着 `root` 的拖放事件。**判定与文本框那一份逐条一致**（位图优先 → 磁盘文件 →
/// MIME 里的图片 → 都不认就不接），所以同一个文件"拖在框里"与"拖在卡上"归的是同一类、
/// 说的是同一句话。
class DropFilter : public QObject
{
public:
    DropFilter(FileSink files, ImageSink images, QObject *parent)
        : QObject(parent), m_files(std::move(files)), m_images(std::move(images))
    {
    }

    bool canAccept(const QMimeData *mime) const
    {
        if (mime == nullptr) {
            return false;
        }
        if (mime->hasImage() && !qvariant_cast<QImage>(mime->imageData()).isNull()) {
            return true;
        }
        if (!attachment_store::localFilesFromMime(mime).isEmpty()) {
            return true;
        }
        return !attachment_store::imagesFromMime(mime).isEmpty();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::DragEnter:
        case QEvent::DragMove: {
            auto *drag = static_cast<QDragMoveEvent *>(event);
            if (!canAccept(drag->mimeData())) {
                return false;
            }
            drag->acceptProposedAction();
            return true; // 接住了：不再往上冒
        }
        case QEvent::Drop: {
            auto *drop = static_cast<QDropEvent *>(event);
            const QMimeData *mime = drop->mimeData();
            if (!canAccept(mime)) {
                return false;
            }
            if (mime->hasImage()) {
                const QImage image = qvariant_cast<QImage>(mime->imageData());
                if (!image.isNull()) {
                    if (m_images) {
                        m_images({image});
                    }
                    drop->acceptProposedAction();
                    return true;
                }
            }
            const QStringList files = attachment_store::localFilesFromMime(mime);
            if (!files.isEmpty()) {
                if (m_files) {
                    m_files(files);
                }
                drop->acceptProposedAction();
                return true;
            }
            const QList<QImage> images = attachment_store::imagesFromMime(mime);
            if (!images.isEmpty() && m_images) {
                m_images(images);
            }
            drop->acceptProposedAction();
            return true;
        }
        default:
            break;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    FileSink m_files;
    ImageSink m_images;
};

/// 把"整张卡都能接住拖进来的文件"装到 `root` 上。返回装上去的那个过滤器
/// （父控件是 `root`，随它一起销毁；调用方不必持有）。
inline QObject *install(QWidget *root, FileSink files, ImageSink images)
{
    if (root == nullptr) {
        return nullptr;
    }
    root->setAcceptDrops(true);
    auto *filter = new DropFilter(std::move(files), std::move(images), root);
    root->installEventFilter(filter);
    return filter;
}

} // namespace attachment_drop_target
} // namespace jiwei
