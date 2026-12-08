#include "ImageViewerWindow.h"

#include "controls/ConfirmDialog.h"
#include "controls/HoverEffects.h"
#include "theme/Theme.h"
#include "windows/AttachmentStore.h"
#include "windows/file_reveal.h" // "打开所在目录"的判定（与视频播放窗、附件行共用一份）
#include "windows/window_frame.h"

#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QLabel>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QResizeEvent>
#include <QTextStream>
#include <QTransform>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrent/QtConcurrentRun>

namespace jiwei
{
namespace
{
// 缩放边界与步长（0.2~5.0、步进 0.2）。
constexpr double kMinZoom = 0.2;
constexpr double kMaxZoom = 5.0;
constexpr double kZoomStep = 0.2;

// 底部控件条的尺寸（内边距 16 与按钮 36 高）。
constexpr int kBarPadding = 16;
constexpr int kButtonHeight = 36;
constexpr int kButtonSpacing = 8; // 各按钮外边距 0,0,8,0

// 工作线程的产物：**已经缩到预算内**的 QImage 与这一段的耗时。QPixmap 必须回 UI 线程转。
struct DecodedImage
{
    QImage image;
    qint64 decodeUs = -1;
};

// 只缩不放；缩到预算内的 QImage。工作线程与 UI 快速路径共用同一份口径。
QImage boundedImage(const QImage &image)
{
    if (image.isNull()) {
        return QImage();
    }
    const QSize target = image_viewer_sizing::boundedSize(image.size());
    if (!target.isValid()) {
        return QImage();
    }
    return target == image.size()
               ? image
               : image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

// 工作线程：内存里的图缩到预算。取消位在缩放前后各看一次（大图缩放本身不可中断，
// 但至少不会在窗口已经关掉时再白做一次重采样）。
DecodedImage decodeBoundedImage(const QImage &image,
                                const std::shared_ptr<std::atomic_bool> &cancelled)
{
    DecodedImage result;
    QElapsedTimer timer;
    timer.start();
    if (cancelled != nullptr && cancelled->load(std::memory_order_relaxed)) {
        return result;
    }
    result.image = boundedImage(image);
    result.decodeUs = timer.nsecsElapsed() / 1000;
    return result;
}

// 工作线程：路径入口先读文件头、按预算 `setScaledSize` 解码（不先解全图）。
DecodedImage decodeBoundedFile(const QString &absolutePath,
                               const std::shared_ptr<std::atomic_bool> &cancelled)
{
    DecodedImage result;
    QElapsedTimer timer;
    timer.start();
    if (cancelled != nullptr && cancelled->load(std::memory_order_relaxed)) {
        return result;
    }
    result.image = image_viewer_sizing::loadBounded(absolutePath);
    result.decodeUs = timer.nsecsElapsed() / 1000;
    return result;
}

// 宽/高是"整窗含边框"的尺寸（800x600），resize 设的是客户区——折算收在
// `windows/window_frame.h`（与视频播放窗共用一份；时间线窗那边口径不同，见那个文件的说明）。
//
// 注意用 resize 而不是 setFixedSize：这里是可缩放，窗口要能改变大小、
// 也要能最大化（实测写成固定尺寸后最大化会失效，只剩 774x529 的"最大化"窗口）。

// 控件条按钮（交互按钮 + 边框圆角 8）：固定高 36、悬停放大 1.05。
void applyToolButtonStyle(QPushButton *button, const QColor &background, const QColor &foreground)
{
    button->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; color: %2;"
                                         " border: none; border-radius: 8px; font-size: 14px; }")
                              .arg(background.name(), foreground.name()));
}

HoverScaleButton *toolButton(const QString &text, int width, const QColor &background,
                             const QColor &foreground, QWidget *parent)
{
    auto *button = new HoverScaleButton(parent);
    button->setText(text);
    button->setFixedSize(width, kButtonHeight);
    button->setCursor(Qt::PointingHandCursor);
    applyToolButtonStyle(button, background, foreground);
    return button;
}

// 控件条里两组按钮之间的竖分隔线（1x20 的 BorderColor 细线）。
// 早期实现没有它——六颗按钮平铺时"复制/打开目录"与"放大/缩小/重置"分不出组，
// 这条线是本次的布局优化，两侧各留一个 kButtonSpacing 的间距。
QWidget *toolbarSeparator(QWidget *parent)
{
    auto *line = new QWidget(parent);
    line->setFixedSize(1, 20);
    line->setStyleSheet(QStringLiteral("background-color: %1;")
                            .arg(Theme::current().borderColor.name()));
    return line;
}

// 视图：Ctrl+滚轮缩放 + 左键拖拽平移。
class ZoomableView : public QGraphicsView
{
public:
    using QGraphicsView::QGraphicsView;

    std::function<void(double)> onWheelZoom;

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        // 仅在按住 Ctrl 时缩放，普通滚轮不缩放
        if (!(event->modifiers() & Qt::ControlModifier)) {
            QGraphicsView::wheelEvent(event);
            return;
        }
        const double delta = event->angleDelta().y() > 0 ? kZoomStep : -kZoomStep;
        if (onWheelZoom) {
            onWheelZoom(delta);
        }
        event->accept();
    }
};
} // namespace

ImageViewerWindow::ImageViewerWindow(const QImage &image, const QString &dataPath,
                                     const QString &imagePath, QWidget *owner)
    : ImageViewerWindow(QString(), dataPath, imagePath, owner, true)
{
    startImageDecode(image);
}

ImageViewerWindow::ImageViewerWindow(const QString &absolutePath, const QString &dataPath,
                                     const QString &imagePath, QWidget *owner)
    : ImageViewerWindow(absolutePath, dataPath, imagePath, owner, true)
{
    startFileDecode(absolutePath);
}

ImageViewerWindow::ImageViewerWindow(const QString &sourcePath, const QString &dataPath,
                                     const QString &imagePath, QWidget *owner, bool defer)
    // **不要**把 owner 传给 QWidget：那会让查看窗成为 owner 的子对象，owner 带
    // `WA_DeleteOnClose` 时（时间线窗/快速记录窗都是）一关就把查看窗一起析构——用户报的
    // "关时间线，图片查看器也跟着没了"。owner 只在 showEvent 里用来居中。
    : QWidget(nullptr)
    , m_sourcePath(sourcePath)
    , m_dataPath(dataPath)
    , m_imagePath(imagePath)
    , m_owner(owner)
    , m_decodeCancelled(std::make_shared<std::atomic_bool>(false))
{
    Q_UNUSED(defer); // 只为区分入口形状；真正的"先建窗、后解码"由公开入口随后调用
    // 候选 08 的计时起点：从进入构造入口到第一次绘制 / 位图装上。两个公开入口都会在
    // 这段里启动解码，窗口本身先建好（showEvent 只摆位置，不等图）。
    m_openClock.start();

    setWindowTitle(QStringLiteral("图片查看"));
    // 显式声明成顶层窗口（Window）。本窗不以打开它的窗口为 Qt 父对象
    // （见上面构造初始化列表）：它是独立顶层窗，owner 只提供"打开时居中"的参考，
    // 因此关掉时间线/快速记录/板窗都不会把它一起收走。
    setWindowFlags(Qt::Window);
    resize(800, 600);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // ---- 行 0：图片区 ----
    // 场景里先放一张空位图；解码完成后由 `installPixmap()` 换掉。查看窗长期只有
    // `m_pixmap` 这一份显示位图（`QGraphicsPixmapItem` 拿的是隐式共享副本）。
    m_scene = new QGraphicsScene(this);
    m_pixmapItem = m_scene->addPixmap(m_pixmap);
    m_view = new ZoomableView(m_scene, this);
    m_view->setRenderHint(QPainter::SmoothPixmapTransform);
    m_view->setDragMode(QGraphicsView::ScrollHandDrag);
    // 以鼠标位置为缩放锚点
    m_view->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setBackgroundBrush(Theme::current().background);
    layout->addWidget(m_view, 1);
    static_cast<ZoomableView *>(m_view)->onWheelZoom = [this](double delta) { zoomAt(delta); };

    // 解码期间的占位：图片区中央一句话。它是视口的子控件，不参与布局、不挡鼠标，
    // 位图装上就 hide()；窗口本身因此可以先 show()，版式与控件条先可用。
    m_placeholder = new QLabel(QStringLiteral("正在载入图片…"), m_view->viewport());
    m_placeholder->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_placeholder->setAlignment(Qt::AlignCenter);
    setPlaceholderText(QStringLiteral("正在载入图片…"));

    // ---- 行 1：底部控件条（Padding 16、CardBackground 底、顶边 1px BorderColor）----
    //
    // 早期实现把这一排放**顶部**；用户点名要和视频播放窗一样放到图片下面——两扇"点开就看"
    // 的小窗因此观感一致，图片区也拿到整块高度。原来的"缩放: NN%"信息条并进同一条：
    // 不再为一行读数单独占 39px，读数放在左侧操作之后（与播放器的"时间"同一位置）。
    m_controlBar = new QWidget(this);
    m_controlBar->setObjectName(QStringLiteral("viewerControlBar"));
    m_controlBar->setFixedHeight(kBarPadding * 2 + kButtonHeight);
    m_controlBar->setStyleSheet(QStringLiteral(
        "QWidget#viewerControlBar { background-color: %1; border-top: 1px solid %2; }")
                                    .arg(Theme::current().cardBackground.name(),
                                         Theme::current().borderColor.name()));
    auto *barLayout = new QHBoxLayout(m_controlBar);
    barLayout->setContentsMargins(kBarPadding, kBarPadding, kBarPadding, kBarPadding);
    barLayout->setSpacing(kButtonSpacing);

    // 左组（左对齐）
    auto *leftGroup = new QWidget(m_controlBar);
    Theme::setTransparentBackground(leftGroup);
    auto *leftLayout = new QHBoxLayout(leftGroup);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(kButtonSpacing);
    auto *copyButton = toolButton(QStringLiteral("复制"), 80, Theme::current().accentColor,
                                  Qt::white, leftGroup);
    auto *openFolderButton = toolButton(QStringLiteral("打开目录"), 90,
                                        Theme::color(ThemeColor::StatusGreen), Qt::white,
                                        leftGroup);
    leftLayout->addWidget(copyButton);
    leftLayout->addWidget(openFolderButton);
    // 这两颗是"彩色底 + 白字"：白字不能参与换主题的样式表重染（浅色的 cardBackground 也是
    // #ffffff，会被换成暗色、变成深字压深蓝底）。标记固定色，改由下面的主题回调按当前主题重设
    // ——底色里的 accent 仍要跟着明暗变（#3b82f6 / #0a84ff）。
    Theme::markFixedColors(copyButton);
    Theme::markFixedColors(openFolderButton);
    barLayout->addWidget(leftGroup);

    // 缩放读数（原底部信息条那一行）
    m_zoomInfo = new QLabel(QStringLiteral("缩放: 100%"), m_controlBar);
    m_zoomInfo->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; border: none; background: transparent;")
            .arg(Theme::current().textTertiary.name()));
    barLayout->addSpacing(kBarPadding);
    barLayout->addWidget(m_zoomInfo);
    barLayout->addStretch();

    // 右组（右对齐）
    // 布局优化：去掉早期实现的"关闭"按钮（系统标题栏已有 ✕，红色按钮既重复又抢眼），
    // 并在两组之间加一条竖分隔线，把"复制/打开目录"与"缩放操作"分开。
    auto *rightGroup = new QWidget(m_controlBar);
    Theme::setTransparentBackground(rightGroup);
    auto *rightLayout = new QHBoxLayout(rightGroup);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(kButtonSpacing);
    auto *zoomInButton = toolButton(QStringLiteral("放大"), 80, Theme::current().hoverColor,
                                    Theme::current().textSecondary, rightGroup);
    auto *zoomOutButton = toolButton(QStringLiteral("缩小"), 80, Theme::current().hoverColor,
                                     Theme::current().textSecondary, rightGroup);
    m_zoomInButton = zoomInButton;
    m_zoomOutButton = zoomOutButton;
    auto *resetButton = toolButton(QStringLiteral("重置"), 80, Theme::current().hoverColor,
                                   Theme::current().textSecondary, rightGroup);
    rightLayout->addWidget(zoomInButton);
    rightLayout->addWidget(zoomOutButton);
    rightLayout->addWidget(resetButton);
    barLayout->addWidget(toolbarSeparator(m_controlBar));
    barLayout->addWidget(rightGroup);
    layout->addWidget(m_controlBar);

    connect(copyButton, &QPushButton::clicked, this, [this]() {
        // **复制仍是原图质量，但全图不常驻**（架构审查候选 6 / ADR-0069）：
        //   - 已存图片（有路径）：点按时按路径重解一次原图，复制完就放掉。24MP 的瞬时峰值
        //     约 96 MB，只在这一下发生，可接受；
        //   - 待存图片 / 探针（没有路径）：复制显示位图。原图在待存列表里还有一份，查看窗
        //     不为了复制再留一个长期持有者（预算内的显示位图已足够看清内容）。
        //   - 候选 08：解码还在路上时点复制，待存入口手上还有那张原始 QImage（装上位图就放掉），
        //     按它复制；路径入口始终按路径重解，与是否解完无关。
        QImage image;
        if (m_sourcePath.isEmpty()) {
            image = m_pendingImage.isNull() ? m_pixmap.toImage() : m_pendingImage;
        } else {
            image = image_viewer_sizing::loadOriginal(m_sourcePath);
        }
        if (image.isNull()) {
            image = m_pixmap.toImage(); // 文件被移走 / 坏了：至少复制看得见的这一张
        }
        QGuiApplication::clipboard()->setImage(image);
        // 复制反馈（提示框"图片已复制到剪贴板"）
        MessageBoxWindow::information(this, QStringLiteral("提示"),
                                      QStringLiteral("图片已复制到剪贴板"));
    });
    connect(openFolderButton, &QPushButton::clicked, this, [this]() {
        // 无路径（快速记录预览）：打开 images 目录（_imagePath 为空的分支）
        if (m_imagePath.isEmpty()) {
            const QString imagesDir = m_dataPath + QStringLiteral("/images");
            if (QDir(imagesDir).exists()) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(imagesDir));
            } else {
                MessageBoxWindow::information(this, QStringLiteral("提示"),
                                              QStringLiteral("图片目录不存在"));
            }
            return;
        }
        // "存在就选中它 / 目录还在就打开目录 / 都不在"这条判定只有一份（见 windows/file_reveal.h）
        // 路径怎么解析也只有一份（`attachmentFullPath`：绝对原样、相对拼数据目录）——"重新定位"
        // 之后的图片是绝对路径，拼数据目录会拼成 `数据目录/D:/x.png`（票 08）。
        const QString target = attachment_store::attachmentFullPath(m_dataPath, m_imagePath);
        if (file_reveal::revealInExplorer(target) == file_reveal::RevealOutcome::NothingFound) {
            // 失败提示（"图片文件不存在"）
            MessageBoxWindow::information(this, QStringLiteral("提示"),
                                          QStringLiteral("图片文件不存在"));
        }
    });
    connect(zoomInButton, &QPushButton::clicked, this, [this]() { zoomAt(kZoomStep); });
    connect(zoomOutButton, &QPushButton::clicked, this, [this]() { zoomAt(-kZoomStep); });
    connect(resetButton, &QPushButton::clicked, this, [this]() {
        m_zoom = m_initialZoom;
        m_view->setTransform(QTransform::fromScale(m_zoom, m_zoom));
        m_view->centerOn(0, 0);
        updateZoomInfo();
    });

    // 视图底色是**打开时取下来的一支刷子**，不是随主题变化的角色：`Theme::apply` 重绘
    // 整窗时它仍会按旧色填，图片区那一大片（通常正是窗口的主体）就停在打开时的主题上，
    // 看起来"图片查看窗不跟着换主题"，重新打开一次才恢复。这里跟着当前主题重设。
    // 两颗"彩色底 + 白字"按钮是固定色（见上面标记处），也在这里按当前主题重设底色。
    Theme::onThemeChanged(this, [this, copyButton, openFolderButton]() {
        applyToolButtonStyle(copyButton, Theme::current().accentColor, Qt::white);
        applyToolButtonStyle(openFolderButton, Theme::color(ThemeColor::StatusGreen), Qt::white);
        if (m_placeholder != nullptr) {
            m_placeholder->setStyleSheet(
                QStringLiteral("color: %1; background: transparent; font-size: 14px;")
                    .arg(Theme::current().textTertiary.name()));
        }
        if (m_view == nullptr) {
            return;
        }
        m_view->setBackgroundBrush(Theme::current().background);
        m_view->resetCachedContent();
        m_view->viewport()->update();
    });

    Theme::registerThemeWindow(this);
}

ImageViewerWindow::~ImageViewerWindow()
{
    // 在途解码的回调已经随 QFutureWatcher（本窗的孩子）一起断开；这里再置一次取消位，
    // 让工作线程在真正解码前后尽早放弃。绝不在析构后回填控件。
    if (m_decodeCancelled != nullptr) {
        m_decodeCancelled->store(true, std::memory_order_relaxed);
    }
}

bool ImageViewerWindow::canOpenPath(const QString &absolutePath)
{
    if (absolutePath.isEmpty()) {
        return false;
    }
    const QFileInfo info(absolutePath);
    if (!info.exists() || !info.isFile()) {
        return false;
    }
    // 只问文件头（`QImageReader::size()`），不解像素：24MP 的几张图不会因为"先打开再说"
    // 先卡一下。头都读不出的内容（`not a png`）在这里就判死。
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QSize source = reader.size();
    return source.isValid() && !source.isEmpty();
}

void ImageViewerWindow::startImageDecode(const QImage &image)
{
    if (image.isNull()) {
        setPlaceholderText(QStringLiteral("无法显示这张图片"));
        return;
    }
    m_pendingImage = image;
    const QSize target = image_viewer_sizing::boundedSize(image.size());
    if (!target.isValid()) {
        m_pendingImage = QImage();
        setPlaceholderText(QStringLiteral("无法显示这张图片"));
        return;
    }
    // 预算内：没有解码，也没有重采样，`QPixmap::fromImage` 只是一次贴图；不必为它开线程。
    if (target == image.size()) {
        const QPixmap pixmap = QPixmap::fromImage(image);
        m_pendingImage = QImage();
        installPixmap(pixmap, 0);
        return;
    }

    m_decodePending = true;
    auto *watcher = new QFutureWatcher<DecodedImage>(this);
    connect(watcher, &QFutureWatcher<DecodedImage>::finished, this, [this, watcher]() {
        const DecodedImage decoded = watcher->result();
        watcher->deleteLater();
        m_decodePending = false;
        if (m_decodeCancelled->load(std::memory_order_relaxed)) {
            return; // 窗口已经关了：结果直接丢掉
        }
        m_pendingImage = QImage(); // 只留显示位图（ADR-0069）
        if (decoded.image.isNull()) {
            setPlaceholderText(QStringLiteral("无法显示这张图片"));
            return;
        }
        installPixmap(QPixmap::fromImage(decoded.image), decoded.decodeUs);
    });
    const auto cancelled = m_decodeCancelled;
    watcher->setFuture(QtConcurrent::run([image, cancelled]() {
        return decodeBoundedImage(image, cancelled);
    }));
}

void ImageViewerWindow::startFileDecode(const QString &absolutePath)
{
    if (!canOpenPath(absolutePath)) {
        // 产品路径由 `canOpenPath()` 在调用方预检；这里兜住探针直接传来的坏路径：
        // 窗口仍可被探针收尾，但明确说"没有画面"，不装假图。
        setPlaceholderText(QStringLiteral("无法显示这张图片"));
        return;
    }

    m_decodePending = true;
    auto *watcher = new QFutureWatcher<DecodedImage>(this);
    connect(watcher, &QFutureWatcher<DecodedImage>::finished, this, [this, watcher]() {
        const DecodedImage decoded = watcher->result();
        watcher->deleteLater();
        m_decodePending = false;
        if (m_decodeCancelled->load(std::memory_order_relaxed)) {
            return; // 窗口已经关了：结果直接丢掉
        }
        if (decoded.image.isNull()) {
            // 头过了、像素解不出来（截断 / 解码器失败）：不装假图，留一句话。
            setPlaceholderText(QStringLiteral("无法显示这张图片"));
            return;
        }
        installPixmap(QPixmap::fromImage(decoded.image), decoded.decodeUs);
    });
    const auto cancelled = m_decodeCancelled;
    watcher->setFuture(QtConcurrent::run([absolutePath, cancelled]() {
        return decodeBoundedFile(absolutePath, cancelled);
    }));
}

void ImageViewerWindow::installPixmap(const QPixmap &pixmap, qint64 decodeUs)
{
    if (pixmap.isNull()) {
        return;
    }
    m_pixmap = pixmap;
    m_decodeUs = decodeUs;
    m_firstPixmapUs = m_openClock.nsecsElapsed() / 1000;
    if (m_pixmapItem != nullptr) {
        m_pixmapItem->setPixmap(m_pixmap);
    }
    if (m_placeholder != nullptr) {
        m_placeholder->hide();
    }
    if (isVisible() && m_windowPlaced) {
        applyInitialFit();
    }
    if (m_view != nullptr) {
        m_view->resetCachedContent();
        m_view->viewport()->update();
    }
    updateZoomInfo();
}

void ImageViewerWindow::applyInitialFit()
{
    if (m_pixmap.isNull() || m_view == nullptr) {
        m_fitPending = true;
        return;
    }
    // resize 之后布局还没跑，视口尺寸仍是旧的；先让布局收敛再算"适配窗口"的初始缩放，
    // 否则会按旧视口算出偏大的比例（表现为图片一开始就超出窗口）。
    if (layout() != nullptr) {
        layout()->activate();
    }
    const int viewWidth = m_view->viewport()->width();
    const int viewHeight = m_view->viewport()->height();
    const QSize fitViewport = m_fitViewport.isValid() && !m_fitViewport.isEmpty()
                                  ? m_fitViewport
                                  : QSize(viewWidth, viewHeight);
    if (fitViewport.width() <= 0 || fitViewport.height() <= 0) {
        m_fitPending = true; // 还没有真实视口，等下一次 show/resize 再算
        return;
    }
    const double fitWidth = double(fitViewport.width()) / qMax(1, m_pixmap.width());
    const double fitHeight = double(fitViewport.height()) / qMax(1, m_pixmap.height());
    m_initialZoom = qMin(qMin(fitWidth, fitHeight), 1.0);
    m_zoom = m_initialZoom;
    m_view->setTransform(QTransform::fromScale(m_zoom, m_zoom));
    m_view->centerOn(0, 0);
    m_fitPending = false;
    updateZoomInfo();
}

void ImageViewerWindow::setPlaceholderText(const QString &text)
{
    if (m_placeholder == nullptr) {
        return;
    }
    m_placeholder->setText(text);
    m_placeholder->setStyleSheet(
        QStringLiteral("color: %1; background: transparent; font-size: 14px;")
            .arg(Theme::current().textTertiary.name()));
    m_placeholder->adjustSize();
    if (m_pixmap.isNull()) {
        m_placeholder->show();
        m_placeholder->raise();
    }
    positionPlaceholder();
}

void ImageViewerWindow::positionPlaceholder()
{
    if (m_placeholder == nullptr || m_view == nullptr) {
        return;
    }
    QWidget *viewport = m_view->viewport();
    m_placeholder->adjustSize();
    m_placeholder->move(qMax(0, (viewport->width() - m_placeholder->width()) / 2),
                        qMax(0, (viewport->height() - m_placeholder->height()) / 2));
}

void ImageViewerWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    Theme::registerThemeWindow(this);
    // 候选 08 的"窗口出现"以 showEvent 为准：窗口这时已经上屏、标题/几何/控件条先可用，
    // 不等解码。第一次绘制还要过一拍（占位文字本身要装字体），不并进这个数。
    if (m_openVisibleUs < 0) {
        m_openVisibleUs = m_openClock.nsecsElapsed() / 1000;
    }
    if (!m_windowPlaced) {
        m_windowPlaced = true;
        // 先按当前设计整窗尺寸折算客户区（800x600 在 200% DPI 下边框+标题栏占 68 物理像素，
        // 直接 resize(800,600) 会让整窗比早期实现大一圈），再按折算后的视口算初始缩放。
        applyFrameSize(this, 800, 600);
        if (layout() != nullptr) {
            layout()->activate();
        }
        // 位图可能还在工作线程：先记下"打开这一刻"的视口，迟到安装时仍按它算初始适配。
        if (m_view != nullptr) {
            m_fitViewport = m_view->viewport()->size();
        }
        // 打开时居中在 owner 上。owner 已经关掉/销毁时不做，
        // 交给系统默认摆放——这时查看窗仍按自己的生命周期继续开着。
        if (m_owner != nullptr) {
            QWidget *ownerWindow = m_owner->window();
            if (ownerWindow != nullptr && ownerWindow->isVisible()) {
                const QPoint center = ownerWindow->frameGeometry().center();
                move(center.x() - width() / 2, center.y() - height() / 2);
            }
        }
    }
    positionPlaceholder();
    if (m_fitPending && !m_pixmap.isNull()) {
        applyInitialFit();
    }
}

void ImageViewerWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    positionPlaceholder();
    // 窗口放大时 QGraphicsView 只重绘"新暴露"的那部分，但在最大化动画/一次性跳到大尺寸时
    // 新区域的像素可能是陈旧的（实测表现为图片区边上残留上一层窗口的内容）。这里在改变
    // 大小后主动让整个视口重绘一次，代价只有一次整帧，换来放大/最大化后背景干净。
    if (m_view != nullptr) {
        m_view->resetCachedContent();
        m_view->viewport()->update();
        m_view->invalidateScene(m_view->sceneRect(), QGraphicsScene::BackgroundLayer);
    }
}

void ImageViewerWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && m_view != nullptr) {
        // 最大化/还原是一次性的大尺寸跳变，同样补一次整视口重绘
        m_view->resetCachedContent();
        m_view->viewport()->update();
    }
}

void ImageViewerWindow::closeEvent(QCloseEvent *event)
{
    // 用户关窗就是"这一张不再需要"：立刻取消在途解码，并放掉待存入口那张原始位图。
    // 产品入口都带 `WA_DeleteOnClose`，析构也会再置一次；这里让"关闭但还没析构"的窗口
    // 同样不再装图、不再持有原图。
    if (m_decodeCancelled != nullptr) {
        m_decodeCancelled->store(true, std::memory_order_relaxed);
    }
    m_pendingImage = QImage();
    QWidget::closeEvent(event);
}

void ImageViewerWindow::zoomAt(double delta)
{
    const double next = qBound(kMinZoom, m_zoom + delta, kMaxZoom);
    if (qFuzzyCompare(next, m_zoom)) {
        return;
    }
    m_zoom = next;
    m_view->setTransform(QTransform::fromScale(m_zoom, m_zoom));
    updateZoomInfo();
}

void ImageViewerWindow::updateZoomInfo()
{
    m_zoomInfo->setText(QStringLiteral("缩放: %1%").arg(qRound(m_zoom * 100)));
}

void ImageViewerWindow::debugZoomClicks(int clicks)
{
    for (int i = 0; i < qAbs(clicks); ++i) {
        if (clicks > 0) {
            m_zoomInButton->click();
        } else {
            m_zoomOutButton->click();
        }
    }
}

void ImageViewerWindow::dumpGeometry(const QString &file)
{
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    // 顺带把整窗离屏截图存到同名 .png（--grab-page 抓的是"最后 show 的窗口"，
    // 这个窗口由 --show viewer 创建，走那条路会抓到主窗，所以在这里自己存）
    grab().save(file + QStringLiteral(".png"));
    QTextStream stream(&out);
    stream << "window=" << width() << "x" << height() << " dpr=" << devicePixelRatioF() << "\n";
    const auto report = [&](const char *name, const QWidget *widget) {
        if (widget == nullptr) {
            return;
        }
        const QPoint pos = widget->mapTo(this, QPoint(0, 0));
        stream << name << "=" << pos.x() << "," << pos.y() << " " << widget->width() << "x"
               << widget->height() << "\n";
    };
    report("controlBar", m_controlBar);
    // 控件条里的按钮（左：复制/打开目录；右：放大/缩小/重置）
    if (m_controlBar != nullptr) {
        int index = 0;
        for (QPushButton *button : m_controlBar->findChildren<QPushButton *>()) {
            const QPoint pos = button->mapTo(this, QPoint(0, 0));
            stream << "controlBarButton" << index++ << "=" << button->text() << " " << pos.x()
                   << "," << pos.y() << " " << button->width() << "x" << button->height() << "\n";
        }
    }
    report("viewport", m_view != nullptr ? m_view->viewport() : nullptr);
    report("zoomInfo", m_zoomInfo);
    // 显示位图：长边应当 ≤ 预算（路径入口先按文件头缩过；内存入口也走同一预算）。
    // 端到端用 `--viewer-image <大图>` 开一张 24MP 图再读这一行。
    const QSize display = displaySize();
    stream << "displayPixmap=" << display.width() << "x" << display.height()
           << " displayBudget=" << displayMaxSide() << "\n";
    stream << "zoom=" << qRound(m_zoom * 100) << "% initial=" << qRound(m_initialZoom * 100)
           << "%\n";
    // 候选 08：窗口先出现、图后到。改前 `firstPixmapUs` 早于 `openVisibleUs`
    // （解码在构造里，完成后才 show）；改后应当反过来。
    stream << "openVisibleUs=" << m_openVisibleUs << " decodeUs=" << m_decodeUs
           << " firstPixmapUs=" << m_firstPixmapUs
           << " decodePending=" << (m_decodePending ? 1 : 0) << "\n";
    stream.flush();
    out.close();
}

} // namespace jiwei
