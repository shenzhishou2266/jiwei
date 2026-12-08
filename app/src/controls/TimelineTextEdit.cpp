#include "controls/TimelineTextEdit.h"

#include "controls/AutoGrowTextEdit.h" // ensureCaretVisibleInScrollArea
#include "theme/Theme.h"
#include "windows/AttachmentStore.h" // 拖/粘进来的位图与本地文件

#include <QAbstractTextDocumentLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QResizeEvent>
#include <QTextOption>
#include <QTimer>

#include <cmath>
#include <utility>

namespace jiwei
{

TimelineTextEdit::TimelineTextEdit(ImageSink imageSink, QWidget *parent)
    : QTextEdit(parent)
    , m_imageSink(std::move(imageSink))
{
    setFrameShape(QFrame::NoFrame);
    setAcceptRichText(false);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    document()->setDocumentMargin(0);

    // 听写按钮（票 03）：**框内模式**在右下角，底部留 36px 操作带。
    // 三个入口现在都把按钮放到底排（`setDictationButtonExternal(true)`），这条带随之收回。
    setViewportMargins(0, 0, 0, kDictationStripHeight);
    m_dictation = new DictationButton(this);
    m_dictation->setState(DictationButton::State::Unavailable,
                          QStringLiteral("语音听写不可用"));

    m_hint = new QLabel(this);
    m_hint->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_hint->setStyleSheet(QStringLiteral("color: %1; background: transparent; font-size: 11px;")
                              .arg(Theme::current().textSecondary.name()));
    m_hint->hide();
    m_hintTimer = new QTimer(this);
    m_hintTimer->setSingleShot(true);
    connect(m_hintTimer, &QTimer::timeout, m_hint, &QWidget::hide);
    positionDictation();
}

void TimelineTextEdit::setDictationHandlers(ActionSink onStart, ActionSink onStop)
{
    m_dictation->setHandlers(std::move(onStart), std::move(onStop));
}

void TimelineTextEdit::setDictationState(DictationButton::State state, const QString &reason)
{
    m_dictation->setState(state, reason);
}

void TimelineTextEdit::setDictationButtonExternal(bool external)
{
    m_dictationExternal = external;
    m_dictation->setVisible(!external);
    setViewportMargins(0, 0, 0, external ? 0 : kDictationStripHeight);
    // 只有 `setAutoGrow()` 过的输入框才由这里定高（快速记录窗的高度是布局给的）。
    if (m_padding >= 0) {
        setFixedHeight(m_minHeight + (external ? 0 : kDictationStripHeight));
        syncHeight();
    }
}

void TimelineTextEdit::showHint(const QString &text)
{
    m_hint->setText(text);
    m_hint->setMaximumWidth(qMax(40, width() - kDictationStripHeight - 16));
    m_hint->adjustSize();
    positionDictation();
    m_hint->show();
    m_hint->raise();
    m_hintTimer->start(4000);
}

void TimelineTextEdit::setAutoGrow(int minHeight, int verticalPadding, int maxHeight)
{
    m_minHeight = minHeight;
    m_padding = verticalPadding;
    m_maxHeight = maxHeight;
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(m_minHeight + (m_dictationExternal ? 0 : kDictationStripHeight));
    syncHeight();
    connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
            [this](const QSizeF &) { syncHeight(); });
}

QSize TimelineTextEdit::minimumSizeHint() const
{
    return QSize(0, height());
}

QSize TimelineTextEdit::sizeHint() const
{
    return QSize(qMax(QTextEdit::sizeHint().width(), 1), height());
}

void TimelineTextEdit::insertFromMimeData(const QMimeData *source)
{
    // 粘贴与拖放**都走这里**（`QTextEdit::dropEvent` 最终也调它），所以三条路只有这一处：
    //   1. 位图（粘贴截图、从浏览器拖一张图）：与今天完全一样，位图优先；
    //   2. 磁盘上的文件（票 07）：交给调用方按扩展名归类——从前只认图片文件，
    //      拖一个 docx 进来会被 Qt 当成文本，输入框里多出一行路径，既归不了类也删不掉；
    //   3. 没装文件接收器时（快速记录窗）：只有图片文件能进来，其余照旧当文本。
    if (source != nullptr && source->hasImage()) {
        const QImage image = qvariant_cast<QImage>(source->imageData());
        if (!image.isNull()) {
            if (m_imageSink) {
                m_imageSink({image});
            }
            return;
        }
    }
    if (m_fileSink) {
        const QStringList files = attachment_store::localFilesFromMime(source);
        if (!files.isEmpty()) {
            m_fileSink(files);
            return;
        }
    }
    const QList<QImage> images = attachment_store::imagesFromMime(source);
    if (!images.isEmpty()) {
        if (m_imageSink) {
            m_imageSink(images);
        }
        return;
    }
    QTextEdit::insertFromMimeData(source);
}

void TimelineTextEdit::keyPressEvent(QKeyEvent *event)
{
    if (m_enterSaves && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && !(event->modifiers() & Qt::ShiftModifier)) {
        if (m_saveHandler) {
            m_saveHandler();
        }
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        if (m_escapeHandler) {
            m_escapeHandler();
        }
        return;
    }
    QTextEdit::keyPressEvent(event);
}

void TimelineTextEdit::resizeEvent(QResizeEvent *event)
{
    QTextEdit::resizeEvent(event);
    positionDictation();
    if (m_padding >= 0) {
        syncHeight(); // 宽度变化会改变换行数，需要的高度随之变化
    }
}

void TimelineTextEdit::positionDictation()
{
    if (m_dictation == nullptr) {
        return;
    }
    m_dictation->move(width() - m_dictation->width() - 4,
                      height() - m_dictation->height() - 4);
    m_dictation->raise();
    if (m_hint != nullptr && m_hint->isVisible()) {
        m_hint->move(8, height() - kDictationStripHeight
                            + (kDictationStripHeight - m_hint->height()) / 2);
        m_hint->raise();
    }
}

void TimelineTextEdit::syncHeight()
{
    if (m_padding < 0 || m_syncing) {
        return;
    }
    m_syncing = true;
    int target = qMax(m_minHeight, int(std::ceil(document()->size().height())) + m_padding)
                 + (m_dictationExternal ? 0 : kDictationStripHeight);
    const int maxTarget =
        m_maxHeight > 0 ? m_maxHeight + (m_dictationExternal ? 0 : kDictationStripHeight) : 0;
    const bool capped = maxTarget > 0 && target > maxTarget;
    if (capped) {
        target = maxTarget;
    }
    // 到顶了才让滚动条出来（没到顶时与从前一样是 AlwaysOff：不要平白多一根条）。
    // 每次按键都会进来：只有"到顶/没到顶"真的翻转时才设策略。
    const int cappedState = capped ? 1 : 0;
    if (cappedState != m_cappedApplied) {
        setVerticalScrollBarPolicy(capped ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        m_cappedApplied = cappedState;
    }
    if (height() != target) {
        setFixedHeight(target);
        // 长高之后做两件事（都在共用函数里）：把内容列布局推一把重算，以及把光标带进
        // 外层滚动区的视野——时间线的"添加"面板与条目行内联编辑都挂在 m_scroll 上，
        // 只推布局不滚光标的话，连着输入时光标行会跑到视口下方看不见（与添加目标窗、
        // 目标详情窗是同一个缺陷，共用 controls/AutoGrowTextEdit.h）。
        // 快速记录窗没有外层滚动区，这里会直接返回，由 QTextEdit 自己滚动。
        ensureCaretVisibleInScrollArea(this);
    }
    m_syncing = false;
}

} // namespace jiwei
