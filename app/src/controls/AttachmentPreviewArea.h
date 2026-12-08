// **待存附件的排布**（票 12）：手上的那批"还没落盘 / 刚落盘的"附件在界面上长什么样。
//
// 为什么单独一个控件：时间线"添加"面板与快速记录窗都要摆这一批东西，而"摆成什么形状"正是
// 票 12 的验收之一（"排布与时间线添加面板一致（不是两套长相）"）。各写一份循环必然会分家——
// 一处按添加顺序、另一处把语音塞到末尾；一处语音是内联播放条、另一处是一行文件；
// 而那些分家**不会报错**，只会表现成"同一个录音在两个窗口长得不一样"。
//
// **排布这件事本身收在 `AttachmentAreaView`**（架构审查候选 5 / ADR-0042）：本控件只是
// "时间线添加面板与快速记录窗共用的那一份调用点"——把待存列表转成一批条目、转交给组装模块，
// 把两块内容按"最多 3 行、超出的在它自己那块里滚"（`CappedScrollArea`）摆出来。
// 三个渲染点（卡片 / 编辑卡 / 待存预览）因此共用同一套分组、顺序、键与"点开一项"。
//
// 排布口径（规格第 14 条，三处逐字共用）：
//   1. **缩略图排**：图片与视频**同排混排**（视频角上带时长、抽不出帧时回落成图标）；
//   2. **语音**：一条内联播放条（`VoicePlayerRow`）——在待存阶段就能当场听一遍；
//   3. **其它文件**：一行"图标 + 文件名 + 大小"（`AttachmentFileRow`）。
// 组内顺序都是添加顺序（规格第 15 条），缩略图在上、行在下。
//
// 它**不持有待存列表**（列表归窗口 / 待存管道那一侧：图 / 行之间的增删、落盘、录音文件的
// 去留都是那边的事），只负责"给我这一批，我摆出来"，并把"点了 / 删了哪一项"（按下标）报回去。
//
// **两块内容的控件每次重建**（一条 entries 列表 → 一对新控件；老的那一对先摘再 `deleteLater`
// ——本函数可能正从某一行自己的槽里进来）。但两个访问口（`thumbnailStrip()` / `fileArea()`）
// **恒不为空**：没有内容的那些由一对"空的"顶上（探针一直按不为空读它们）。
//
// **缩略图排最多显示 3 行，超出的在它自己那块里滚**（用户点名：一次挂十几张时不要把窗口
// 撑到屏幕外）。所以缩略图排外面套了一层滚动区（`CappedScrollArea`）：
//   - 内容 ≤ 3 行 → 滚动区高度 = 内容高度，**与从前一模一样**（没有滚动条、没有多余留白）；
//   - 内容 > 3 行 → 滚动区钉在 3 行高，多出来的在内部滚（竖直滚动条按需出现，与列表同一根）。
//
// **探针可读性**：缩略图排与文件行两处都按 `findChildren` 找得到（`ImageStrip` 与
// `AttachmentFileRow` 都带 Q_OBJECT）；语音那几条按 `jiweiVoicePlayerRow` 找。
#pragma once

#include "appcontext.h"
#include "controls/AttachmentAreaView.h" // 组装（分组 / 顺序 / 键 / 点开的默认全在那一处）
#include "controls/AttachmentRowChassis.h" // 附件行的几何（"最多 3 行"的每行高从它算）
#include "controls/CappedScrollArea.h" // "最多 3 行、超出的内部滚"（几处共用这一份）
#include "controls/CustomComboBox.h" // 两窗共用的预览版式常量（kPreviewInset / k*PreviewImage*）
#include "controls/HoverEffects.h"   // ThinScrollBar（与时间线列表同一根滚动条）
#include "controls/ImageStrip.h"
#include "theme/Theme.h"
#include "windows/AttachmentFileRow.h"
#include "windows/MediaPlayback.h"
#include "windows/TimelineRows.h"
#include "windows/VoicePlayerRow.h"
#include "windows/video_thumbs.h" // AsyncFrameProvider（待存预览的视频帧异步来源）

#include <QScrollArea>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>

namespace jiwei
{

namespace attachment_preview_area
{

/// 缩略图排**最多显示几行**（超出的在内部滚）。用户点名：3 行。
inline constexpr int kMaxVisibleRows = 3;

} // namespace attachment_preview_area

class AttachmentPreviewArea : public QWidget
{
    // 带 Q_OBJECT：探针要能按类型找到它（与 `ImageStrip` / `AttachmentFileRow` 同一条理由）。
    Q_OBJECT

public:
    /// 两窗**唯一不同**的几处版式（版式里真实存在的差异，见 README 的"共用同一套件"）：
    /// 缩略图上限（快速记录 120x80、时间线 150x100）、缩略图底色，以及几处间隙
    /// （快速记录窗的上间隙是 0——那边输入框自己带 16 的内边距）。**排布本身没有参数**。
    struct Spec
    {
        int thumbnailWidth = kTimelinePreviewImageWidth;
        int thumbnailHeight = kTimelinePreviewImageHeight;
        ThemeColor thumbnailBackground = ThemeColor::SecondaryBackground;
        int inset = kPreviewInset;              // 左右内缩（见 CustomComboBox.h 里那 24 的来由）
        int topGap = kPreviewItemMargin;        // 上接输入框的间隙
        int bottomGap = kPreviewItemMargin;     // 下接按钮行的间隙
    };

    explicit AttachmentPreviewArea(const AppContext &context, QWidget *parent = nullptr)
        : QWidget(parent)
        , m_context(context)
    {
        setObjectName(QStringLiteral("jiweiAttachmentPreview"));
        Theme::setTransparentBackground(this);
        m_layout = new QVBoxLayout(this);
        m_layout->setContentsMargins(m_spec.inset, m_spec.topGap, m_spec.inset, m_spec.bottomGap);
        m_layout->setSpacing(0);

        // 缩略图排住在一层"最多 3 行"的容器里（`CappedScrollArea`，与编辑卡、卡片共用那一份）：
        // 内容 ≤3 行时与从前一模一样，多了才在它自己那块里滚。内容控件每次 `setPending` 重建
        // （见文件头），这里只把容器建好。
        m_thumbsScroll = new CappedScrollArea(this);
        m_thumbsScroll->setObjectName(QStringLiteral("jiweiPreviewThumbsScroll"));
        m_thumbsScroll->setMaxRows(attachment_preview_area::kMaxVisibleRows,
                                   m_spec.thumbnailHeight + kPreviewItemMargin);
        m_layout->addWidget(m_thumbsScroll);

        // 行（语音的播放条 + 其它文件）自成一块：缩略图排下面是它们，组内按添加顺序。
        // 同样**最多 3 行**（一行 44 = 行高 36 + 行距 8，与两种附件行逐字相同）。
        m_fileScroll = new CappedScrollArea(this);
        m_fileScroll->setObjectName(QStringLiteral("jiweiPreviewFileScroll"));
        m_fileScroll->setMaxRows(attachment_preview_area::kMaxVisibleRows,
                                 attachment_row_chassis::kRowHeight + attachment_row_chassis::kRowGap);
        m_layout->addWidget(m_fileScroll);

        setVisible(false);
        // 先把"空的一对"摆好：两个访问口（`thumbnailStrip()` / `fileArea()`）从此恒不为空
        // （探针与窗口一直按这个约定读它们；真正的内容由窗口随后 `setPending`）。
        setPending({});
    }

    /// 版式参数（构造之后要改的话得在第一次 `setPending` 之前；之后改只影响后续重建）。
    void setSpec(const Spec &spec)
    {
        m_spec = spec;
        m_layout->setContentsMargins(spec.inset, spec.topGap, spec.inset, spec.bottomGap);
        m_thumbsScroll->setMaxRows(attachment_preview_area::kMaxVisibleRows,
                                   m_spec.thumbnailHeight + kPreviewItemMargin);
    }

    /// 视频帧的**异步来源**（可为空 = 视频只画占位"图标 + 时长"，挂载不受影响）。
    /// 待存预览与编辑卡都不在 UI 线程等解码器（实现票 03）：第一次绘制只发请求、画占位，
    /// 帧在抽帧线程上回来再补进这一格。
    void setAsyncThumbnailProvider(video_thumbs::AsyncFrameProvider provider)
    {
        m_thumbnailsAsync = std::move(provider);
    }

    /// "当前在响的是谁"那个模型（语音播放条订阅它；为空 = 播放条只显示时长、点不动）。
    void setVoicePlayback(media_playback::MediaPlayback *playback) { m_playback = playback; }
    /// 起播窗的稳定身份（决定票 07）：预览里的语音播放条把点击记在这一扇窗名下。
    void setPlaybackOwner(media_playback::MediaPlaybackOwner *owner) { m_playbackOwner = owner; }

    /// 容器头的**会话内备忘**（候选 4）：待存区里那几条语音播放条要时长时问它，与窗口级的
    /// 播放模型命中同一份（见 `windows/MediaFactsMemo.h`；为空 = 每次都读一遍）。
    void setMediaFacts(media_facts::MediaFactsMemo *mediaFacts) { m_mediaFacts = mediaFacts; }

    /// 用户点了某一项右上角的 ×：`key` 是**待存项的稳定键**（`pendingAttachmentKey`，候选 05b）。
    /// 删一项的规矩仍在 `attachment_pipeline::removePendingFromList`（自产且已落盘的要先问
    /// 一句）；调用方拿着这个键现场换算下标，插入 / 删除别项不会让它指错。
    /// （"点开一项"不走这里：那是组装模块的**默认**——图片进查看器、视频进播放窗。）
    void setRemoveHandler(std::function<void(const QString &)> handler)
    {
        m_onRemove = std::move(handler);
    }

    /// 摆出这一批待存项。空列表 = 整块隐藏。
    ///
    /// **同一批内容不再重建**：滚动、切筛选、数据变更 tick 都会让窗口重建行，但它们不改待存
    /// 列表；早退掉这一下，滚动时就不会每格创建/销毁一对空控件（`previewRebuilds()` 是判据）。
    void setPending(const QList<PendingAttachment> &pending)
    {
        if (m_hasShownPending && sameShownPending(pending)) {
            return;
        }
        m_hasShownPending = true;
        m_shownPending = pending;
        ++m_rebuildCount;

        // 一项条目：出处 = 待存（位图随项带着、没有"重新定位"）；"从条目移除"按**稳定键**
        // 回报给窗口（候选 05b：列表里可能有内容相同的两项，按值会认错；按下标又会随插入 /
        // 删除移位）。`entryOfPending` 已经把 token 放进 `entry.key`。
        QList<attachment_area::Entry> entries;
        entries.reserve(pending.size());
        for (const PendingAttachment &item : pending) {
            attachment_area::Entry entry = attachment_area::entryOfPending(item);
            entry.onRemove = [this, key = entry.key]() { requestRemove(key); };
            entries.append(entry);
        }

        attachment_area_view::Options options;
        options.thumbWidth = m_spec.thumbnailWidth;
        options.thumbHeight = m_spec.thumbnailHeight;
        options.thumbBackground = m_spec.thumbnailBackground;
        options.removable = true; // 待存区每一项都能删（右上角 ×）
        // 溢出（最多 3 行）在这一处是"内部滚"——它归 `CappedScrollArea`，不属于组装。
        //
        // 组装出来的两块内容的父级与"点开一项"的属主：**顶层窗口**（与从前那两个手回调
        // 传的 `this` 一致——它们都在窗口上）；还没挂到窗口上时退回本控件（只影响父级）。
        QWidget *owner = window() != nullptr ? window() : this;
        const attachment_area_view::Assembled assembled = attachment_area_view::assemble(
            entries, options, m_context, owner, m_playback, m_playbackOwner, nullptr, m_mediaFacts,
            m_thumbnailsAsync);

        // 老内容退役：**先摘再 `deleteLater`**——本函数可能正从某一行自己的槽里进来
        // （行内菜单 / ✕ → 窗口改列表 → 重建预览），同步 delete 会踩到自己。
        // **先摘掉还没送达的取帧请求**（票 03）：用户刚取消的那一项不必再排在抽帧线程上。
        if (QWidget *old = m_thumbsScroll->takeContent()) {
            if (auto *strip = qobject_cast<ImageStrip *>(old)) {
                strip->cancelPendingFrames();
            }
            old->setParent(nullptr);
            old->deleteLater();
        }
        if (QWidget *old = m_fileScroll->takeContent()) {
            old->setParent(nullptr);
            old->deleteLater();
        }

        m_thumbs = assembled.thumbnails != nullptr ? assembled.thumbnails : emptyStrip();
        m_thumbs->setObjectName(QStringLiteral("jiweiPreviewThumbs"));
        // **这一排的点击 / 删除都按 token 认项**（候选 05b）：覆盖组装模块按"当时那一批"
        // 绑定的回调——增量插入之后，新项的键不在旧 map 里，必须回本控件按当前 `m_shownPending`
        // 现查。缩略图控件自己的回调每次都读 `ImageStrip::m_onClick/m_onRemove`，所以覆盖有效。
        wireThumbnailStrip();
        m_thumbsScroll->setContent(m_thumbs, [this](int width) {
            m_thumbs->pinHeightForWidth(width);
            return m_thumbs->height();
        });

        m_fileArea = assembled.rows != nullptr ? assembled.rows : emptyRowsArea();
        m_fileArea->setObjectName(QStringLiteral("jiweiPreviewFileArea"));
        m_fileScroll->setContent(m_fileArea, [this](int) {
            const int needed =
                m_fileArea->layout() != nullptr ? m_fileArea->layout()->minimumSize().height() : 0;
            m_fileArea->setFixedHeight(needed);
            return needed;
        });

        setVisible(!pending.isEmpty());
    }

    /// **增量加一项待存附件**（候选 05b）：只建这一格（缩略图或一行），不整排 `setPending()`
    /// 重建。`index` 是它在待存列表里的位置（调用方已把项插进自己的列表）。
    ///
    /// 缩略图走 `ImageStrip::insertItem()`（只新建 1 个控件）；语音 / 其它文件往行区
    /// `insertWidget()` 一行。两块的顺序都保持"添加顺序"（缩略图与行各自组内有序）。
    void insertPending(int index, const PendingAttachment &pending)
    {
        if (insertPendingAt(index, pending)) {
            ++m_insertCount;
            refreshContent();
        }
    }

    /// **一次加一批**（拖入 / 多选很多图片）：逐项建控件，但整批只重算一次高度与可见性。
    /// 原先调用方循环 `insertPending()`，N 张图会触发 N 次 `CappedScrollArea::refresh()`
    /// （每次都重排布局），批量越大越明显。
    void insertPendingBatch(int firstIndex, const QList<PendingAttachment> &pending)
    {
        if (pending.isEmpty()) {
            return;
        }
        if (!m_hasShownPending) {
            setPending(pending);
            m_insertCount += pending.size();
            return;
        }
        int inserted = 0;
        for (int i = 0; i < pending.size(); ++i) {
            if (insertPendingAt(firstIndex + i, pending.at(i))) {
                ++inserted;
            }
        }
        if (inserted > 0) {
            m_insertCount += inserted;
            refreshContent();
        }
    }

    /// **后台小图回来了**：按稳定键换掉那一格的占位图。列表与控件都按当前状态现查，
    /// 用户已经删掉 / 面板已经换了一批时返回 false，不动任何控件。
    bool setPendingPreview(const QString &key, const QImage &preview)
    {
        if (preview.isNull()) {
            return false;
        }
        const int index = pendingIndexOfKey(m_shownPending, key);
        if (index < 0) {
            return false;
        }
        PendingAttachment &item = m_shownPending[index];
        if (item.previewReady && item.preview.cacheKey() == preview.cacheKey()) {
            return false;
        }
        item.preview = preview;
        item.previewReady = true;
        if (isThumbnailAttachmentKind(item.kind) && m_thumbs != nullptr) {
            m_thumbs->setItemImage(key, preview);
        }
        return true;
    }

    /// **增量删一项待存附件**（候选 05b）：按稳定键找到当前下标，只拆那一格。
    /// 找不到（重复点击 / 列表已被换掉）返回 false，不动任何控件。
    bool removePending(const QString &key)
    {
        const int index = pendingIndexOfKey(m_shownPending, key);
        if (index < 0) {
            return false;
        }
        if (isThumbnailAttachmentKind(m_shownPending.at(index).kind)) {
            m_thumbs->removeByKey(key);
        } else if (auto *layout = qobject_cast<QVBoxLayout *>(m_fileArea->layout())) {
            int ordinal = 0;
            for (int i = 0; i < index; ++i) {
                if (!isThumbnailAttachmentKind(m_shownPending.at(i).kind)) {
                    ++ordinal;
                }
            }
            if (QLayoutItem *item = layout->takeAt(ordinal)) {
                if (QWidget *widget = item->widget()) {
                    widget->setParent(nullptr);
                    widget->deleteLater();
                }
                delete item;
            }
        }
        m_shownPending.removeAt(index);
        ++m_removeCount;
        refreshContent();
        return true;
    }

    /// 探针：缩略图排（几项、几何、抽帧结果）。**恒不为空**（没有内容时是一对"空的"里的那只）。
    ImageStrip *thumbnailStrip() const { return m_thumbs; }
    /// 探针：行那一块（语音播放条与其它文件行都在里面）。恒不为空（同上）。
    QWidget *fileArea() const { return m_fileArea; }
    /// 探针：装缩略图排的那层容器（"最多 3 行、超出的内部滚"就是它）。
    CappedScrollArea *thumbnailScroll() const { return m_thumbsScroll; }
    /// 探针：装附件行那一块的容器（同上）。
    CappedScrollArea *fileScroll() const { return m_fileScroll; }
    /// 探针：`setPending` **真的重建了几次**（同一批内容早退不计）。
    int previewRebuilds() const { return m_rebuildCount; }
    /// 探针：走增量入口插 / 删了几项（候选 05b；它们**不**增加 `previewRebuilds`）。
    int previewInserts() const { return m_insertCount; }
    int previewRemoves() const { return m_removeCount; }

protected:
    /// 这一块自己的宽度变了 → 视口宽度变了 → 行数变了 → 高度要重算
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (m_thumbsScroll != nullptr) {
            m_thumbsScroll->refresh();
        }
        if (m_fileScroll != nullptr) {
            m_fileScroll->refresh();
        }
    }

private:
    /// `insertPending()` / `insertPendingBatch()` 共用的一格插入（**不刷新**：批量时由调用方
    /// 在最后统一 refresh 一次）。
    bool insertPendingAt(int index, const PendingAttachment &pending)
    {
        if (!m_hasShownPending) {
            // 还没摆过任何一批：退回整份重建（构造函数已经摆过一次空批，这里基本走不到）。
            setPending({pending});
            return true;
        }
        index = qBound(0, index, m_shownPending.size());
        const attachment_area::Entry entry = entryForPending(pending);
        bool created = false;
        if (isThumbnailAttachmentKind(pending.kind)) {
            int ordinal = 0;
            for (int i = 0; i < index; ++i) {
                if (pendingShowsThumbnail(m_shownPending.at(i))) {
                    ++ordinal;
                }
            }
            const attachment_area_view::Options options = stripOptions();
            ImageStrip::Item item = attachment_area_view::thumbnailItemOf(
                entry, options, m_context, nullptr, m_mediaFacts, m_thumbnailsAsync);
            item.key = entry.key;
            created = m_thumbs->insertItem(ordinal, item, options.thumbWidth, options.thumbHeight,
                                           options.thumbBackground, options.removeSide,
                                           options.removeRadius, options.removeFontSize);
        } else if (auto *layout = qobject_cast<QVBoxLayout *>(m_fileArea->layout())) {
            int ordinal = 0;
            for (int i = 0; i < index; ++i) {
                if (!isThumbnailAttachmentKind(m_shownPending.at(i).kind)) {
                    ++ordinal;
                }
            }
            QWidget *row = attachment_area_view::rowWidgetOf(
                entry, m_context.dataPath, m_fileArea, m_playback, m_playbackOwner, m_mediaFacts);
            layout->insertWidget(ordinal, row);
            created = row != nullptr;
        }
        // 图片没建出格子（连占位图都没有——理论上进不来）时不把列表撑大：预览与数据一一对应，
        // 否则后续按下标算缩略图序号会错位。
        if (created) {
            m_shownPending.insert(index, pending);
        }
        return created;
    }

    /// 同一批的判据：**内容相等 + token 相等**。内容相等保留"滚动 / 数据 tick 不重建"的
    /// 既有行为；token 相等排除"同内容替换了另一项"（`operator==` 按去重口径故意不看 token，
    /// 这里不能用它单独决定要不要重建）。
    bool sameShownPending(const QList<PendingAttachment> &pending) const
    {
        if (pending.size() != m_shownPending.size()) {
            return false;
        }
        for (int i = 0; i < pending.size(); ++i) {
            if (pending.at(i).token != m_shownPending.at(i).token
                || !(pending.at(i) == m_shownPending.at(i))) {
                return false;
            }
        }
        return true;
    }

    /// 待存项 → 组装用的一项（稳定键 + 按 token 回报的删除回调）。
    attachment_area::Entry entryForPending(const PendingAttachment &pending)
    {
        attachment_area::Entry entry = attachment_area::entryOfPending(pending);
        entry.onRemove = [this, key = entry.key]() { requestRemove(key); };
        return entry;
    }

    /// 这一项在当前预览里**真的占一格缩略图**吗？视频恒占（没帧也画兜底）；
    /// 图片要至少有一份位图（原图或候选 05 的小图）——与 `ImageStrip::createWidget` 的跳过
    /// 判据一致。增量插入数位置时只数真的占格的，避免"解不开的图"把下标算歪。
    static bool pendingShowsThumbnail(const PendingAttachment &pending)
    {
        if (!isThumbnailAttachmentKind(pending.kind)) {
            return false;
        }
        return pending.kind == AttachmentKind::kVideo || !pending.image.isNull()
               || !pending.preview.isNull();
    }

    /// 缩略图排的版式（与 `setPending` 里那一份逐字相同）。
    attachment_area_view::Options stripOptions() const
    {
        attachment_area_view::Options options;
        options.thumbWidth = m_spec.thumbnailWidth;
        options.thumbHeight = m_spec.thumbnailHeight;
        options.thumbBackground = m_spec.thumbnailBackground;
        options.removable = true; // 待存区每一项都能删（右上角 ×）
        return options;
    }

    /// 把缩略图排的点击 / 删除换成**按当前待存列表现查**的实现（见 `setPending` 里那段）。
    void wireThumbnailStrip()
    {
        if (m_thumbs == nullptr) {
            return;
        }
        m_thumbs->setOnClick([this](const QImage &, const QString &key) {
            const int index = pendingIndexOfKey(m_shownPending, key);
            if (index < 0) {
                return;
            }
            const attachment_area::Entry entry = entryForPending(m_shownPending.at(index));
            QWidget *owner = window() != nullptr ? window() : this;
            attachment_area_view::openEntry(entry, m_context.dataPath, owner, m_playback);
        });
        m_thumbs->setOnRemove([this](const QString &key) { requestRemove(key); });
    }

    void requestRemove(const QString &key)
    {
        if (m_onRemove) {
            m_onRemove(key);
        }
    }

    /// 插 / 删之后把两块内容的高度与可见性重新钉一次（内容 <=3 行时与裸控件一模一样）。
    void refreshContent()
    {
        if (m_thumbsScroll != nullptr) {
            m_thumbsScroll->refresh();
        }
        if (m_fileScroll != nullptr) {
            m_fileScroll->refresh();
        }
        setVisible(!m_shownPending.isEmpty());
    }

    /// 空档：两块控件的"没有内容"版本（访问口恒不为空的兑现处）。它们自身不占地方
    /// （隐藏 + 高度 0），滚动区据此把自己也收起来。
    ImageStrip *emptyStrip()
    {
        auto *strip = new ImageStrip(this);
        strip->setVisible(false);
        strip->setFixedHeight(0);
        return strip;
    }

    QWidget *emptyRowsArea()
    {
        auto *area = new QWidget(this);
        Theme::setTransparentBackground(area);
        auto *layout = new QVBoxLayout(area);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        area->setVisible(false);
        return area;
    }

    const AppContext &m_context;
    Spec m_spec;
    QVBoxLayout *m_layout = nullptr;
    /// 当前那一只缩略图排（每次 `setPending` 换一只；空的由 `emptyStrip()` 顶）
    ImageStrip *m_thumbs = nullptr;
    /// 装缩略图排的"最多 3 行"容器（见文件头）
    CappedScrollArea *m_thumbsScroll = nullptr;
    /// 当前那一块行区（每次 `setPending` 换一块；空的由 `emptyRowsArea()` 顶）
    QWidget *m_fileArea = nullptr;
    /// 装附件行那一块的同类容器（同样最多 3 行）
    CappedScrollArea *m_fileScroll = nullptr;
    /// 视频帧的异步来源（票 03）：待存预览不在 UI 线程等解码器。
    video_thumbs::AsyncFrameProvider m_thumbnailsAsync;
    media_playback::MediaPlayback *m_playback = nullptr;
    media_playback::MediaPlaybackOwner *m_playbackOwner = nullptr;
    /// 容器头的会话内备忘（语音播放条要时长时问它；见 `windows/MediaFactsMemo.h`）。**不持有**。
    media_facts::MediaFactsMemo *m_mediaFacts = nullptr;
    std::function<void(const QString &)> m_onRemove;
    /// 上一次摆出来的那批（用于"同一批不重建"；`QImage` 是隐式共享，留着不会复制像素）。
    QList<PendingAttachment> m_shownPending;
    bool m_hasShownPending = false;
    int m_rebuildCount = 0;
    /// 增量插入 / 删除的次数（候选 05b 探针；整份 `setPending` 不计）。
    int m_insertCount = 0;
    int m_removeCount = 0;
};

} // namespace jiwei
