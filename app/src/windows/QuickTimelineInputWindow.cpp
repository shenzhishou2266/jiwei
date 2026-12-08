#include "QuickTimelineInputWindow.h"
#include "ImageViewerWindow.h"
#include "VideoPlayerWindow.h"
#include "controls/AttachmentDropTarget.h" // 整张卡都接得住拖进来的文件（票 07 的接收面扩张）
#include "controls/AttachmentFeedback.h"
#include "controls/SaveProgressOverlay.h"
#include "controls/AttachmentPreviewArea.h"
#include "controls/ConfirmDialog.h"
#include "controls/CustomComboBox.h"
#include "controls/FloatingHint.h"
#include "controls/HoverEffects.h"
#include "controls/SaveFailureText.h" // 保存失败那一句（与时间线窗、设置页共用一份写法）
#include "controls/SessionIcons.h" // 共用矢量图标（"添加附件"那颗读 kFolderIcon）
#include "controls/VectorIcon.h"
#include "controls/VoiceRecordBar.h"
#include "core/CoreError.h"
#include "probes/ProbeReport.h" // 探针报告那两段共用写法（writeProbeReport / describeFileRowLine）
#include "theme/Theme.h"
#include "windows/AttachmentKinds.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtGlobal>

#include <utility>

#include <QApplication>
#include <QEventLoop>
#include <QFile>
#include <QTextStream>
#include <QtEndian>

#include "dictation/Service.h"

#include "windows/AttachmentDisplay.h" // attachmentDisplayName：报告与提示里那个名字只有一份取法
#include "windows/DictationController.h"

namespace jiwei
{
namespace
{
// 写死的固定色（两套主题同值），不要在换主题时被当成主题色重染。
constexpr const char *kSaveGreen = "#10B981"; // 保存按钮背景

// 窗口自身的宽度/圆角与输入框最小高度（其余版式常量见 controls/CustomComboBox.h，
// 与时间线添加面板共用同一份）。
constexpr int kWindowWidth = 500;   // 宽
constexpr int kWindowHeight = 280;  // 最小高（票 12：附件多了窗口往下长）
constexpr int kCornerRadius = 12;   // 外框圆角
constexpr int kCardPadding = kPad16;

/// 输入框清空后回到最小高=60；内容变多时按排版高度长高（TimelineTextEdit::setAutoGrow）。
constexpr int kInputMinHeight = 60;
/// 输入框的**上限**（用户点名："编辑的时候文字区域要给个合适的高度"）：到这儿就内部滚动，
/// 而不是一直把窗口撑下去（下面那两块附件区各自还有"最多 3 行"的规矩）。
constexpr int kInputMaxHeight = 220;
} // namespace

QuickTimelineInputWindow::QuickTimelineInputWindow(const AppContext &context, const QString &goalId,
                                                   QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_goalId(goalId)
    // 应用级媒体缓存（P1-6）：与当前打开的时间线窗共用；本窗口关掉只放掉自己那份租约。
    , m_mediaCacheLease(context.mediaCaches->acquire())
    , m_videoThumbs(m_mediaCacheLease->videos)
    , m_mediaFacts(m_mediaCacheLease->facts)
    // 录音会话拿窗口当**弹框的父窗**（不是 QObject 的 parent：那样会把成员析构两次，
    // 见 `windows/VoiceRecordSession.h`）。
    , m_voice(context, this)
{
    setWindowTitle(QStringLiteral("快速记录"));
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setFixedWidth(kWindowWidth);
    setFixedHeight(kWindowHeight);
    buildUi();

    // 听写（票 03）：窗口级编排；引擎是应用级的（Service），麦克风由 Registry 跨窗口仲裁。
    // 模型状态用 Service::modelState()（每次看盘；离线拷模型目录也能亮起来）。
    m_dictation = std::make_unique<DictationController>(
        dictation::Service::engine(),
        []() { return dictation::Service::modelState(); });
    connect(m_dictation.get(), &DictationController::stateChanged, this,
            [this]() { refreshDictationButton(); });
    // 设置页下载完模型后由 Service 广播：窗口开着时按钮当场从灰变可点。
    connect(dictation::Service::notifier(), &dictation::ServiceNotifier::modelChanged, this,
            [this]() { refreshDictationButton(); });
    wireDictation();

    // 录完的那一项语音附件 → 待存列表（这个窗口只有一处落点）。
    m_voice.setFinishedHandler(
        [this](voice_recording::EntryPoint, const QString &relativePath) {
            if (!relativePath.isEmpty()) {
                attachPending({pendingReference(AttachmentKind::kVoice, relativePath)});
            }
        });
    // 那个唯一的播放模型住在 `AppContext`（决定票 07）：待存的那段语音在保存前能当场听，
    // 与时间线"添加"面板是同一个模型；"只有一条在响"由"只有一个实例"保证，不再靠活实例表互停。
    m_preview->setVoicePlayback(m_context.playback);
    m_preview->setPlaybackOwner(&m_playbackOwner);
    // 待存区里那几条语音播放条要与播放模型命中同一份容器头备忘（候选 4：同一段音频只读一次）。
    m_preview->setMediaFacts(&m_mediaFacts);

    // 听写入口租约（ADR-0093）：这个窗关了、且没有别的时间线窗时，模型立刻卸载。
    dictation::Service::engine()->retain();
}

QuickTimelineInputWindow::~QuickTimelineInputWindow()
{
    // 关掉窗口 = 取消这一条（没保存的那一份）：正在录的那一段由录音会话收掉，**已经录完但
    // 还没保存**的那些录音在这里丢掉——数据目录里不该多出没人引用的 m4a。
    // 保存成功那条路已经把 `m_pending` 清空了，所以已存下来的那一段不会被误删。
    m_voice.cancel();
    if (m_imageLoader != nullptr) {
        m_imageLoader->cancelAll(); // 在途小图不必再解（结果也不会回填）
    }
    if (m_saveJob != nullptr) {
        m_saveJob->cancel(); // 工作线程会把这一次写出的图片删掉
    }
    m_savingAttachments = false;
    attachment_pipeline::discardPendingVoiceFiles(m_context.dataPath, m_pending);
    // 正在响的那一段也停下（只停自己起的；别的窗/独立视频窗不受影响）。
    if (m_context.playback != nullptr) {
        m_context.playback->stopIfOwner(&m_playbackOwner);
    }
    // 出听写入口租约；如果是最后一个听写窗口，模型当场还回去（ADR-0093）。
    dictation::Service::engine()->release();
}

void QuickTimelineInputWindow::buildUi()
{
    const Theme &theme = Theme::current();
    Theme::setTransparentBackground(this);

    auto *layout = new QVBoxLayout(this);
    // 卡片本体占满整窗（外框就是窗口根元素）：描边压在最外 1px 上，
    // 圆角外的 4 个角由半透明窗口露出桌面。
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // ---- 行 0：标题栏（Padding 16,8）----
    auto *titleRow = new QWidget(this);
    Theme::setTransparentBackground(titleRow);
    auto *titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(kCardPadding, 8, kCardPadding, 8);
    titleLayout->setSpacing(0);
    auto *title = new QLabel(QStringLiteral("快速记录"), titleRow);
    QFont titleFont = title->font();
    titleFont.setPixelSize(14);
    titleFont.setWeight(QFont::DemiBold); // 字重=半粗
    title->setFont(titleFont);
    title->setStyleSheet(QStringLiteral("QLabel { color: %1; background: transparent; }")
                            .arg(theme.textPrimary.name()));
    titleLayout->addWidget(title);
    titleLayout->addStretch();

    auto *closeButton = new QPushButton(QStringLiteral("✕"), titleRow);
    closeButton->setFixedSize(24, 24);
    closeButton->setCursor(Qt::PointingHandCursor);
    QFont closeFont = closeButton->font();
    closeFont.setPixelSize(14);
    closeButton->setFont(closeFont);
    // 设计：透明底 + TextTertiary 字 + 圆角 12，悬停换 HoverColor
    closeButton->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: transparent; color: %1; border: none;"
        " border-radius: 12px; }"
        "QPushButton:hover { background-color: %2; }")
                                   .arg(theme.textTertiary.name(), theme.hoverColor.name()));
    connect(closeButton, &QPushButton::clicked, this, &QWidget::close);
    titleLayout->addWidget(closeButton);
    layout->addWidget(titleRow);

    // ---- 行 1：输入框（*，MinHeight 60；Padding 16,0）----
    m_input = new TimelineTextEdit(
        [this](const QList<QImage> &images) { addImages(images); }, this);
    // 拖进来的**文件**（图片 / 视频 / 其它文件，含文件夹）走这里（票 12）：与"添加附件"按钮
    // 同一条尾（`addFiles`），归类、拦截与反馈因此在两个窗口、两条入口上都只有一份实现。
    m_input->setFileSink([this](const QStringList &files) { addFiles(files); });
    m_input->setSaveHandler([this]() { save(); });
    m_input->setEscapeHandler([this]() {
        // Esc 先取消听写（面板不关）；没在听写才关闭窗口。
        if (m_dictation && m_dictation->isBusy()) {
            m_dictation->cancel();
            return;
        }
        close();
    });
    // **整个窗都是接收面**（与时间线那两张卡同一条）：这个窗本身就是那张卡，除了输入框那一行，
    // 预览区与底部按钮行也收得住（用户报过"拖放区域太窄"）。落点与文本框那两条 sink 一样。
    // （用户明确不要虚线高亮，见 `controls/AttachmentDropTarget.h` 里那段"明确不做"。）
    attachment_drop_target::install(this, [this](const QStringList &files) { addFiles(files); },
                                    [this](const QList<QImage> &images) { addImages(images); });
    // 输入框：前景色/光标色 = TextPrimary，14px，垂直顶对齐，行 1 吃满剩余高度
    QFont inputFont = m_input->font();
    inputFont.setPixelSize(14);
    m_input->setFont(inputFont);
    m_input->setStyleSheet(QStringLiteral(
        "QTextEdit { background: transparent; border: none; color: %1; padding: 0 16px; }")
                               .arg(theme.textPrimary.name()));
    m_input->setMinimumHeight(kInputMinHeight);
    // **文字区域有合适的高度**（用户点名）：到顶之后在这个框里自己滚，而不是把窗口撑下去。
    m_input->setMaximumHeight(kInputMaxHeight);
    m_input->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // 听写按钮在底排正中（下方那行）：框内那颗让位、底部操作带收回。
    m_input->setDictationButtonExternal(true);
    layout->addWidget(m_input, 1);

    // ---- 行 2：待存附件（**与时间线"添加"面板同一个控件**，票 12）----
    //
    // 排布（缩略图排 / 语音播放条 / 其它文件行、组内按添加顺序）整个在
    // `controls/AttachmentPreviewArea.h` 里，两个窗口不可能摆出两套长相。这里只差版式里
    // 真实存在的那两处版式：缩略图上限 120x80（时间线是 150x100）、底色 Gray100。
    // 上间隙 0：输入框自己带 16 的内边距（时间线那个 QSS 的 padding 是 16，另加了 8）。
    AttachmentPreviewArea::Spec spec;
    spec.thumbnailWidth = kQuickPreviewImageWidth;
    spec.thumbnailHeight = kQuickPreviewImageHeight;
    spec.thumbnailBackground = ThemeColor::Gray100;
    spec.inset = kPreviewInset;
    spec.topGap = 0;
    spec.bottomGap = kPreviewItemMargin;
    m_preview = new AttachmentPreviewArea(m_context, this);
    m_preview->setSpec(spec);
    m_preview->setAsyncThumbnailProvider(m_videoThumbs.asyncProvider());
    // "点开一项"不走这里的手回调：那是**附件区组装模块的默认**（图片进查看器、视频进播放窗，
    // 三处逐字同一份实现，见 `controls/AttachmentAreaView.h` 的 `openEntry`）。
    // ✕ 回调给的是**稳定键**（候选 05b）：这一窗仍走整份 `setPending`，现场换回下标即可。
    m_preview->setRemoveHandler([this](const QString &key) {
        removePending(pendingIndexOfKey(m_pending, key));
    });
    layout->addWidget(m_preview);

    // 磁盘图片的小图在工作线程解（与时间线同一个类、同一套 token 认项）。
    m_imageLoader = new AttachmentImageLoader(this);
    m_imageLoader->setCallbacks(
        [this](quint64 token, const QImage &preview) { applyPendingPreview(token, preview); },
        [this](quint64 token, const QString &path) { rejectPendingPreview(token, path); });
    m_saveJob = new AttachmentSaveJob(this);
    m_saveOverlay = new SaveProgressOverlay(this);

    // ---- 行 3：底部行（Margin 16,0,16,16）----
    // 左：类型 / 附件 / 录音 | 正中间：听写（与录音图标已互换：听写=麦克风、录音=波形） | 右：取消 / 保存
    auto *bottomRow = new QWidget(this);
    Theme::setTransparentBackground(bottomRow);
    auto *bottomGrid = new QGridLayout(bottomRow);
    bottomGrid->setContentsMargins(kCardPadding, 0, kCardPadding, kCardPadding);
    bottomGrid->setHorizontalSpacing(0);
    bottomGrid->setVerticalSpacing(0);

    auto *leftGroup = new QWidget(bottomRow);
    Theme::setTransparentBackground(leftGroup);
    auto *leftLayout = new QHBoxLayout(leftGroup);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(kRowSpacing);

    // 类型下拉：70x40、圆角 10、HoverColor 底、TextSecondary 字、
    // 框内字号取默认 14（本窗版式未写字号，与时间线添加面板的 12 不同）。
    // **顺序是用户点名的**（这一版）："分类、附件、录音"。
    QFont comboFont = font();
    comboFont.setPixelSize(14);
    leftGroup->setFont(comboFont);
    m_typeCombo = new CustomComboBox(leftGroup);
    // 与时间线添加面板同一份三类（文字与"下标 → 分类编号"都取自 controls/CustomComboBox.h）：
    // 只有用户能写的三类，没有"系统"——系统条目由核心自动写。
    m_typeCombo->addItems(timelineComboLabels());
    m_typeCombo->setFixedSize(70, 40);
    m_typeCombo->setCursor(Qt::PointingHandCursor);
    leftLayout->addWidget(m_typeCombo);

    // 添加附件：40x40、HoverColor 底、圆角 8、TextSecondary 的 16x16 **文件夹**图标
    // （与视频播放窗"打开所在目录"那张**同一份定义**：`session_icons::kFolderIcon`——
    // 用户点名要一致，取舍见 controls/SessionIcons.h 里那段），悬停放大 1.05（交互按钮）。
    // 票 12 起它挑的不只是图片：过滤器与归类判定同表
    // （`attachment_kinds::fileDialogFilter`），一次可选多个混合格式。
    auto *addAttachmentButton = new HoverScaleButton(leftGroup);
    m_addAttachmentButton = addAttachmentButton;
    addAttachmentButton->setFixedSize(40, 40);
    addAttachmentButton->setCursor(Qt::PointingHandCursor);
    addAttachmentButton->setToolTip(QStringLiteral("添加附件（图片 / 视频 / 其它文件）"));
    addAttachmentButton->setIconSize(QSize(16, 16));
    addAttachmentButton->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: none;"
                                                      " border-radius: 8px; }")
                                           .arg(theme.hoverColor.name()));
    setThemedIcon(addAttachmentButton, QString::fromUtf8(session_icons::kFolderIcon),
                  ThemeColor::TextSecondary, 16);
    connect(addAttachmentButton, &QPushButton::clicked, this, [this]() {
        addFiles(QFileDialog::getOpenFileNames(this, QStringLiteral("选择附件"), QString(),
                                               attachment_kinds::fileDialogFilter()));
    });
    leftLayout->addWidget(addAttachmentButton);

    // 录音（票 12）：与时间线"添加"面板**同一颗按钮、同一个会话类**——录着时图标变红
    // （不换图标、不显示时长、也没有取消按钮），录完成为待存列表里的一项语音附件。
    auto *voiceBar = new VoiceRecordBar(leftGroup);
    voiceBar->setProperty("jiweiVoiceTarget",
                          QString::fromLatin1(voice_recording::entryPointName(
                              voice_recording::EntryPoint::Quick)));
    voiceBar->setHandlers([this]() { m_voice.start(voice_recording::EntryPoint::Quick); },
                          [this]() { m_voice.stop(); });
    m_voice.registerBar(voiceBar, voice_recording::EntryPoint::Quick);
    leftLayout->addWidget(voiceBar);

    // 听写（票 03）：整行正中。空结果/失败的提示写在它右边（4 秒消失）。
    auto *centerGroup = new QWidget(bottomRow);
    Theme::setTransparentBackground(centerGroup);
    auto *centerLayout = new QHBoxLayout(centerGroup);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(kRowSpacing);
    auto *dictationButton = new DictationButton(centerGroup);
    dictationButton->setDiameter(44); // 同行按钮 40：听写稍微大一点
    dictationButton->setState(DictationButton::State::Unavailable,
                              QStringLiteral("语音听写不可用"));
    dictationButton->setHandlers([this]() { startDictation(); }, [this]() { stopDictation(); });
    centerLayout->addWidget(dictationButton);
    m_dictationButton = dictationButton;
    // 提示是覆盖层：父级是本窗口（能盖住按钮上方），不进底排布局。
    m_hint = new FloatingHint(this);

    auto *rightGroup = new QWidget(bottomRow);
    Theme::setTransparentBackground(rightGroup);
    auto *rightLayout = new QHBoxLayout(rightGroup);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(kRowSpacing);

    // 取消：60x36、HoverColor 底、TextSecondary 字、圆角 8（无悬停动画）
    auto *cancelButton = new QPushButton(QStringLiteral("取消"), rightGroup);
    m_cancelButton = cancelButton;
    cancelButton->setFixedSize(kActionButtonWidth, kActionButtonHeight);
    cancelButton->setCursor(Qt::PointingHandCursor);
    cancelButton->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; color: %2; border: none; border-radius: %3px;"
        " font-size: %4px; }")
                                    .arg(theme.hoverColor.name(), theme.textSecondary.name())
                                    .arg(kActionRadius)
                                    .arg(kButtonFontSize));
    connect(cancelButton, &QPushButton::clicked, this, &QWidget::close);
    rightLayout->addWidget(cancelButton);

    // 保存：60x36、#10B981 底白字、圆角 8，悬停放大 1.05（交互按钮）
    auto *saveButton = new HoverScaleButton(rightGroup);
    m_saveButton = saveButton;
    saveButton->setText(QStringLiteral("保存"));
    saveButton->setFixedSize(kActionButtonWidth, kActionButtonHeight);
    saveButton->setCursor(Qt::PointingHandCursor);
    saveButton->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; color: white;"
                                             " border: none; border-radius: %2px;"
                                             " font-size: %3px; }")
                                  .arg(QLatin1String(kSaveGreen))
                                  .arg(kActionRadius)
                                  .arg(kButtonFontSize));
    Theme::markFixedColors(saveButton);
    connect(saveButton, &QPushButton::clicked, this, [this]() { save(); });
    rightLayout->addWidget(saveButton);

    // 左右两组同宽、两侧等分弹性空间：中间那颗因此落在整行的正中心。
    bottomGrid->addWidget(leftGroup, 0, 0, Qt::AlignLeft | Qt::AlignVCenter);
    bottomGrid->addWidget(centerGroup, 0, 1, Qt::AlignCenter);
    bottomGrid->addWidget(rightGroup, 0, 2, Qt::AlignRight | Qt::AlignVCenter);
    const int sideWidth = qMax(leftGroup->sizeHint().width(), rightGroup->sizeHint().width());
    bottomGrid->setColumnMinimumWidth(0, sideWidth);
    bottomGrid->setColumnMinimumWidth(2, sideWidth);
    bottomGrid->setColumnStretch(0, 1);
    bottomGrid->setColumnStretch(2, 1);

    layout->addWidget(bottomRow);
}

void QuickTimelineInputWindow::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    // 外框：CardBackground + 圆角 12 + 1px 边框色描边。
    //
    // 描边要落在卡片最外一圈的**整像素**上（钢笔线宽 1 以路径为中心，路径必须落在
    // 像素中心线 x=1.5 上，覆盖 1..2 像素）：只内缩半个像素的话线跨在 0/1 之间，
    // 每个像素各盖一半、被抗锯齿摊成浅色（实测边框色只剩 ~#EFF1F3，是实色 #E5E7EB）。
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const Theme &theme = Theme::current();
    painter.setBrush(theme.cardBackground);
    painter.setPen(QPen(theme.borderColor, 1));
    painter.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), kCornerRadius,
                            kCornerRadius);
}

void QuickTimelineInputWindow::mousePressEvent(QMouseEvent *event)
{
    QWidget::mousePressEvent(event);
    if (event->button() == Qt::LeftButton) {
        // 鼠标左键按下 → 拖动窗口：窗口内任意处按住即可拖动
        m_dragging = true;
        m_dragOffset = event->globalPosition().toPoint() - frameGeometry().topLeft();
    }
}

void QuickTimelineInputWindow::mouseMoveEvent(QMouseEvent *event)
{
    QWidget::mouseMoveEvent(event);
    if (m_dragging && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - m_dragOffset);
    }
}

void QuickTimelineInputWindow::mouseReleaseEvent(QMouseEvent *event)
{
    QWidget::mouseReleaseEvent(event);
    m_dragging = false;
}

void QuickTimelineInputWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    Theme::registerThemeWindow(this);
    // 居中于屏幕（首次上屏前定好位置，避免先闪一下再跳）
    if (QScreen *screen = QApplication::primaryScreen()) {
        const QRect available = screen->availableGeometry();
        if (!available.intersects(frameGeometry())) {
            move(available.center() - QPoint(width() / 2, height() / 2));
        }
    }
    focusInput();
}

void QuickTimelineInputWindow::focusInput()
{
    m_input->setFocus();
}

void QuickTimelineInputWindow::addFiles(const QStringList &files)
{
    if (m_savingAttachments) {
        return;
    }
    // 拖放与"添加附件"按钮**共用这一条尾**：归类、拦截与反馈都在共用的待存管道里
    // （`windows/AttachmentPipeline.h`，票 12）——与时间线窗走的是同一个函数。
    const attachment_pipeline::PickedFiles picked =
        attachment_pipeline::pendingFromFiles(files);
    attachPending(picked.pending);
    reportRejectedFiles(picked.rejected);
}

void QuickTimelineInputWindow::addImages(const QList<QImage> &images)
{
    if (m_savingAttachments) {
        return;
    }
    attachPending(pendingImages(images));
}

void QuickTimelineInputWindow::attachPending(const QList<PendingAttachment> &pending)
{
    if (m_savingAttachments) {
        return;
    }
    if (pending.isEmpty()) {
        return; // 一项都没收下：界面没有任何变化
    }
    const int firstNew = m_pending.size();
    m_pending += pending; // 接在末尾：顺序 = 添加顺序（规格第 15 条）
    // 增量摆：原有那些格子不动，这一批只建自己的格子、整批只重排一次高度。
    m_preview->insertPendingBatch(firstNew, pending);
    syncWindowHeight();
    loadPendingPreviews(pending);
}

void QuickTimelineInputWindow::loadPendingPreviews(const QList<PendingAttachment> &pending)
{
    if (m_imageLoader != nullptr) {
        m_imageLoader->loadPreviews(pending);
    }
}

void QuickTimelineInputWindow::applyPendingPreview(quint64 token, const QImage &preview)
{
    if (preview.isNull()) {
        return;
    }
    const int index = pendingIndexOfToken(m_pending, token);
    if (index < 0) {
        return; // 用户已经删掉 / 保存并清空了：结果直接丢
    }
    PendingAttachment &item = m_pending[index];
    item.preview = preview;
    item.previewReady = true;
    if (m_preview != nullptr) {
        m_preview->setPendingPreview(pendingAttachmentKey(item), preview);
    }
}

void QuickTimelineInputWindow::rejectPendingPreview(quint64 token, const QString &path)
{
    const int index = pendingIndexOfToken(m_pending, token);
    if (index < 0) {
        return; // 已经删掉 / 已经保存：不用再报
    }
    m_pending.removeAt(index);
    // 这里仍走一次整份 `setPending`：删掉一格后它后面的格要整体前移，而本窗口没有增量删除的
    // 中间态（时间线添加面板那条 `removePending` 走的是稳定键增量删）。
    refreshPreview();
    reportRejectedFiles({attachment_drop::RejectedFile{
        path, attachment_drop::DropVerdict::UndecodableImage}});
}

void QuickTimelineInputWindow::removePending(int index)
{
    if (m_savingAttachments) {
        return;
    }
    // 自产且**已经落盘**的那一项（录音）先问一句，取消 = 一项都不动、文件也不动；
    // 别的（图片还没落盘、引用型住在别处）不问——规矩在共用的待存管道里。
    const bool removed = attachment_pipeline::removePendingFromList(
        m_context.dataPath, m_pending, index, [this]() {
            return m_suppressModals
                   || ConfirmDialog::askDestructive(this, removalConfirmTitle(),
                                                    selfProducedRemovalQuestion(),
                                                    QStringLiteral("移除"));
        });
    if (removed) {
        // 正在响的那一条**还在手上吗**（ADR-0036：同一时间只有一条在响，而且"在响的是谁"与
        // 界面上看得见的那一条必须一致）。移除掉的正是在响的那一段时，文件已经删了——不停下来
        // 模型会继续把那个已删的 id 报成"在放"，而界面上已经没有它的播放条了。
        m_context.playback->dropIfNotIn(&m_playbackOwner, [this](const QString &id) {
            for (const PendingAttachment &item : std::as_const(m_pending)) {
                if (isVoicePlaybackKind(item.kind)
                    && attachment_store::attachmentFullPath(m_context.dataPath, item.path) == id) {
                    return true;
                }
            }
            return false;
        });
        refreshPreview();
    }
}

void QuickTimelineInputWindow::reportRejectedFiles(
    const QVector<attachment_drop::RejectedFile> &rejected)
{
    // 与时间线窗**同一句、同一个时机**（`controls/AttachmentFeedback.h`）。
    m_lastRejected = rejected;
    m_lastRejectionText = attachment_feedback::reportRejected(
        rejected, [this]() { return m_suppressModals; }, this);
}

void QuickTimelineInputWindow::refreshPreview()
{
    m_preview->setPending(m_pending);
    syncWindowHeight();
}

void QuickTimelineInputWindow::syncWindowHeight()
{
    // 宽度是版式写死的 500；高度取"280"与"布局要多少"里大的那个——语音是播放条、
    // 其它文件是行，都不能被裁掉（裁掉就是"挂上了却看不见"）。
    if (QLayout *rootLayout = layout()) {
        rootLayout->activate();
        const int needed = qMax(kWindowHeight, rootLayout->minimumSize().height());
        if (height() != needed) {
            setFixedHeight(needed);
        }
    }
}

void QuickTimelineInputWindow::setSavingAttachments(bool saving)
{
    if (m_savingAttachments == saving) {
        return;
    }
    m_savingAttachments = saving;
    if (m_saveOverlay != nullptr) {
        if (saving) {
            m_saveOverlay->start([this]() {
                return std::pair<int, int>{m_saveJob != nullptr ? m_saveJob->progressDone() : 0,
                                           m_saveJob != nullptr ? m_saveJob->progressTotal() : 0};
            });
        } else {
            m_saveOverlay->stop();
        }
    }
    // 这个窗口小、控件少：把**直接子控件**只读（标题栏的 ✕、录音、附件、取消 / 保存都在
    // 里面），但进度圈本身保持可见——它就是保存期间的唯一活动反馈。
    const QList<QWidget *> children =
        findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
    for (QWidget *child : children) {
        if (child != m_saveOverlay) {
            child->setEnabled(!saving);
        }
    }
}

void QuickTimelineInputWindow::save()
{
    if (m_savingAttachments) {
        return; // 上一次还在后台准备 / 写记录
    }
    // 听写中/识别中：先停、等文字落完再保存（与录音那条"补跑"同一形状）。
    if (m_dictation && m_dictation->isBusyFor(m_input)) {
        m_dictation->finishThenRun([this]() { save(); });
        return;
    }

    // 还在录这一条（用户没点"停止"就点了保存）：先把这一段停下来**留住**，等它成了待存项再
    // 补跑一次保存（与时间线"添加"面板同一条规矩，同一个会话实现）。不这样的话，按下保存那一刻
    // 正在录的那段话会连同条目一起消失——那不是"没录上"，是"录了但被扔了"。
    if (m_voice.isRecording()) {
        m_voice.finishThenRun([this]() { save(); });
        return;
    }

    const QString content = m_input->toPlainText().trimmed();
    // **内容为空 且 一个附件也没有** → 保存等同关闭，不写条目（时间线上不出现空行）。
    // 判据在共用的待存管道里（需求第 10 条：正文非空**或**挂了附件就算有内容）——挂了任何一类
    // 附件（哪怕一个字都没写）都存得下来。
    if (!attachment_pipeline::hasAnythingToSave(content, m_pending.size())) {
        close();
        return;
    }

    const int entryType = timelineKindForComboIndex(m_typeCombo->currentIndex());
    // 解原图 + PNG 编码在**工作线程**做；这里只交出待存列表的一份拷贝，整个过程窗口只读。
    setSavingAttachments(true);
    const QString dataPath = m_context.dataPath;
    const bool started = m_saveJob->start(
        dataPath, m_pending,
        [this, content, entryType](const AttachmentSaveJob::Result &resolved) {
            setSavingAttachments(false);
            if (resolved.cancelled) {
                return; // 窗口正在关闭：工作线程已经清掉这一次写出的图片
            }
            if (!resolved.failedImages.isEmpty()) {
                attachment_pipeline::discardWrittenImages(m_context.dataPath, resolved.writtenImages);
                MessageBoxWindow::information(
                    this, QStringLiteral("保存失败"),
                    attachment_pipeline::imageSaveFailureText(resolved.failedImages));
                return; // 窗口与待存列表都留着，用户可以把坏图移除后重试
            }

            // 与时间线"添加"面板同一条写会话入口（ADR-0039）：编码、FFI 与句柄仪式都在它身后。
            MutationResult result;
            m_context.goals->edit([&](GoalRepository::Edit &edit) {
                result = edit.addTimelineEntry(m_goalId, content, entryType, resolved.attachments);
            });
            if (!result.success) {
                // 落盘失败（例如目标已被删除）：窗口保持打开、内容与图片都留着，明确提示；
                // 原来的写法是无论成败都 close()，用户以为记下了其实什么都没写。
                // 这一次刚写出来的图片也清掉（记录没有引用它们）。
                attachment_pipeline::discardWrittenImages(m_context.dataPath,
                                                          resolved.writtenImages);
                const QString reason = coreerror::last();
                MessageBoxWindow::information(this, QStringLiteral("保存失败"),
                                              timelineEntrySaveFailureText(reason));
                return;
            }

            // 这一条已经落盘、附件已经被它引用了：待存列表清空——关窗口时不能再把那几段录音当
            // 孤儿删掉（时间线"添加"面板保存之后也是同一件事）。
            m_pending.clear();
            close();
        });
    if (!started) {
        setSavingAttachments(false);
    }
}

void QuickTimelineInputWindow::setSuppressModals(bool suppress)
{
    // 两面旗子一起摆：窗口自己那面管"有些文件没能挂上"，会话那面管"录音失败"
    // （探针在同一条路径上一起打开它们）。
    m_suppressModals = suppress;
    m_voice.setSuppressModals(suppress);
}

void QuickTimelineInputWindow::debugOpenTypeCombo()
{
    m_typeCombo->showPopup();
}

void QuickTimelineInputWindow::debugAttachments(const QStringList &files, const QString &file)
{
    // 票 12 的探针：把**四类附件**在这个窗口里走一遍真的——拖的是真文件、粘贴的是真剪贴板、
    // 按的是屏幕上真的那颗录音按钮、保存点的是真的那颗"保存"。
    //
    // 它同时也验两条"空条目"的规矩（票 12 清单第 3、4 条）：
    //   - 内容为空 + 挂了附件 → **存得下来**；
    //   - 内容为空 + 一个附件也没有 → 保存等同关闭，**不留下空条目**（另开一个同样的窗口点一次）。
    QStringList lines;
    setSuppressModals(true); // 模态框在离屏探针里点不了；判定与文案照跑

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    // 保存也走后台：探针要等"写记录"那一拍回来，再读盘上的结果（上限只是防呆）。
    const auto waitForSave = [this, &wait]() {
        QElapsedTimer timer;
        timer.start();
        while (m_savingAttachments && timer.elapsed() < 15000) {
            wait(10);
        }
    };
    // 这一条记录在核心那边现在有几个附件、几行条目（回读真的数据，不看界面自己那份）。
    const auto timelineEntries = [this]() {
        QStringList entries;
        if (jiwei::GoalsGuard goals = m_context.goals->openForWrite()) {
            if (jiwei_timeline_handle *timeline =
                    jiwei_timeline_query(goals.get(), m_goalId.toUtf8().constData())) {
                HandleGuard<jiwei_timeline_free> guard(timeline);
                const int count = qMax(0, jiwei_timeline_rows(guard.get(), nullptr, 0));
                QVector<const jiwei_timeline_row_t *> rows(count);
                if (count > 0) {
                    jiwei_timeline_rows(guard.get(), rows.data(), count);
                }
                for (int i = 0; i < count; ++i) {
                    const jiwei_timeline_row_t *row = rows.at(i);
                    if (row == nullptr) {
                        continue;
                    }
                    entries << QStringLiteral("content=%1 attachments=%2")
                                   .arg(row->content != nullptr
                                            ? QString::fromUtf8(row->content, row->content_len)
                                            : QString())
                                   .arg(FfiString(jiwei_timeline_attachments(guard.get(), i)).value());
                }
            }
        }
        return entries;
    };
    // 预览区（与时间线"添加"面板同一个控件）真的画出来了没有：先 `grab()` 一遍——屏幕外的行
    // 一次都没画过，`painted=0` 说明不了任何问题（票 05/06 的探针都踩过这一条）。
    const auto describePreview = [&lines, this]() {
        m_preview->grab();
        m_preview->thumbnailStrip()->grab();
        m_preview->fileArea()->grab();
        lines << QStringLiteral("preview visible=%1 window=%2x%3")
                     .arg(m_preview->isVisible() ? 1 : 0)
                     .arg(width())
                     .arg(height());
        lines << QStringLiteral("thumbnails count=%1 geom=%2x%3")
                     .arg(m_preview->thumbnailStrip()->thumbnailCount())
                     .arg(m_preview->thumbnailStrip()->width())
                     .arg(m_preview->thumbnailStrip()->height());
        const QList<attachment_file_row::AttachmentFileRow *> fileRows =
            m_preview->fileArea()->findChildren<attachment_file_row::AttachmentFileRow *>(
                QStringLiteral("jiweiFileRow"));
        const QList<VoicePlayerRow *> voiceRows =
            m_preview->fileArea()->findChildren<VoicePlayerRow *>(
                QStringLiteral("jiweiVoicePlayerRow"));
        lines << QStringLiteral("fileRows=%1 voiceRows=%2")
                     .arg(fileRows.size())
                     .arg(voiceRows.size());
        int index = 0;
        for (attachment_file_row::AttachmentFileRow *row : fileRows) {
            row->grab();
            lines << describeFileRowLine(QStringLiteral("  fileRow[%1]").arg(index++), row,
                                         m_preview->fileArea());
        }
        for (VoicePlayerRow *row : voiceRows) {
            row->grab(); // 屏幕外的行要逼出一次真实绘制
            lines << QStringLiteral("  voiceRow[%1] %2 id=%3")
                         .arg(index++)
                         .arg(row->debugSummary())
                         .arg(row->voiceId());
        }
    };
    const auto describePending = [&lines, this]() {
        int index = 0;
        for (const PendingAttachment &pending : std::as_const(m_pending)) {
            lines << QStringLiteral("pending[%1] kind=%2 name=%3 bitmap=%4x%5 preview=%6x%7 "
                                    "previewReady=%8 path=%9")
                         .arg(index++)
                         .arg(QLatin1String(attachment_kinds::kindName(pending.kind)))
                         .arg(attachment_display::attachmentDisplayName(pending.path))
                         .arg(pending.image.width())
                         .arg(pending.image.height())
                         .arg(pending.preview.width())
                         .arg(pending.preview.height())
                         .arg(pending.previewReady ? 1 : 0)
                         .arg(pending.path);
        }
        lines << QStringLiteral("attachmentsAfter=%1").arg(m_pending.size());
    };

    // ---- [1] "空条目"那一半：**另开一个同样的窗口**，什么都不填点保存 ----
    // 走的是与用户完全同一条路径（那颗按钮的槽就是 `save()`）；判据是"窗口关掉了没有"与
    // "盘上一条都没多"（后一半由端到端脚本独立回读 goals.json 再核一遍）。
    {
        const QStringList before = timelineEntries();
        auto *emptyWindow = new QuickTimelineInputWindow(m_context, m_goalId);
        emptyWindow->setSuppressModals(true);
        emptyWindow->show();
        wait(200);
        emptyWindow->m_saveButton->click();
        wait(300);
        lines << QStringLiteral("emptySave closed=%1 entriesBefore=%2 entriesAfter=%3")
                     .arg(emptyWindow->isVisible() ? 0 : 1)
                     .arg(before.size())
                     .arg(timelineEntries().size());
        emptyWindow->close();
        delete emptyWindow;
    }

    // ---- [2] 四类附件：真的拖一批文件进来 ----
    // 合成一个带本地文件 URL 的 MIME，先 DragEnter 再 Drop，投给输入框的**视口**
    // （拖放事件落在视口上，`QTextEdit::dropEvent` 最终走的就是 `insertFromMimeData`）。
    QMimeData mime;
    QList<QUrl> urls;
    for (const QString &path : files) {
        urls.append(QUrl::fromLocalFile(path));
    }
    mime.setUrls(urls);
    QWidget *viewport = m_input->viewport();
    const QPointF at(viewport->width() / 2.0, viewport->height() / 2.0);
    QDragEnterEvent enter(at.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &enter);
    QDropEvent drop(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &drop);
    lines << QStringLiteral("dragEnter accepted=%1 drop accepted=%2 dropped=%3")
                 .arg(enter.isAccepted() ? 1 : 0)
                 .arg(drop.isAccepted() ? 1 : 0)
                 .arg(files.size());
    lines << QStringLiteral("inputText=%1")
                 .arg(m_input->toPlainText().isEmpty() ? QStringLiteral("<empty>")
                                                       : m_input->toPlainText());
    wait(250);

    // ---- [3] 粘贴一张图（这条老路不许退化）----
    // 要动系统剪贴板，所以先把原来那份留下来、跑完放回去（探针不该顺手把开发者的剪贴板弄丢）。
    const QMimeData *originalClipboard = QGuiApplication::clipboard()->mimeData();
    QMimeData *clipboardBackup = nullptr;
    if (originalClipboard != nullptr) {
        clipboardBackup = new QMimeData;
        for (const QString &format : originalClipboard->formats()) {
            clipboardBackup->setData(format, originalClipboard->data(format));
        }
    }
    QImage pasted(48, 32, QImage::Format_ARGB32);
    pasted.fill(QColor(0x10, 0xB9, 0x81));
    QGuiApplication::clipboard()->setImage(pasted);
    const int beforePaste = m_pending.size();
    m_input->paste();
    wait(250);
    lines << QStringLiteral("paste before=%1 after=%2 delta=%3 lastIsBitmap=%4")
                 .arg(beforePaste)
                 .arg(m_pending.size())
                 .arg(m_pending.size() - beforePaste)
                 .arg(!m_pending.isEmpty() && m_pending.last().kind == AttachmentKind::kImage
                              && !m_pending.last().image.isNull()
                          ? 1
                          : 0);
    if (clipboardBackup != nullptr) {
        QGuiApplication::clipboard()->setMimeData(clipboardBackup); // 所有权交给剪贴板
    }

    // ---- [4] 录音：真的按那颗"录音"、等一会儿、再按一次（同一颗按钮变"停止"）----
    // 麦克风不是每个环境都有（与票 09 同一条验收口径）：录不成时报告里落 `voice=unavailable`，
    // 其余三类照样验——端到端脚本据此决定要不要断言语音那几条。
    VoiceRecordBar *voiceBar = m_voice.bar(voice_recording::EntryPoint::Quick);
    if (voiceBar == nullptr) {
        lines << QStringLiteral("voice=<noBar>");
    } else {
        const int beforeVoice = m_pending.size();
        voiceBar->recordButton()->click();
        wait(700);
        lines << QStringLiteral("recording icon=%1 alert=%2 label=%3")
                     .arg(QString::fromLatin1(voiceBar->recordIconName()))
                     // 红色 = 正在录（这一版唯一的"在录"信号：没有时长、没有取消按钮）
                     .arg(voiceBar->recordIconAlerts() ? 1 : 0)
                     // 无障碍名（"录音"/"停止"）：屏幕上画的是图标，这一句是它此刻**说的**话
                     .arg(voiceBar->recordButton()->accessibleName());
        voiceBar->recordButton()->click(); // 同一颗按钮：此刻它是"停止"
        wait(900);                         // 收尾是异步的
        const bool recorded = m_pending.size() > beforeVoice;
        lines << QStringLiteral("voice=%1 added=%2 failure=%3")
                     .arg(recorded ? QStringLiteral("ok") : QStringLiteral("unavailable"))
                     .arg(m_pending.size() - beforeVoice)
                     .arg(m_voice.lastFailure().isEmpty() ? QStringLiteral("<none>")
                                                          : m_voice.lastFailure());
    }

    // ---- [5] 待存列表、被拒与排布 ----
    describePending();
    lines << QStringLiteral("rejected=%1").arg(m_lastRejected.size());
    int index = 0;
    for (const attachment_drop::RejectedFile &rejected : std::as_const(m_lastRejected)) {
        lines << QStringLiteral("  rejected[%1] verdict=%2 reason=%3 path=%4")
                     .arg(index++)
                     .arg(QString::fromLatin1(attachment_drop::verdictName(rejected.verdict)))
                     .arg(attachment_drop::reasonText(rejected.verdict))
                     .arg(rejected.path);
    }
    lines << QStringLiteral("feedback=%1")
                 .arg(m_lastRejectionText.isEmpty()
                          ? QStringLiteral("<none>")
                          : QString(m_lastRejectionText).replace(QLatin1Char('\n'),
                                                                 QStringLiteral(" / ")));
    describePreview();
    {
        const QString shot = file + QStringLiteral(".png");
        lines << QStringLiteral("shot=%1 saved=%2").arg(shot).arg(grab().save(shot) ? 1 : 0);
    }

    // ---- [6] 点**保存**（真的那颗按钮）：内容一个字都没写，挂着的附件要能存下来 ----
    const int entriesBefore = timelineEntries().size();
    m_saveButton->click();
    waitForSave();
    wait(600);
    lines << QStringLiteral("save closed=%1 entriesBefore=%2 entriesAfter=%3")
                 .arg(isVisible() ? 0 : 1)
                 .arg(entriesBefore)
                 .arg(timelineEntries().size());
    index = 0;
    for (const QString &entry : timelineEntries()) {
        lines << QStringLiteral("  entry[%1] %2").arg(index++).arg(entry);
    }

    writeProbeReport(file, lines);
    // 这条探针自己收尾（它内部跑了几段局部事件循环，调用方不替它退）。
    QApplication::quit();
}

void QuickTimelineInputWindow::dumpGeometry(const QString &file) const
{
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    const QPoint origin = mapToGlobal(QPoint(0, 0));
    stream << "window=" << width() << "x" << height() << " origin=" << origin.x() << ","
           << origin.y() << " dpr=" << devicePixelRatioF() << "\n";
    const auto dump = [&](const char *name, const QWidget *widget) {
        if (widget == nullptr) {
            stream << name << "=null\n";
            return;
        }
        const QPoint pos = widget->mapTo(this, QPoint(0, 0));
        stream << name << "=" << pos.x() << "," << pos.y() << " " << widget->width() << "x"
               << widget->height() << " visible=" << (widget->isVisible() ? 1 : 0) << "\n";
    };
    dump("input", m_input);
    dump("preview", m_preview);
    dump("previewThumbs", m_preview != nullptr ? m_preview->thumbnailStrip() : nullptr);
    dump("previewFileArea", m_preview != nullptr ? m_preview->fileArea() : nullptr);
    dump("typeCombo", m_typeCombo);
    dump("addAttachment", m_addAttachmentButton);
    dump("cancel", m_cancelButton);
    dump("save", m_saveButton);
    // 行 0 的标题行是 layout 的第 0 项
    if (auto *rootLayout = layout(); rootLayout != nullptr && rootLayout->count() > 0) {
        if (auto *row = qobject_cast<QWidget *>(rootLayout->itemAt(0)->widget())) {
            dump("titleRow", row);
            const QList<QLabel *> labels = row->findChildren<QLabel *>();
            if (!labels.isEmpty()) {
                dump("titleLabel", labels.first());
            }
            if (auto *closeButton = row->findChild<QPushButton *>()) {
                dump("closeButton", closeButton);
            }
        }
    }
}

void QuickTimelineInputWindow::wireDictation()
{
    if (m_input == nullptr) {
        return;
    }
    m_input->setDictationHandlers([this]() { startDictation(); }, [this]() { stopDictation(); });
    refreshDictationButton();
}

void QuickTimelineInputWindow::startDictation()
{
    if (!m_dictation || m_input == nullptr) {
        return;
    }
    // 模型/忙/锚点/插入都由编排 module 处理；这里只把“提示往哪画”交给它。
    m_dictation->start(m_input, [this](const QString &text) { showDictationHint(text); });
}

void QuickTimelineInputWindow::stopDictation()
{
    if (!m_dictation) {
        return;
    }
    m_dictation->stop();
}

void QuickTimelineInputWindow::refreshDictationButton()
{
    if (m_input == nullptr || !m_dictation) {
        return;
    }
    QString reason;
    const DictationButton::State state = m_dictation->stateFor(m_input, &reason);
    m_input->setDictationState(state, reason);
    if (m_dictationButton != nullptr) {
        m_dictationButton->setState(state, reason);
    }
    // 识别中：不在按钮上转圈，改由按钮上方的「识别中. .. ...」提示表达（不占布局）。
    if (m_hint != nullptr) {
        if (m_dictation->isTranscribing() && m_dictation->target() == m_input
            && m_dictationButton != nullptr) {
            m_hint->showBusy(m_dictationButton, QStringLiteral("识别中"));
        } else {
            m_hint->endBusy();
        }
    }
}

void QuickTimelineInputWindow::showDictationHint(const QString &text)
{
    if (m_hint != nullptr && m_dictationButton != nullptr) {
        m_hint->showAbove(m_dictationButton, text);
        return;
    }
    m_input->showHint(text);
}

void QuickTimelineInputWindow::debugDictation(const QString &wavPath, const QString &reportPath)
{
    QByteArray pcm;
    {
        QFile file(wavPath);
        if (file.open(QIODevice::ReadOnly)) {
            const QByteArray all = file.readAll();
            const int data = all.indexOf("data");
            if (data >= 0 && data + 8 <= all.size()) {
                const int size = static_cast<int>(qFromLittleEndian<quint32>(
                    reinterpret_cast<const uchar *>(all.constData() + data + 4)));
                pcm = all.mid(data + 8, size);
            }
        }
    }

    QString outcome;
    QString failure;
    if (pcm.isEmpty()) {
        outcome = QStringLiteral("bad_wav");
    } else if (m_dictation == nullptr
               || !m_dictation->startWithoutCaptureForProbe(
                   m_input, [this](const QString &text) { showDictationHint(text); })) {
        outcome = QStringLiteral("start_failed");
    } else {
        m_dictation->feedForProbe(pcm);

        QEventLoop loop;
        const auto onFinished = connect(m_dictation.get(), &DictationController::finished, &loop,
                                        [&]() { outcome = QStringLiteral("finished"); loop.quit(); });
        const auto onEmpty = connect(m_dictation.get(), &DictationController::empty, &loop, [&]() {
            outcome = QStringLiteral("empty");
            loop.quit();
        });
        const auto onFailed = connect(m_dictation.get(), &DictationController::failed, &loop,
                                      [&](const QString &) {
                                          outcome = QStringLiteral("failed");
                                          loop.quit();
                                      });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        m_dictation->stop();
        // 纯静音会在 `stop()` 里同步收尾（`empty` 已经发过）：别再白等 30 秒。
        if (outcome.isEmpty()) {
            loop.exec();
        }
        disconnect(onFinished);
        disconnect(onEmpty);
        disconnect(onFailed);
        failure = m_dictation->lastFailure();
    }

    QFile report(reportPath);
    if (report.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QTextStream out(&report);
        out << "outcome=" << outcome << "\n";
        out << "modelState=" << dictation::modelStateName(dictation::Service::modelState()) << "\n";
        out << "state=" << static_cast<int>(m_dictation ? m_dictation->state()
                                                        : dictation::DictationSession::State::Idle)
            << "\n";
        out << "button=" << static_cast<int>(m_dictationButton != nullptr
                                                 ? m_dictationButton->state()
                                                 : m_input->dictationButton()->state())
            << "\n";
        out << "text=" << m_input->toPlainText() << "\n";
        out << "failure=" << failure << "\n";
    }
    QApplication::quit();
}
} // namespace jiwei
