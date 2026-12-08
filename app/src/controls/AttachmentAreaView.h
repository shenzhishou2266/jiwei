// **附件区的装配**（架构审查候选 5 / ADR-0042）：把一批 `attachment_area::Entry` 摆成
// "缩略图排 + 行区"两块内容的那一步——三个渲染点（时间线卡片、行内编辑卡、待存预览）共用它。
//
// 纯的一半在 `windows/AttachmentArea.h`（分组、顺序、出处/存在事实）；这里只做"建控件、接回调"：
//
//   - **缩略图排**走 `ImageStrip`（它带着"高度跟着内容钉"那套血泪逻辑）：**可删档**（编辑卡、
//     待存预览，每一项一颗 ×）与**只读档**（卡片：`EntryImageThumb` / 不带 × 的 `VideoThumb`）
//     由 `Options::removable` 选；`Options::maxThumbnails` 之外的那些由 `ImageStrip`
//     `hide()` 掉、经 `Assembled::overflowItems` 交回调用方（卡片的「展开更多」）；
//   - **行区**：文件还在的语音建 `VoicePlayerRow`（就地播放），其余（其它文件与**一切丢了的**，
//     含丢了的语音）建 `AttachmentFileRow`（图标 + 文件名 + 大小 / 文件找不到了）——判据读
//     `isVoicePlaybackKind`，与纯口径里"丢了一律成行"合起来正好把四类分完；
//   - **打开归这里默认**（三处本来就一样）：图片进查看器（已存按路径形状解析、待存用位图）、
//     视频进播放窗；**移除 / 重新定位走每一项自己的回调**（落点三处不同：卡片真的写盘、
//     编辑卡改手上那份列表、待存区丢掉一个待存项）。
//
// **溢出机制不在这里**（两条都是用户点名的方言）：卡片收起超出的项、末尾给一行「展开更多」
// （展开状态按行的身份记在窗口上，切换时对 `overflowItems` 切可见性、再让 `ImageStrip`
// 按当前宽度重钉一次高度）；编辑卡与待存预览把两块内容各包进 `CappedScrollArea`（最多 3 行、
// 内部滚）。本模块只交"两块内容 + 被超限隐藏的那些项"。
//
// 为什么是 app 侧的头文件（不进 `jiwei_app_common`）：它建 `VoicePlayerRow` / `AttachmentFileRow`
// 与两个查看窗——那些都带着 Theme 与控件；纯口径那一半（有单测）不在这里。
#pragma once

#include "appcontext.h"
#include "controls/ImageStrip.h"
#include "theme/Theme.h"
#include "windows/AttachmentArea.h"
#include "windows/AttachmentFileRow.h"
#include "windows/ImageThumbnailMemo.h" // 图片缩略图的来源（懒解的尺寸那一半）
#include "windows/MediaFacts.h"          // 容器头：显示尺寸 + 时长（视频几何不必解码）
#include "windows/MediaFactsMemo.h"      // 容器头的会话内备忘（语音那一行的时长问它，候选 4）
#include "windows/ImageViewerWindow.h"
#include "windows/MediaPlayback.h"
#include "windows/TimelineRows.h"
#include "windows/VideoPlayerWindow.h"
#include "windows/VoicePlayerRow.h"
#include "windows/AttachmentStore.h"
#include "windows/video_thumb_paint.h" // videoThumbFallbackBody：兜底盒的同一份算式
#include "windows/video_thumbs.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>

namespace jiwei
{
namespace attachment_area_view
{

/// 三处的版式参数（**排布本身没有参数**——缩略图在上、行在下、组内顺序 = 输入顺序）。
struct Options
{
    int thumbWidth = 150;
    int thumbHeight = 100;
    ThemeColor thumbBackground = ThemeColor::SecondaryBackground;
    /// 可删档（编辑卡 / 待存预览）= true；只读档（卡片）= false。
    bool removable = false;
    int removeSide = 20;
    int removeRadius = 10;
    int removeFontSize = 12;
    /// >0 = 超出的缩略图 / 行 `hide()` 掉并经 `overflowItems` 交回（卡片的收起）；
    /// -1 = 全显示（编辑卡与待存预览在 `CappedScrollArea` 里滚）。
    int maxThumbnails = -1;
    int maxRows = -1;
};

/// 摆好的两块内容（没有东西的那一块是 `nullptr`——调用方各自处理"这一块不挂"）
/// 与**被超限隐藏的那些项**（缩略图与行混在一起，顺序 = 输入顺序；已 `hide()`）。
struct Assembled
{
    ImageStrip *thumbnails = nullptr;
    QWidget *rows = nullptr;
    QList<QWidget *> overflowItems;
};

/// 点开一项：图片进查看器、视频进播放窗（三处共用的**默认**——见文件头）。
///
/// `dataPath` 用于解析**已存**项的路径形状（绝对原样、其余相对数据目录，见
/// `attachment_store::attachmentFullPath`）；**待存**图片看内存里的位图、待存视频用记下来的原路径。
/// `owner` 只是两扇查看窗的**居中参考**，不是 Qt 父对象：关掉打开它们的页面不会带走它们。
///
/// 已存图片走查看窗的**路径入口**（架构审查候选 6 / ADR-0069）：窗口自己先读文件头、按显示
/// 预算解码，这里不再先解一张全分辨率 QImage 再交过去。候选 08 起解码在工作线程，窗口先
/// 上屏；这里只用 `canOpenPath()`（只读文件头）决定"有没有画面可开"，不看当场还没装上的位图。
inline void openEntry(const attachment_area::Entry &entry, const QString &dataPath, QWidget *owner,
                      media_playback::MediaPlayback *playback)
{
    if (entry.kind == AttachmentKind::kVideo) {
        // 待存视频记的是原路径（绝对），已存视频可能是相对数据目录的路径：同一个解析函数对
        // 绝对路径原样返回，所以这里不必按出处分家。
        const QString path = attachment_store::attachmentFullPath(dataPath, entry.path);
        auto *player = new VideoPlayerWindow(path, owner, playback);
        player->setAttribute(Qt::WA_DeleteOnClose);
        player->show();
        player->raise();
        return;
    }
    if (entry.origin == attachment_area::Origin::Pending) {
        if (!entry.image.isNull()) {
            auto *viewer = new ImageViewerWindow(entry.image, dataPath, QString(), owner);
            viewer->setAttribute(Qt::WA_DeleteOnClose);
            viewer->show();
            viewer->raise();
            return;
        }
        // **磁盘来源的待存图片**：原图还没解（也不该为了看一眼就把它解在 UI 线程）。
        // 原路径交给查看窗自己的后台解码入口（候选 08），与已存图片同一条路。
        if (!entry.path.isEmpty()) {
            const QString fullPath = attachment_store::attachmentFullPath(dataPath, entry.path);
            if (ImageViewerWindow::canOpenPath(fullPath)) {
                auto *viewer = new ImageViewerWindow(fullPath, dataPath, entry.path, owner);
                viewer->setAttribute(Qt::WA_DeleteOnClose);
                viewer->show();
                viewer->raise();
            }
        }
        return; // 解不开 / 文件已经不在：没有画面可开
    }
    const QString fullPath = attachment_store::attachmentFullPath(dataPath, entry.path);
    // 候选 08：路径入口的解码已经挪到工作线程，构造后 `hasImage()` 当场还是 false。
    // "有没有画面可开"改用**只读文件头**的预检（文件丢了 / 内容坏到连头都不对 = 不建窗）；
    // 头之后才失败的情况很少见，那时查看窗会留着"无法显示这张图片"的占位，不给出假图。
    if (!ImageViewerWindow::canOpenPath(fullPath)) {
        return; // 读不出来（文件丢了 / 内容坏了）：没有画面可开
    }
    auto *viewer = new ImageViewerWindow(fullPath, dataPath, entry.path, owner);
    viewer->setAttribute(Qt::WA_DeleteOnClose);
    viewer->show();
    viewer->raise();
}

/// **一项 → 缩略图排里的一格**（候选 05b 起也供增量插入用，和 `assemble` 逐字同一份）：
/// 待存图片用小图、已存图片按档懒解 / 记忆化、视频问容器头并挂异步抽帧来源。
/// `item.key` 由调用方给（待存项用 `entry.key`，已存项用下标兜底）。
inline ImageStrip::Item thumbnailItemOf(const attachment_area::Entry &entry,
                                        const Options &options, const AppContext &context,
                                        ImageThumbnailMemo *imageThumbnails,
                                        media_facts::MediaFactsMemo *mediaFacts,
                                        const video_thumbs::AsyncFrameProvider &videoThumbnailsAsync)
{
    const QString dataPath = context.dataPath;
    const bool lazyThumbnails = !options.removable;
    // 待存的**录音**也可能出现在这里（理论上不会：语音恒成行），但路径口径与行区同一份：
    // 自产录音记的是相对数据目录的路径，引用型是绝对原路径——`attachmentFullPath` 两种都对。
    const QString fullPath = attachment_store::attachmentFullPath(dataPath, entry.path);
    ImageStrip::Item item;
    item.kind = entry.kind;
    item.path = entry.path; // 引用型记的原路径（探针读 `jiweiAttachmentPath`）
    if (entry.kind == AttachmentKind::kVideo) {
        // **容器头先答两件事**（`windows/MediaFacts.h`）：这一段画出来多大、多长。两样都不必
        // 解码，所以三处的几何与角标当场就有——**帧**留给第一次绘制（`VideoThumb` 的
        // 异步档）。抽帧是这条路最贵的一档（每个视频一次解码，上限 3 秒），于是"藏起来
        // 的那些""还没画出来的那些"一次都不付。
        const media_facts::Facts facts =
            mediaFacts != nullptr ? mediaFacts->get(fullPath) : media_facts::probeFacts(fullPath);
        item.durationMs = facts.durationMs;
        // **三处一律异步**（决定票 03 的硬约束：UI 线程永不等解码器）。容器头读得出显示
        // 尺寸就按它定盒子；读不出（mkv / avi / webm / 无视频轨）就用固定的 **16:9 兜底盒**
        // ——不在这里同步抽帧，也不因为帧回来改控件尺寸。
        const QSize box(options.thumbWidth, options.thumbHeight);
        item.bodySize = facts.displaySize.isValid()
                            ? facts.displaySize.scaled(box, Qt::KeepAspectRatio)
                            : video_thumb_paint::videoThumbFallbackBody(box);
        if (videoThumbnailsAsync) {
            item.asyncLoad = videoThumbnailsAsync(fullPath);
        }
    } else if (entry.origin == attachment_area::Origin::Pending) {
        // 待存图片：内存里那张位图（还没落盘，没有路径可问）。有收下时缩好的小图就用它
        // （候选 05）：预览重建不再把原图整张转成 `QPixmap` 再 `scaled`；原图仍在
        // `entry.image` 上，保存 / 查看器读的是那一份。
        if (!entry.preview.isNull()) {
            item.image = entry.preview;
            ++pending_preview::g_thumbnailUses;
        } else {
            item.image = entry.image;
            ++pending_preview::g_originalUses;
        }
    } else if (imageThumbnails != nullptr && lazyThumbnails) {
        // **已存图片 + 只读档（卡片）**：只问尺寸，位图留到第一次绘制。
        const QSize box(options.thumbWidth, options.thumbHeight);
        item.bodySize = imageThumbnails->sizeOf(fullPath, box);
        if (item.bodySize.isValid()) {
            item.load = [imageThumbnails, fullPath, box]() {
                return imageThumbnails->get(fullPath, box);
            };
        }
    } else if (imageThumbnails != nullptr) {
        // **已存图片 + 可删档（编辑卡）**：仍然**当场解**（ADR-0044：这一档用裁切滚动区，
        // 不懒解），但按 `(绝对路径, 框)` 命中会话内备忘（候选 05）。
        const QSize box(options.thumbWidth, options.thumbHeight);
        item.image = imageThumbnails->get(fullPath, box);
    } else {
        // 没有注入来源时：照旧先把位图解出来。已存图片按缩略图上限解码（不按原图）。
        item.image = attachment_store::loadAttachmentImage(
            dataPath, entry.path, qMax(options.thumbWidth, options.thumbHeight));
    }
    return item;
}

/// **一项 → 行区里的一行**（语音播放条 / 其它文件行）。`assemble` 与增量插入共用这一份。
inline QWidget *rowWidgetOf(const attachment_area::Entry &entry, const QString &dataPath,
                            QWidget *parent, media_playback::MediaPlayback *playback,
                            media_playback::MediaPlaybackOwner *playbackOwner,
                            media_facts::MediaFactsMemo *mediaFacts)
{
    const QString fullPath = attachment_store::attachmentFullPath(dataPath, entry.path);
    QWidget *row = nullptr;
    if (entry.file.exists && isVoicePlaybackKind(entry.kind)) {
        // 文件还在的语音：**内联播放条**（就地播，是那同一个模型）。时长问会话内那份
        // 媒体事实备忘（与播放模型命中同一份，候选 4）。
        auto *player = new VoicePlayerRow(fullPath, playback, playbackOwner, mediaFacts, parent);
        if (entry.onRemove) {
            player->setRemoveHandler(entry.onRemove);
        }
        row = player;
    } else {
        // 其它文件与**一切丢了的**（含丢了的语音）：一行"图标 + 文件名 + 大小 / 文件找不到
        // 了"。`onRelocate` 只有丢失的已存项给得出。
        //
        // **事实由调用方给**（架构审查候选 05）：已存项带着这一轮量好的 exists + size；
        // 待存项没有"一轮"可依附，所以在这里**显式量一次**再传进去——行控件自己不再 stat。
        const attachment_file_facts::Facts facts =
            entry.origin == attachment_area::Origin::Pending
                ? attachment_file_facts::measure(fullPath)
                : entry.file;
        auto *file = new attachment_file_row::AttachmentFileRow(fullPath, facts, parent);
        if (entry.onRemove) {
            file->setRemoveHandler(entry.onRemove);
        }
        if (entry.onRelocate) {
            file->setRelocateHandler(entry.onRelocate);
        }
        row = file;
    }
    return row;
}

/// 一批项 → 两块内容。`owner` 是两块控件的 QWidget 父级（模板/预览控件它自己）；
/// `playback` 是那唯一一个播放模型（语音播放条订阅它，可为空 = 只显示时长、点不动）。
///
/// `imageThumbnails`（架构审查候选 1，可为空）是**图片缩略图的来源**：给了它、又是**只读档**
/// （卡片）时，已存图片只问**尺寸**（读文件头，`windows/ImageThumbnailMemo.h`），位图留到
/// 第一次绘制——于是"收起时藏起来的那几张、滚出视口的那几张"**一次都不解码**。
/// 为空 = 照旧先把位图解出来（编辑卡与待存预览走这一档：那两处用滚动区**裁切**，
/// "看不见"的判据不在控件这一层，懒解要另开一步）。
///
/// `mediaFacts`（架构审查候选 4 / 3，可为空）是**容器头的会话内备忘**：语音那一行建出来时要
/// 时长（不然它写着 `--:--`）、**视频那一项的几何与角标**也从它来，问它而不是自己 probe——
/// 于是它同时被播放模型、语音行、**卡片计划**（`TimelineWindow::buildRows`）与这里命中
/// （见 `windows/MediaFactsMemo.h`）。
///
/// `videoThumbnailsAsync`（架构审查候选 3 / ADR-0084，可为空）是**视频的异步抽帧来源**：
/// 三处（卡片、编辑卡、待存预览）都**不在控件构建/绘制里等解码器**——第一次绘制画占位，
/// 帧在抽帧线程上回来再 `update()`；`displaySize` 读不出时同样异步，用固定 16:9 兜底盒
/// （决定票 03 的硬约束："UI 线程永不等解码器"）。为空时也只画兜底，**绝不退回同步**。
///
/// 注意：视频这一档**没有**同步的"当场抽一帧"分支（实现票 03 已删除）。`mediaFacts` 只读
/// 容器头（不解码），占位的几何与时长从那里来。
/// `precomputedPlan`（架构审查候选 03，可为空）是**已经算好的分组结果**：卡片那一侧的计划
/// 里已经有一份 `attachment_rows::Plan`（估高与组装读同一份），这里不再用 `entries` 重新
/// 推导一遍。为空时走 `attachment_area::plan(entries)`（编辑卡 / 待存预览）。
inline Assembled assemble(const QList<attachment_area::Entry> &entries, const Options &options,
                          const AppContext &context, QWidget *owner,
                          media_playback::MediaPlayback *playback,
                          media_playback::MediaPlaybackOwner *playbackOwner,
                          ImageThumbnailMemo *imageThumbnails = nullptr,
                          media_facts::MediaFactsMemo *mediaFacts = nullptr,
                          const video_thumbs::AsyncFrameProvider &videoThumbnailsAsync = {},
                          const attachment_area::Plan *precomputedPlan = nullptr)
{
    const QString dataPath = context.dataPath;
    const attachment_area::Plan computed =
        precomputedPlan != nullptr ? *precomputedPlan : attachment_area::plan(entries);
    const attachment_area::Plan &plan = computed;
    Assembled assembled;
    // **懒解那一档只在只读档（卡片）的图片上**：编辑卡与待存预览用的是 `CappedScrollArea`
    // （**裁切**而不是 hide），"看不见"的判据不在控件这一层。视频三处一律异步（票 03）。
    // 分支在 `thumbnailItemOf()` 里（增量插入与这里共用同一份）。

    if (!plan.thumbnails.isEmpty()) {
        auto *strip = new ImageStrip(owner);
        Theme::setTransparentBackground(strip);
        strip->setReadOnly(!options.removable);
        strip->setMaxVisible(options.maxThumbnails);

        QVector<ImageStrip::Item> items;
        items.reserve(plan.thumbnails.size());
        // 键 → 这一项在 `plan.thumbnails` 里的位置。待存项用稳定 token（`Entry::key`），
        // 已存项留空、按它建出来的下标兜底——两条既有调用点的行为逐字不变。
        QHash<QString, int> thumbnailIndexByKey;
        for (const attachment_area::Entry &entry : plan.thumbnails) {
            ImageStrip::Item item = thumbnailItemOf(entry, options, context, imageThumbnails,
                                                    mediaFacts, videoThumbnailsAsync);
            item.key = entry.key.isEmpty() ? QString::number(items.size()) : entry.key;
            thumbnailIndexByKey.insert(item.key, items.size());
            items.append(item);
        }
        strip->setOnClick([plan, dataPath, owner, playback,
                           thumbnailIndexByKey](const QImage &, const QString &key) {
            const auto it = thumbnailIndexByKey.constFind(key);
            if (it != thumbnailIndexByKey.constEnd()) {
                openEntry(plan.thumbnails.at(*it), dataPath, owner, playback);
            }
        });
        if (options.removable) {
            strip->setOnRemove([plan, thumbnailIndexByKey](const QString &key) {
                const auto it = thumbnailIndexByKey.constFind(key);
                if (it != thumbnailIndexByKey.constEnd()
                    && plan.thumbnails.at(*it).onRemove) {
                    plan.thumbnails.at(*it).onRemove();
                }
            });
        }
        strip->setItems(items, options.thumbWidth, options.thumbHeight, options.thumbBackground,
                        options.removeSide, options.removeRadius, options.removeFontSize);

        assembled.overflowItems += strip->hiddenItems();
        if (strip->thumbnailCount() > 0) {
            assembled.thumbnails = strip;
        } else {
            // 一项都没建出来（图片全解不开）：别把空控件交出去占布局。
            strip->deleteLater();
        }
    }

    if (!plan.rows.isEmpty()) {
        auto *rowsArea = new QWidget(owner);
        Theme::setTransparentBackground(rowsArea);
        auto *rowsLayout = new QVBoxLayout(rowsArea);
        rowsLayout->setContentsMargins(0, 0, 0, 0);
        rowsLayout->setSpacing(0); // 行距由每一行自己的下边距让出（见 AttachmentFileRow.h）

        int visibleRows = 0;
        for (const attachment_area::Entry &entry : plan.rows) {
            // **待存录音**记的是相对数据目录的路径（`recordings/xxx.m4a`）；待存视频/其它文件是
            // 绝对原路径。行控件的建法在 `rowWidgetOf()` 里（增量插入与这里共用同一份）。
            QWidget *row = rowWidgetOf(entry, dataPath, rowsArea, playback, playbackOwner,
                                       mediaFacts);
            if (options.maxRows > 0 && visibleRows >= options.maxRows) {
                row->hide();
                assembled.overflowItems.append(row);
            }
            ++visibleRows;
            rowsLayout->addWidget(row);
        }
        assembled.rows = rowsArea;
    }

    return assembled;
}

} // namespace attachment_area_view
} // namespace jiwei
