// 支持粘贴/拖放图片与文件的多行输入框：图片经回调交给外部预览，文本正常输入。
//
// 快速记录窗：Enter(非 Shift) 保存、Esc 关闭；
// 时间线内联编辑：Enter 换行、Esc 取消——`setEnterSaves(false)`。
//
// `setAutoGrow()` 打开后按当前设计多行输入框的行为随内容长高（最小高为下限，内容更多时
// 框与所在卡片一起变高）：高度写进**最小高度**，外层 QScrollArea 才会把内容列撑高——
// 只报 sizeHint 的话滚动区会把内容列钉在视口高度上（原因见 pages/goals_dialogs.h 的
// GoalMultilineEdit）。
//
// 它原来与缩略图控件同住 `windows/timeline_images.h`（已拆开）：**输入**（听写、拖放、长高）与
// **缩略图呈现**是两件会各自变化的事，混在一个头文件里会让只画缩略图的控件也编进听写按钮与文本布局。
#pragma once

#include "controls/DictationButton.h" // 声明里用到 DictationButton::State

#include <QImage>
#include <QString>
#include <QStringList>
#include <QTextEdit>

#include <functional>

class QKeyEvent;
class QLabel;
class QMimeData;
class QResizeEvent;
class QTimer;

namespace jiwei
{

class TimelineTextEdit : public QTextEdit
{
public:
    using ImageSink = std::function<void(const QList<QImage> &)>;
    /// 拖进来的**文件**（一批，顺序 = 用户拖的顺序）：调用方按扩展名归类（票 07）。
    using FileSink = std::function<void(const QStringList &)>;
    using ActionSink = std::function<void()>;

    /// 输入框底部留给听写按钮的操作带（票 03）：框内模式里正文不进入这条带，最后一行不会被挡住。
    /// 三个听写入口现在都把按钮放在卡片底排，调用 `setDictationButtonExternal(true)` 收回这条带。
    static constexpr int kDictationStripHeight = 36;

    explicit TimelineTextEdit(ImageSink imageSink, QWidget *parent = nullptr);

    /// 听写的开始/停止落点（窗口接；控件只报事件）。
    void setDictationHandlers(ActionSink onStart, ActionSink onStop);
    DictationButton *dictationButton() const { return m_dictation; }
    void setDictationState(DictationButton::State state, const QString &reason = QString());

    /// 听写按钮挪到卡片底部那一排时：藏掉框内那颗、收回底部操作带（正文可以贴到底）。
    /// 调用点须在 `setAutoGrow()` 之后（高度按这里的状态重算）；提示改由调用方就地显示。
    void setDictationButtonExternal(bool external);

    /// 就地一行提示（空结果 / 失败 / 前半段保留），4 秒后消失。
    /// 只给**框内模式**用；按钮在底排时提示由窗口画在按钮旁边（`showDictationHint`）。
    void showHint(const QString &text);

    /// 装上之后，拖进来的文件（图片 / 视频 / 其它文件，含文件夹）都走这里，**不再**被当成
    /// 文本插进正文（票 07）。没装时只有图片文件拖得进来（快速记录窗这一版的口径）。
    void setFileSink(FileSink sink) { m_fileSink = std::move(sink); }

    void setSaveHandler(ActionSink handler) { m_saveHandler = std::move(handler); }
    void setEscapeHandler(ActionSink handler) { m_escapeHandler = std::move(handler); }
    /// true = Enter 保存（快速记录窗）；false = Enter 换行（时间线内联编辑）
    void setEnterSaves(bool enabled) { m_enterSaves = enabled; }

    /// 随内容长高（minHeight；verticalPadding 为 QSS 里上下内边距之和）。
    ///
    /// `maxHeight > 0` 时**长到那儿为止**（用户点名："编辑的时候文字区域要给个合适的高度"）：
    /// 再多就在这个框里自己滚（竖直滚动条这时才出现）。三处编辑入口（添加面板 / 行内编辑卡 /
    /// 快速记录窗）给的上限各自不同，但"到顶就滚"这条规矩是同一份实现。
    void setAutoGrow(int minHeight, int verticalPadding, int maxHeight = 0);

    QSize minimumSizeHint() const override;
    QSize sizeHint() const override;

protected:
    void insertFromMimeData(const QMimeData *source) override;
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    /// 听写按钮与提示在底部操作带里的位置（按钮靠右、提示靠左）。
    void positionDictation();
    /// 按当前排版高度重新定高；高度没变就不动，避免 resize → syncHeight 递归。
    void syncHeight();

    ImageSink m_imageSink;
    FileSink m_fileSink;
    ActionSink m_saveHandler;
    ActionSink m_escapeHandler;
    bool m_enterSaves = true;
    bool m_dictationExternal = false; // 听写按钮在卡片底排（框内那颗已藏起）
    int m_minHeight = 0;
    int m_maxHeight = 0; // 0 = 不封顶（长到多高就多高）
    int m_padding = -1;  // <0 = 不随内容长高
    bool m_syncing = false;
    /// 已应用的"到顶"状态（-1 = 还没设过）：每次按键都重设滚动条策略是白工。
    int m_cappedApplied = -1;
    DictationButton *m_dictation = nullptr;
    QLabel *m_hint = nullptr;
    QTimer *m_hintTimer = nullptr;
};

} // namespace jiwei
