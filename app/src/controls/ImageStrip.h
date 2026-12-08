// 缩略图条：把「一组待显示图片 → 一排可点/可删的缩略图」这件事收成一个控件。
//
// 它存在的理由只有两条，但两条都实测踩过：
//
//   1. **高度必须跟着内容走**。内部是 `FlowLayout`（每项自身带 8px 右下边距），而
//      `FlowLayout::minimumSize()` 只报"单项最大尺寸"、不报"总高"——父布局于是按这个偏小的
//      数字分配空间，缩略图会被**裁掉**（实测：编辑卡里的图片区只分到 88px，而 180x120 的
//      缩略图要 128px，用户看到的就是"插了图片但没有预览"）。这里在填充之后显式算一次所需
//      高度并写进 `setFixedHeight()`，父布局就不可能再压缩它。
//   2. **两处用的是同一套版式**。时间线的"添加"面板（`m_pendingAttachments`）与行内编辑卡
//      （编辑会话的 kept + pending）此前各写了一份几乎逐字相同的循环；
//      差异只有"删除时该记什么"这一点，所以那一点交给调用方的回调，其余共用。
//      票 05 起**一项可以是图片也可以是视频**（`Item::kind`）：视频用 `VideoThumb`
//      （时长角标、抽不出帧时画图标兜底），图片仍用 `RemovableThumb`。
//
// **票 12 起它也是三个渲染点共用的那一条**（附件区，ADR-0042）：`AttachmentAreaView` 按
// "可删 / 只读"两档建它——**只读档**（卡片那一排）建 `EntryImageThumb`（没有 ×）与不带 × 的
// `VideoThumb`；**可删档**（行内编辑卡、待存预览）照旧。卡的"收起 + 展开更多"靠 `setMaxVisible`：
// 超出的项 `hide()` 掉（FlowLayout 不给隐藏项留位置）并交给 `hiddenItems()`——展开只切可见性，
// 不重建、不重解码。
//
// `快速记录窗` 与 `时间线窗` 里的条目列表 + 流式布局
// （那份也是两处各写一遍，本控件就是把这件重复收掉）。
//
// **实现约束（血泪）**：布局只在**构造函数**里建一次，之后只往里面增删缩略图。此前每次
// `setItems()` 都 `delete layout(); new FlowLayout(this, …)`，结果是 `layout()` 变成
// nullptr、缩略图一个都进不去（实测报告：`imageArea geom=100x0 minHint=-1x-1 thumbs=0`）。
#pragma once

#include "controls/FlowLayout.h"
#include "windows/ThumbnailWidgets.h" // RemovableThumb / EntryImageThumb / VideoThumb

#include <QImage>
#include <QList>
#include <QResizeEvent>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <functional>

namespace jiwei
{

/// 缩略图控件的进程内计数（只服务探针，与 `pending_preview` / `video_thumbs::decoderCalls()`
/// 同一条约定）：建了几个、拆了几个。候选 05b 用它量"加第 N 张到底新建了多少个控件"——
/// 改前每次 `setItems()` 整排重装，第 N 张会建 N 个；改后增量插入只建 1 个。
namespace image_strip_probe
{
inline int g_created = 0;
inline int g_removed = 0;
inline int created() { return g_created; }
inline int removed() { return g_removed; }
} // namespace image_strip_probe

class ImageStrip : public QWidget
{
    // 带 Q_OBJECT：探针要能按类型找到它（`findChild<ImageStrip*>()`），也方便以后给它加信号。
    Q_OBJECT

public:
    /// 一项：`image` 是要显示的位图（视频是**抽到的那一帧**，抽不出时为空），
    /// `key` 是回调时回传给调用方的标识。
    ///
    /// `key` 只对调用方有意义——"添加"面板用不上（删了就没了），附件区（`AttachmentAreaView`）
    /// 用它认项：**键就是 entries 里的下标**（同一个路径可以是不同类别的两项，按下标不会认错）。
    /// `kind` 决定用哪个缩略图控件：图片是 `RemovableThumb`（只读档是 `EntryImageThumb`）、
    /// 视频是 `VideoThumb`（带时长角标、抽不出帧时画图标兜底）。
    struct Item
    {
        int kind = AttachmentKind::kImage;
        QImage image;
        qint64 durationMs = -1; // 视频：时长（角上那两个字），-1 = 还没量出来
        /// 视频的磁盘原路径（引用型）——挂到控件上供探针/排查读（图片是自产、没有它）。
        QString path;
        QString key;
        /// **懒解档**（架构审查候选 1，只读条那一路）：`bodySize` 已经算好（图片只读文件头），
        /// 位图留到**第一次绘制**时才经 `load` 要。`load` 为空 = 位图就在 `image` 里
        /// （待存图片是内存里的位图、视频帧已经抽好，以及没有注入来源时的兜底）。
        std::function<QImage()> load;
        /// **视频的异步抽帧档**（架构审查候选 3 / ADR-0084）：三处（卡片、编辑卡、待存预览）
        /// 都不在绘制里等解码器——第一次绘制发请求、画占位，帧回来再 `update()`。
        /// 为空 = 只画占位（16:9 兜底 + 时长），**绝不退回同步解码**。
        /// 图片仍用 `load`。
        video_thumbs::AsyncFrameLoader asyncLoad;
        QSize bodySize;
    };

    explicit ImageStrip(QWidget *parent = nullptr) : QWidget(parent)
    {
        // 布局**只建这一次**（见文件头"实现约束"）。自身不设边距与间距：两处调用方的外层
        // 都按各自版式留好了内缩（添加面板 16/8、编辑卡 0/8），项间距全部来自缩略图自身的
        // itemMargin（边框外边距="0,0,8,8"）。
        m_flow = new FlowLayout(this, 0, 0, 0);
        m_flow->setContentsMargins(0, 0, 0, 0);
    }

    /// 用户点了某项右上角的 ×。控件本身不碰任何数据，只报事件。
    void setOnRemove(std::function<void(const QString &key)> handler)
    {
        m_onRemove = std::move(handler);
    }

    /// 用户点了缩略图本体（不是 ×）：打开那一项（附件区里由 `attachment_area_view` 接）。
    void setOnClick(std::function<void(const QImage &image, const QString &key)> handler)
    {
        m_onClick = std::move(handler);
    }

    /// **只读档**：图片建 `EntryImageThumb`、视频建不带 × 的 `VideoThumb`（卡片那一排是"读"
    /// 的一侧，没有可删的东西）。默认 false（编辑卡与待存预览：每一项右上角一颗 ×）。
    void setReadOnly(bool readOnly) { m_readOnly = readOnly; }

    /// **只显示前 n 项**（>0 时）：其余 `hide()` 掉并交给 `hiddenItems()`（它们留在控件里——
    /// 展开只切可见性，不重建、不重解码）。默认 -1 = 全显示。卡片的"收起 + 展开更多"用它。
    void setMaxVisible(int maxVisible) { m_maxVisible = maxVisible; }

    /// 被 `setMaxVisible` 藏起来的那些项（顺序 = 输入顺序）。调用方切换展开态时对它们
    /// `setVisible()`，再让本控件按当前宽度重算高度（`pinHeightForWidth`）。
    QList<QWidget *> hiddenItems() const { return m_hidden; }

    /// 摘掉本控件上**所有还没送达**的取帧请求（实现票 03）。把整条缩略图排交出去 / 退役时
    /// 调用：控件本身可能还要走 `deleteLater`，但用户已经取消的待存项不该继续占着队列。
    void cancelPendingFrames()
    {
        if (m_flow == nullptr) {
            return;
        }
        for (int i = 0; i < m_flow->count(); ++i) {
            if (QLayoutItem *item = m_flow->itemAt(i)) {
                if (QWidget *widget = item->widget()) {
                    cancelVideoFrame(widget);
                }
            }
        }
    }

    /// 重建全部缩略图。版式参数是几处唯一不同的地方；两档（只读 / 可删）与"只显示前 n 项"
    /// 见上面那两个 setter。**一项都没建出来**（图片全解不开 / 全被只读档拒绝）时整条隐藏。
    void setItems(const QVector<Item> &items, int maxWidth, int maxHeight, ThemeColor background,
                  int removeSide, int removeRadius, int removeFontSize)
    {
        Q_ASSERT(m_flow != nullptr);
        // 清场：布局项要自己摘（`QLayout` 析构只删项、不删控件），控件 `deleteLater`。
        // 不能同步 delete：本函数可能正从某个缩略图的 × —— 它的子控件 —— 的 clicked 槽里进来。
        // **先摘掉还没送达的取帧请求**（实现票 03）：控件要等下一轮事件循环才真的析构，
        // 而"移除 / 取消待存项"应当当场生效；已开始的那次解码仍把结果记进备忘。
        while (m_flow->count() > 0) {
            QLayoutItem *item = m_flow->takeAt(0);
            QWidget *widget = item != nullptr ? item->widget() : nullptr;
            delete item;
            if (widget != nullptr) {
                ++image_strip_probe::g_removed;
                cancelVideoFrame(widget);
                widget->setParent(nullptr);
                widget->deleteLater();
            }
        }
        for (const Item &item : items) {
            if (QWidget *widget = createWidget(item, maxWidth, maxHeight, background, removeSide,
                                               removeRadius, removeFontSize)) {
                m_flow->addWidget(widget);
            }
        }
        applyHiddenState();

        if (m_flow->count() - m_hidden.size() <= 0) {
            setVisible(false);
            setFixedHeight(0);
            return;
        }
        setVisible(true);
        // **关键的一步**：把"流式布局在当前宽度下要占多高"写成**固定**高度。
        //
        // 用 `setFixedHeight` 而不是 `setMinimumHeight`：只设最小高度时，上游任何一层布局在
        // 空间不足时都会照样压缩它（实测卡片需要 267px 却只拿到 227px，缩略图被裁掉、按钮行
        // 还压在图片上）。固定高度把"这一条要多高"变成硬约束，父布局只能让卡片长高。
        // 宽度变化时每行能放几个会变，所以 `resizeEvent` 里重算（见下）。
        syncHeightToContent(width());
        // 再**延后一拍**算一次：这一条可能是隐藏着被填内容的（布局不会给隐藏控件摆位置，
        // `width()` 还是旧的），那时算出来的行数偏少——等这一拍过去，真实宽度就定了。
        QTimer::singleShot(0, this, [this]() { syncHeightToContent(width()); });
        updateGeometry();
    }

    /// **增量插一格**（候选 05b）：只建这一项的缩略图控件，已挂着的那些原样留着。
    /// 待存预览加第 N 张就走这里——改前是 `setItems()` 整排重装，第 N 张要建 N 个控件。
    ///
    /// `index` 是缩略图排里的位置（不是待存列表的下标；行区那些不在这里）。超出范围时
    /// 钳到两端。图片解不开 / 被只读档拒绝时返回 false（一个控件都没建）。
    bool insertItem(int index, const Item &item, int maxWidth, int maxHeight, ThemeColor background,
                    int removeSide, int removeRadius, int removeFontSize)
    {
        Q_ASSERT(m_flow != nullptr);
        QWidget *widget = createWidget(item, maxWidth, maxHeight, background, removeSide,
                                       removeRadius, removeFontSize);
        if (widget == nullptr) {
            return false;
        }
        m_flow->insertWidget(qBound(0, index, m_flow->count()), widget);
        applyHiddenState();
        if (m_flow->count() - m_hidden.size() <= 0) {
            setVisible(false);
            setFixedHeight(0);
        } else {
            setVisible(true);
            syncHeightToContent(width());
            // 与 `setItems()` 同一条：可能是隐藏着被插入的，真实宽度要等下一拍。
            QTimer::singleShot(0, this, [this]() { syncHeightToContent(width()); });
        }
        updateGeometry();
        return true;
    }

    /// **增量拆一格**（候选 05b）：只摘这一项，别的控件不动。`deleteLater` 的理由同
    /// `setItems()`（可能正从这一项自己的 × 槽里进来），取帧请求先当场摘掉。
    bool removeItemAt(int index)
    {
        if (m_flow == nullptr || index < 0 || index >= m_flow->count()) {
            return false;
        }
        QLayoutItem *layoutItem = m_flow->takeAt(index);
        QWidget *widget = layoutItem != nullptr ? layoutItem->widget() : nullptr;
        delete layoutItem;
        if (widget != nullptr) {
            ++image_strip_probe::g_removed;
            cancelVideoFrame(widget);
            widget->setParent(nullptr);
            widget->deleteLater();
        }
        applyHiddenState();
        if (m_flow->count() - m_hidden.size() <= 0) {
            setVisible(false);
            setFixedHeight(0);
        } else {
            setVisible(true);
            syncHeightToContent(width());
        }
        updateGeometry();
        return true;
    }

    /// 按稳定键找当前下标（找不到返回 -1）。待存预览的删除回调拿着 token 来，插入 / 删除
    /// 别项之后现场换算，不再依赖"第几项"。
    int indexOfKey(const QString &key) const
    {
        if (m_flow == nullptr) {
            return -1;
        }
        for (int i = 0; i < m_flow->count(); ++i) {
            QWidget *widget = m_flow->itemAt(i) != nullptr ? m_flow->itemAt(i)->widget() : nullptr;
            if (widget != nullptr
                && widget->property("jiweiImageStripKey").toString() == key) {
                return i;
            }
        }
        return -1;
    }

    bool removeByKey(const QString &key)
    {
        const int index = indexOfKey(key);
        return index >= 0 && removeItemAt(index);
    }

    /// **小图回来之后换掉这一格**（后台解码用）：只改一个控件，不重建整排。
    /// 占位格与真实小图按同一尺寸框建，正常不会改变行数；EXIF 旋转导致宽高互换时也照样
    /// 重算一次高度。找不到 key / 不是图片格返回 false。
    bool setItemImage(const QString &key, const QImage &image)
    {
        if (image.isNull()) {
            return false;
        }
        const int index = indexOfKey(key);
        if (index < 0) {
            return false;
        }
        QWidget *widget = m_flow->itemAt(index) != nullptr ? m_flow->itemAt(index)->widget() : nullptr;
        if (widget == nullptr) {
            return false;
        }
        if (auto *thumb = dynamic_cast<thumbnail_widgets::RemovableThumb *>(widget)) {
            thumb->setImage(image);
        } else if (auto *entry = dynamic_cast<thumbnail_widgets::EntryImageThumb *>(widget)) {
            entry->setImage(image);
        } else {
            return false;
        }
        m_flow->invalidate();
        syncHeightToContent(width());
        QTimer::singleShot(0, this, [this]() { syncHeightToContent(width()); });
        updateGeometry();
        return true;
    }

    bool isEmpty() const { return m_flow == nullptr || m_flow->count() == 0; }

    /// 当前挂着的缩略图数量（调试/探针用）。
    int thumbnailCount() const { return m_flow != nullptr ? m_flow->count() : 0; }

    /// 按**给定宽度**把高度钉到"流式布局需要多高"。
    ///
    /// 为什么要有这个入口（而不是只用 `width()`）：调用方可能把这一条放进滚动区，
    /// 而"缩略图排最终会拿到多宽"= 滚动区视口的宽度——那才是算行数用的宽度。
    /// 用 `width()` 会在**布局还没跑完**时算出一个偏少的行数（高度钉小了，多出来的行被裁掉），
    /// 而"只显示一排"正是用户报过的现象（见 `controls/AttachmentPreviewArea.h`）。
    void pinHeightForWidth(int width) { syncHeightToContent(width); }

    /// **只问不设**：在给定宽度下，流式布局需要多高（调用方据此决定"要不要滚、滚多高"）。
    int neededHeightForWidth(int width) const
    {
        if (m_flow == nullptr || m_flow->count() == 0) {
            return 0;
        }
        const int needed = m_flow->heightForWidth(qMax(1, width));
        return needed > 0 ? needed : m_flow->minimumSize().height();
    }

protected:
    /// 宽度变了 → 每行能放几个就变了 → 所需高度跟着变。
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        syncHeightToContent(event->size().width());
    }

    /// 上屏时再算一次：控件在**隐藏状态**下被填过内容时，`width()` 还是旧的
    /// （布局不会给隐藏的控件摆位置），那时算出来的行数会偏少。
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        syncHeightToContent(width());
    }

private:
    /// 建**一格**缩略图（`setItems()` 与 `insertItem()` 共用）。返回空 = 这一项不建：
    /// 图片是位图、必须有内容（`image.isNull()` 说明解码失败）；**懒解档**是那条例外——位图
    /// 还没解，但尺寸已经定下来，这一项照建（要到画的时候才缺像素）。视频**没有帧也要
    /// 显示**——那正是"回落成图标 + 时长"那条路（规格第 16 条）。
    QWidget *createWidget(const Item &item, int maxWidth, int maxHeight, ThemeColor background,
                          int removeSide, int removeRadius, int removeFontSize)
    {
        const bool lazyImage = m_readOnly && item.load != nullptr && item.bodySize.isValid();
        if (item.kind != AttachmentKind::kVideo && item.image.isNull() && !lazyImage) {
            return nullptr;
        }
        const QString key = item.key;
        QWidget *widget = nullptr;
        if (item.kind == AttachmentKind::kVideo) {
            // 视频三处同一条路（实现票 03）：尺寸来自容器头（`item.bodySize`；读不出时是
            // 16:9 兜底盒），第一次绘制只发请求、画占位，帧回来再 `update()`（ADR-0084）。
            // 没有异步来源时**只画占位**，不再退回"当场抽一帧"。
            thumbnail_widgets::VideoThumb *video = nullptr;
            if (item.asyncLoad != nullptr && item.bodySize.isValid()) {
                video = new thumbnail_widgets::VideoThumb(item.bodySize, item.durationMs,
                                                         item.asyncLoad, background, 8, 8, this);
                if (!m_readOnly) {
                    // 可删档（编辑卡 / 待存预览）：异步档上补那颗 ×。
                    video->enableRemoveButton(removeSide, removeRadius, removeFontSize);
                }
            } else {
                // 没有异步来源：只建占位（帧为空 → 16:9 兜底 + 图标 + 时长）。
                // 只读档 removeSide 传 0：`VideoThumb` 没有 × 就把那颗按钮整个不建。
                video = new thumbnail_widgets::VideoThumb(item.image, item.durationMs, maxWidth,
                                                         maxHeight, this, m_readOnly ? 0 : removeSide,
                                                         background, 8, removeRadius, removeFontSize,
                                                         4, 8);
            }
            ++image_strip_probe::g_created;
            video->setProperty("jiweiAttachmentPath", item.path);
            video->setProperty("jiweiImageStripKey", key);
            video->setClickHandler([this, key]() {
                if (m_onClick) {
                    m_onClick(QImage(), key);
                }
            });
            if (!m_readOnly) {
                video->setRemoveHandler([this, key]() {
                    if (m_onRemove) {
                        m_onRemove(key);
                    }
                });
            }
            widget = video;
        } else if (m_readOnly) {
            // 只读档的图片项：`EntryImageThumb`（探针按 `jiweiEntryImageThumb` 找它，
            // 与卡片上那一排同一类控件）——没有 ×，点一下照旧上报。
            //
            // **懒解档就在这里落地**（架构审查候选 1）：尺寸已由来源算好，位图留给第一次绘制。
            // 点开那一项要的是**原图**（查看器自己按路径解全尺寸），不是这张缩略图——
            // `AttachmentAreaView` 那条"打开一项"根本不看回调里这个位图，所以懒解档传空位图。
            auto *entry = lazyImage
                              ? new thumbnail_widgets::EntryImageThumb(item.bodySize, item.load,
                                                                       maxWidth, maxHeight,
                                                                       background, 8, 8, this)
                              : new thumbnail_widgets::EntryImageThumb(item.image, maxWidth,
                                                                       maxHeight, background, 8, 8,
                                                                       this);
            ++image_strip_probe::g_created;
            entry->setProperty("jiweiImageStripKey", key);
            entry->setClickHandler([this, image = lazyImage ? QImage() : item.image, key]() {
                if (m_onClick) {
                    m_onClick(image, key);
                }
            });
            widget = entry;
        } else {
            auto *thumb = new thumbnail_widgets::RemovableThumb(item.image, maxWidth, maxHeight, this,
                                                               removeSide, background, 8,
                                                               removeRadius, removeFontSize, 4, 8);
            ++image_strip_probe::g_created;
            thumb->setProperty("jiweiImageStripKey", key);
            thumb->setClickHandler([this, image = item.image, key]() {
                if (m_onClick) {
                    m_onClick(image, key);
                }
            });
            thumb->setRemoveHandler([this, key]() {
                if (m_onRemove) {
                    m_onRemove(key);
                }
            });
            widget = thumb;
        }
        return widget;
    }

    /// 按 `m_maxVisible` 重新算"哪些要藏"（候选 05b：增量插入 / 删除之后也要跟着改）。
    /// 超限的那些留在控件里、`hide()` 掉——`FlowLayout` 不给隐藏的项留位置（`isEmpty()` 那一支），
    /// 所以高度按"看得见的那些"算；展开 / 收起只切可见性。
    void applyHiddenState()
    {
        m_hidden.clear();
        if (m_maxVisible <= 0) {
            return;
        }
        for (int i = 0; i < m_flow->count(); ++i) {
            QWidget *widget = m_flow->itemAt(i) != nullptr ? m_flow->itemAt(i)->widget() : nullptr;
            if (widget == nullptr) {
                continue;
            }
            if (i >= m_maxVisible) {
                widget->hide();
                m_hidden.append(widget);
            } else if (widget->isHidden()) {
                widget->show();
            }
        }
    }

    /// 视频缩略图那一格还在等帧？是就先摘掉，再让调用方走 `deleteLater`（票 03）。
    /// `VideoThumb` 没有 Q_OBJECT，按 `dynamic_cast` 认类型（RTTI 在）；图片项不是它，直接跳过。
    static void cancelVideoFrame(QWidget *widget)
    {
        if (auto *video = dynamic_cast<thumbnail_widgets::VideoThumb *>(widget)) {
            video->cancelPendingFrame();
        }
    }

    /// 按当前宽度把高度钉到"流式布局需要多高"。
    void syncHeightToContent(int width)
    {
        if (m_flow == nullptr || m_flow->count() == 0) {
            return;
        }
        const int needed = m_flow->heightForWidth(qMax(1, width));
        const int target = needed > 0 ? needed : m_flow->minimumSize().height();
        if (target > 0 && height() != target) {
            setFixedHeight(target);
            updateGeometry(); // 父布局要知道"这一条长高了"
        }
    }

    FlowLayout *m_flow = nullptr;
    std::function<void(const QString &)> m_onRemove;
    std::function<void(const QImage &, const QString &)> m_onClick;
    /// 只读档（卡片那一排）：图片用 `EntryImageThumb`、视频不带 ×。
    bool m_readOnly = false;
    /// 只显示前 n 项（>0 时）；其余藏起来进 `m_hidden`。
    int m_maxVisible = -1;
    QList<QWidget *> m_hidden;
};

} // namespace jiwei
