// 图片查看器窗口。
//
// 版式（逻辑像素）：
//   整窗 800x600、可缩放（打开时居中在 owner 上；owner 不是 Qt 父对象）、
//   标题"图片查看"、底色背景。
//   两行网格布局：
//     行 0 *     图片区（背景底、裁剪、手型光标、Ctrl+滚轮以鼠标为锚点缩放、左键拖拽平移）
//     行 1 自适应 底部控件条：内边距 16、CardBackground 底、顶边 1px BorderColor。
//                里面是左右两组水平排列——
//                左：复制 80x36（AccentColor 白字）+ 8 间距 + 打开目录 90x36（#10B981 白字）
//                中：缩放读数"缩放: NN%" 12px TextTertiary（原底部信息条并进这一行）
//                右：放大/缩小/重置 各 80x36（HoverColor 底 + TextSecondary 字，各留 8 间距）
//                控件条总高 = 16 + 36 + 16 = 68；两组之间是弹簧（**不能**靠布局 spacing 出间距，
//                否则两组按钮之间会多出 8）。
//
// **与早期实现的不同**：早期实现的操作按钮在图片**上方**、缩放读数单独占一行；用户点名要
// 和视频播放窗一样把操作放到最下面，两扇"点开就看"的小窗因此观感一致，图片区拿到整块高度。
// 分组、按钮尺寸与配色仍按既有设计。
//
// 缩放的模型按当前设计：对图片做缩放变换(+位移动画)，范围 0.2~5.0、
// 步进 0.2，初始为"适配窗口且不放大"（min(fit, 1.0)），重置回到该初始值。
//
// **内存口径（架构审查候选 6 / ADR-0069）**：窗口长期只留**一份显示位图**（`m_pixmap`，
// 长边按 `ImageViewerSizing` 的预算缩到 2560）；不再同时持有 QImage + QPixmap。两个入口都
// 在窗口里完成缩放：路径入口先读文件头再 `setScaledSize` 解码（不先解全图），内存位图入口
// 收下调用方那张（待存图片 / 探针），缩完就丢。"复制"仍按原图质量：已存图片在点按时按路径
// 重解一次（瞬时峰值，见 cpp 里的注释），待存图片复制显示位图。
//
// **打开时序（架构审查候选 8）**：窗口先建好并 `show()`（图片区里是一句"正在载入图片…"），
// 解码 / 缩放放到工作线程；完成后回 UI 线程装 `QPixmap`。工作线程只产出预算内的 `QImage`，
// 因此 ADR-0069 的长期内存口径不变。关闭 / 快速切图时窗口析构会置取消位并让在途回调失效，
// 不会回填到已销毁的控件。失败路径仍由 `canOpenPath()` / 空位图判断，调用方不打开空窗。
#pragma once

#include "windows/ImageViewerSizing.h"

#include <QElapsedTimer>
#include <QImage>
#include <QPointer>
#include <QPixmap>
#include <QSize>
#include <QString>
#include <QWidget>

#include <atomic>
#include <memory>

class QGraphicsPixmapItem;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QPushButton;

namespace jiwei
{

class ImageViewerWindow : public QWidget
{
    Q_OBJECT

public:
    /// 内存里的位图入口（待存图片 / 探针）：先缩到显示预算，再只留 QPixmap。
    /// imagePath 为相对数据目录的路径（供"打开目录"定位；空则打开 images 目录）。
    ///
    /// `owner` **只是居中参考，不是 Qt 父对象**：查看窗的生命周期只由用户关它或
    /// 应用退出决定。打开它的时间线/快速记录/板窗先关掉，不能把这个窗一起带走
    /// （与同样独立打开的板窗一致）。
    ImageViewerWindow(const QImage &image, const QString &dataPath, const QString &imagePath,
                      QWidget *owner = nullptr);

    /// 磁盘路径入口（已存图片）：窗口自己按预算解码，长期只留一份显示位图。
    /// absolutePath 是**实际解码位置**（已按 `attachment_store::attachmentFullPath` 解析）；
    /// imagePath 仍是条目里的原路径（供"打开目录"）。`owner` 同上一入口。
    ///
    /// 解码在工作线程；窗口先上屏并显示占位。调用方应先用 `canOpenPath()` 预检
    /// （文件不在 / 头都读不出 = 不打开空窗）。
    ImageViewerWindow(const QString &absolutePath, const QString &dataPath,
                      const QString &imagePath, QWidget *owner = nullptr);

    ~ImageViewerWindow() override;

    /// 路径入口的**便宜预检**：文件存在且图片头读得出有效尺寸。只读文件头，不解码像素；
    /// 调用方据此不打开空窗（文件丢了 / 内容坏到连头都不对）。头之后才失败的情况很少见，
    /// 那时窗口会留着"无法显示这张图片"的占位，不给出假图。
    static bool canOpenPath(const QString &absolutePath);

    /// 路径入口是否已经装上了显示位图（异步解码完成前是 false）。调用方不要再用它决定
    /// "要不要打开窗口"——那件事走 `canOpenPath()`；它现在只表示"图到了没有"。
    bool hasImage() const { return !m_pixmap.isNull(); }
    /// 实际显示位图的尺寸（预算内；`hasImage()` 为假时是无效尺寸）。
    QSize displaySize() const { return m_pixmap.isNull() ? QSize() : m_pixmap.size(); }
    /// 显示位图的长边预算（探针与 ADR 引用同一个数）。
    static constexpr int displayMaxSide() { return image_viewer_sizing::kDisplayMaxSide; }

    /// 探针（候选 08）：从构造入口起算的"窗口上屏（showEvent）"、"解码结束"、"pixmap 装上"。
    /// 没发生过的值仍是 -1。
    qint64 openVisibleUs() const { return m_openVisibleUs; }
    qint64 decodeUs() const { return m_decodeUs; }
    qint64 firstPixmapUs() const { return m_firstPixmapUs; }
    bool decodePending() const { return m_decodePending; }

    /// 调试（--debug-dump-viewer）：把控件条/图片区/缩放读数与各按钮的几何写进文本（版式核对用）。
    void dumpGeometry(const QString &file);
    /// 调试（--viewer-zoom <n>）：点 n 次"放大"（n 为负则点"缩小"），核对缩放链路与上下限。
    void debugZoomClicks(int clicks);

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    /// 不接位图的那一段：先把窗口与占位建好，由两个公开入口随后启动解码 / 直接安装。
    /// 末尾的 `defer` 只是把私有入口与同形状的公开路径入口区分开（值恒为 true）。
    ImageViewerWindow(const QString &sourcePath, const QString &dataPath,
                      const QString &imagePath, QWidget *owner, bool defer);

    void startFileDecode(const QString &absolutePath);
    void startImageDecode(const QImage &image);
    /// UI 线程：装显示位图（获取 `m_pixmap` 的唯一入口；`QGraphicsPixmapItem` 拿同一份数据）。
    void installPixmap(const QPixmap &pixmap, qint64 decodeUs);
    /// 按当前视口算"适配窗口且不放大"的初始缩放（窗口已上屏或位图迟到时都能用）。
    void applyInitialFit();
    void positionPlaceholder();
    void setPlaceholderText(const QString &text);

    void zoomAt(double delta);
    void updateZoomInfo();

    /// 长期只留这一份显示位图（QGraphicsPixmapItem 持有的是同一份数据的隐式共享）。
    QPixmap m_pixmap;
    /// 已存图片的实际位置（"复制"时按它重解一次原图）；待存 / 探针为空。
    QString m_sourcePath;
    QString m_dataPath;
    QString m_imagePath;
    /// 打开它的那一扇窗（只用来把查看窗居中摆过去；不构成所有权，owner 先关掉也
    /// 不会析构本窗）。QPointer 让 owner 已销毁时这里自动变空。
    QPointer<QWidget> m_owner;

    QGraphicsScene *m_scene = nullptr;
    QGraphicsPixmapItem *m_pixmapItem = nullptr;
    QGraphicsView *m_view = nullptr;
    QLabel *m_placeholder = nullptr;
    QLabel *m_zoomInfo = nullptr;
    QWidget *m_controlBar = nullptr;
    QPushButton *m_zoomInButton = nullptr; // 调试里直接点它们
    QPushButton *m_zoomOutButton = nullptr;
    double m_zoom = 1.0;
    double m_initialZoom = 1.0;
    bool m_fitPending = true;
    bool m_windowPlaced = false;
    /// showEvent 里布局刚收敛时的视口尺寸：位图迟到时仍按"打开那一刻"的视口算初始适配，
    /// 与同步解码时代的口径一致（不把窗口在加载期间的变化算进初始缩放）。
    QSize m_fitViewport;

    /// 内存位图入口在解码完成前留一份（隐式共享，不复制像素）；装上位图后立刻放掉。
    /// 它只服务"解码"和"加载期间点复制"两个瞬时动作，不是长期持有者。
    QImage m_pendingImage;

    /// 在途解码的取消位：窗口析构时置位；工作线程在真正解码 / 缩放前后各看一次。
    std::shared_ptr<std::atomic_bool> m_decodeCancelled;

    /// 候选 08 探针：从构造入口起算。
    QElapsedTimer m_openClock;
    qint64 m_openVisibleUs = -1;
    qint64 m_decodeUs = -1;
    qint64 m_firstPixmapUs = -1;
    bool m_decodePending = false;
};

} // namespace jiwei
