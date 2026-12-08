// windows.h 必须在 Qt 头之前包含（否则 winnt.h 会报 "No Target Architecture"）：
// showEvent 里要用 SM_CXSIZEFRAME / SM_CXPADDEDBORDER / SM_CYCAPTION 换算整窗尺寸。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <utility>

#include "TimelineWindow.h"

#include "controls/CalendarDatePicker.h"
#include "controls/AttachmentDropTarget.h" // 整张卡都接得住拖进来的文件（票 07 的接收面扩张）
#include "controls/AttachmentAreaView.h" // 附件区组装（三个渲染点共用的一套，候选 5 / ADR-0042）
#include "controls/CappedScrollArea.h"     // "最多 3 行、超出的内部滚"（预览区/编辑卡/卡片共用）
#include "controls/AttachmentRowChassis.h" // 附件行的几何（"最多 3 行"的每行高从它算，候选 4）
#include "controls/CardText.h"             // 卡片正文（任意位置换行 + 最多 N 行 + 展开）
#include "controls/ConfirmDialog.h"
#include "controls/CustomComboBox.h"
#include "controls/FloatingHint.h"
#include "controls/HoverEffects.h"
#include "controls/ImageStrip.h"
#include "controls/LayoutSettle.h" // 展开/收起的"冻住重绘 + 当场算完"（与目标卡片共用）
#include "controls/LinkRow.h"      // 附件区末尾那一行「展开更多 / 收起」
#include "controls/MenuPanel.h"

#include "controls/SaveFailureText.h" // 保存失败那一句（与快速记录窗、设置页共用一份写法）
#include "controls/SaveProgressOverlay.h" // 保存进度圈（替代等待光标）
#include "controls/ScrollSurface.h"
#include "controls/SessionIcons.h" // 共用矢量图标（"添加附件"那颗读 kFolderIcon）
#include "dictation/Service.h"
#include "windows/DictationController.h"
#include "dictation/TextRules.h"
#include "controls/VectorIcon.h"
#include "controls/VoiceRecordBar.h" // 录音条（票 09）：两个入口共用同一个控件
#include "core/CoreError.h"
#include "probes/ProbeReport.h" // 探针报告那两段共用写法（writeProbeReport / describeFileRowLine）
#include "probes/TimelineProbes.h" // 探针面（friend；仪表挂载点见构造与重建那几处）
#include "theme/Theme.h"
// 显式列一次（它在 TimelineWindow.h 里已经进来了）：AUTOMOC 要在这个源文件上看到它，
// 才会为带 Q_OBJECT 的 `AttachmentFileRow` 生成 moc（与 controls/ImageStrip.h 同一条理由）。
#include "windows/AttachmentFileRow.h"
#include "windows/RowHeight.h" // "一行多高"的口径（只建屏幕上的行要用它估）
#include "windows/RowWindow.h" // 窗口计算：该建哪几行、上下各留多高的空档
#include "windows/VoicePlayerRow.h" // 同上：带 Q_OBJECT 的播放条（票 10）

#include <QComboBox>
#include <QApplication>
#include <QAudioDevice> // 探针注入"没有麦克风"那个空设备（唯一碰系统设备的那一步留的口子）
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QCloseEvent>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpacerItem>
#include <QTextStream>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>
#include <QtEndian>

namespace jiwei
{
namespace
{
// ---- 时间线窗版式的固定尺寸（逻辑像素，取自版式与实机截图实测）----
constexpr int kWindowWidth = 550;   // 窗口宽（含边框）
constexpr int kWindowHeight = 660;  // 窗口高（含边框）
constexpr int kOuterMargin = 20;    // 外层网格 Margin
constexpr int kShadowMargin = 6;    // HoverCardFrame 的阴影绘制余量（见 HoverEffects.h）
constexpr int kCardRadius = 12;     // 时间线条目卡片圆角
constexpr int kCardPadding = 16;    // contentStack Margin
constexpr int kRailWidth = 24;      // 时间轴列宽（网格第 0 列）
constexpr int kRailGap = 3;         // 卡片控件左缘相对时间轴列右缘的间距（见下）
constexpr int kRowGap = 4;          // 条目行间距：视觉 16 - 2*6（阴影余量）
constexpr int kHeaderHeight = 32;   // 标题行高（按钮 40x32，标题 24px 行高约 32）
constexpr int kHeaderTopGap = 20;   // 版式标题行外边距 0,20,0,28
constexpr int kHeaderBottomGap = 28;
constexpr int kFilterRowHeight = 32;
constexpr int kDateRowGap = 10;      // FilterPanel 第二行 Margin 0,10,0,0
constexpr int kFilterLeftGap = 12;   // InputPanel / FilterPanel Margin left
constexpr int kFilterBottomGap = 14; // 视觉 20 - 6（阴影余量）
constexpr int kContentBottomGap = 10;// 视觉 16 - 6（阴影余量）
constexpr int kButtonRadius = 8;
constexpr int kThumbWidth = 180;  // 条目图片显示上限（图片最大宽/最大高）
constexpr int kThumbHeight = 120;
constexpr int kThumbGap = 8;      // 缩略图排的横竖间距（每一项让出的项边距即它；
                                  // `collapsedThumbnailLimit` 按它折算一行放得下几张）
/// 卡片正文**收起时最多几行**（用户点名：给整条记录一个最高高度，超出的给省略号 + 展开全文）
constexpr int kCardTextMaxLines = 4;
/// 卡片**收起时**缩略图区最多几行、行区（语音 / 其它文件 / 丢失的附件）最多几行
/// （规格第 14 条："整条记录因此有最高高度：4 行正文 + 各 3 行的缩略图区与附件行区"）。
///
/// 卡片这一处与编辑卡/添加面板**不一样**：那两处是"最多 3 行、超出的在它自己那块里滚"
/// （`CappedScrollArea`，用户在里面整理待存附件）；卡片是**读**的一侧，列表里再嵌一个滚动区
/// 会让滚轮不知道滚谁，所以超出的收起来，末尾给一行「展开更多（还有 N 项）」——与正文那一行
/// 「展开全文」同一种手法、同一份观感。实测（`build/tools/test-card-attachments.py`）：
/// 12 张图的条目从前卡片高 853（视口只有 591），现在收起 3 行。
constexpr int kAttachmentThumbRows = 3;
constexpr int kAttachmentRowRows = 3;
/// **编辑时文字区域的上限**（用户点名："文字区域要给个合适的高度"）：到这儿就内部滚动。
/// 添加面板给得宽一点（那是新写一条），行内编辑卡窄一点（它只是改一条）。
constexpr int kInputTextMaxHeight = 200;
constexpr int kEditTextMaxHeight = 160;

/// 滚动更新的**合并窗口**（ADR-0079）：拖动滚动条时 `valueChanged` 一秒可能上百次，
/// 而一次窗口重算在 20k 行时约 8~11ms。取一帧（16ms）把这一帧内的事件合成一次，滚动条
/// 本身立刻跟手，内容最多晚一帧落定——再短就压不住事件积压，再长就能看出内容滞后。
constexpr int kScrollUpdateCoalesceMs = 16;

/// 界面手上这份 `m_rows` 的基线指纹（与写会话那一趟读的是同一条 `timelineEntryDigest`）。
/// 写完只补一行的前提是"写会话打开的那棵树与这里逐条相同"；对不上就整份 `reload()`。
quint64 timelineDigestOfRows(const QList<TimelineRow> &rows)
{
    quint64 digest = kTimelineDigestSeed;
    for (const TimelineRow &row : rows) {
        digest = timelineEntryDigest(digest, row.index, row.timestamp, row.type, row.content,
                                     row.attachments);
    }
    return digest;
}

/// 写会话交回的一行 → 界面那份 `TimelineRow`（同形，只换册子）。
TimelineRow timelineRowFromSnapshot(const TimelineEntrySnapshot &snapshot)
{
    TimelineRow row;
    row.index = snapshot.index;
    row.timestamp = snapshot.timestamp;
    row.content = snapshot.content;
    row.type = snapshot.type;
    row.attachments = snapshot.attachments;
    row.id = snapshot.id;
    return row;
}

/// 视频"抽不出帧 / 尺寸读不出来"时那个**兜底盒**的本体尺寸在
/// `windows/AttachmentGeometry.h`（`videoFallbackBody`）——计划估高与实际兜底呈现共用那一份算式。

/// 附件区末尾那一行开关的字：收起时报**还有几项**——不说数目的话"展开更多"没个数。
QString attachmentMoreLabel(bool expanded, int hiddenCount)
{
    return expanded ? QStringLiteral("收起 ▴")
                    : QStringLiteral("展开更多（还有 %1 项）▾").arg(hiddenCount);
}

// 时间轴竖线是写死的浅灰（#E5E7EB），两套主题下都一样（实机截图核对过）。
constexpr const char *kTimelineLineColor = "#E5E7EB";

// 筛选按钮：**全部 + 四类**（记录/思考/决策/系统）。档位顺序、分类编号与名字都在
// windows/TimelineRows.h 的 kFilterKinds / timelineKindLabel 里（有测试），这里只做呈现。
//
// 之所以不让分类编号直接当按钮下标：系统是 0，而 0 会被当成"全部"——上一版"操作=0"
// 踩过同一个坑。kFilterKinds 是唯一的"下标 ↔ 分类"口径。
constexpr int kFilterButtonCount = kFilterKindCount;

/// 分类 → 该分类的**代表色**（筛选 tab 选中时的底色 + 时间轴圆点色，两处必须一致：
/// 颜色是分类的呈现，不是装饰）。
///
/// `kAllKinds`（"全部"）取主题蓝——它是"不筛"的中性档，不是某个分类，所以别的分类不能再
/// 用同一个蓝。这条线踩过两次，都记在这里：
///
/// 1. **记录一开始也用 `StatusBlue`**，与"全部"完全同一个色值（用户："跟全部重合了"）；
/// 2. 改成**紫罗兰 `#8B5CF6`** 之后又与"思考"的紫 `#7C3AED` 只差 **3.8° 色相**——
///    肉眼就是同一个颜色（用户："太近了"）。
///
/// 定色时不要凭感觉，量色相距离（`build/tools/pick_record_color.py` 就是干这个的）。
/// 各候选与已有三色的**最小**色相距离 / 白字对比度：
///
/// | 候选 | 最小色相距离 | 白字对比度 |
/// | --- | --- | --- |
/// | 青绿 `#14B8A6` | 13.3°（撞决策绿） | 2.49:1 |
/// | 靛 `#6366F1` | 21.5°（撞蓝与紫） | 4.47:1 |
/// | 粉 `#EC4899` | 68.2° | 3.53:1 |
/// | 玫红 `#F43F5E` | 87.6° | 3.67:1 |
/// | **橙 `#F97316`** | **122.5°** | 2.80:1 |
/// | 琥珀 `#F59E0B` | 122.4° | 2.15:1（白字发虚，不用） |
///
/// 取橙：区分度是第二名的 1.4 倍，与蓝正好互补，"记录"是量最大的一类，暖色也压得住。
/// 对比度 2.80:1 高于已经在用的决策绿（2.54:1），所以与整体口径一致。
///
/// 系统用 Gray500 而不是更浅的 Gray400：活动胶囊上是白字，Gray400 与白的对比度只有
/// ~2.5:1（实测读数会发虚），Gray500 是 4.8:1。它是低饱和中性色，靠饱和度与四个彩色分开。
QColor kindColor(int type)
{
    switch (type) {
    case TimelineKind::kRecord: return Theme::color(ThemeColor::Orange);      // 记录 #F97316
    case TimelineKind::kThought: return Theme::color(ThemeColor::Purple);     // 思考 #7C3AED
    case TimelineKind::kDecision: return Theme::color(ThemeColor::StatusGreen);// 决策 #10B981
    case TimelineKind::kSystem: return Theme::color(ThemeColor::Gray500);     // 系统 #6B7280
    default: return Theme::color(ThemeColor::StatusBlue);                     // 全部 #3B82F6
    }
}

QString formatTimestamp(qint64 epochSeconds)
{
    return QDateTime::fromSecsSinceEpoch(epochSeconds).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}





// 这里用描边路径画的图标（排序箭头、加号/减号、日期箭头）。
QPainterPath chevronUpPath()
{
    QPainterPath path;
    path.moveTo(6, 12);
    path.lineTo(12, 6);
    path.lineTo(18, 12);
    return path;
}

QPainterPath chevronDownPath()
{
    QPainterPath path;
    path.moveTo(6, 6);
    path.lineTo(12, 12);
    path.lineTo(18, 6);
    return path;
}

QPainterPath plusPath()
{
    QPainterPath path;
    path.moveTo(12, 5);
    path.lineTo(12, 19);
    path.moveTo(5, 12);
    path.lineTo(19, 12);
    return path;
}

QPainterPath minusPath()
{
    QPainterPath path;
    path.moveTo(5, 12);
    path.lineTo(19, 12);
    return path;
}

// 附件图标（kFolderIcon，与视频窗"打开所在目录"同一张：见 controls/SessionIcons.h 里那段）
// / 类型下拉 CustomComboBox 与快速记录窗共用（见 controls/CustomComboBox.h）
// 放大镜（搜索框左侧的路径，填充）
constexpr const char *kSearchIconPath =
    "M15.5,14H14.71L14.43,13.73C15.41,12.59 16,11.11 16,9.5C16,5.91 13.09,3 9.5,3C5.91,3 3,5.91 3,9.5"
    "C3,13.09 5.91,16 9.5,16C11.11,16 12.59,15.41 13.73,14.43L14,14.71V15.5L19,20.49L20.49,19L15.5,14Z";

/// 时间轴列：圆点 + 竖线（条目网格第 0 列的圆点与竖线）。
///
/// 竖线的落点按当前设计取值：竖线是宽=1 且外边距=11.5,28,0,0 的元素，
/// 对"固定宽 + 拉伸"的元素按居中摆放，于是它在 24 宽的列里落到 x≈17.5
/// （不是 11.5）——实机截图上竖线确实在圆点右侧而非圆心。这里照实现复刻。
class TimelineRail : public QWidget
{
public:
    TimelineRail(const QColor &dot, QWidget *parent)
        : QWidget(parent)
        , m_dot(dot)
    {
        setFixedWidth(kRailWidth);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        // 竖线：条目顶部 +28（圆点下方）到条目底部；行控件上边 = 卡片本体上边 - 6
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(kTimelineLineColor));
        painter.drawRect(QRectF(17.5, 28 + kShadowMargin, 1, height() - kShadowMargin - 28 - kShadowMargin));
        // 圆点：12x12 圆角 6，列内居中，距条目顶部 +16
        painter.setBrush(m_dot);
        painter.drawEllipse(QRectF((kRailWidth - 12) / 2.0, 16 + kShadowMargin, 12, 12));
    }

private:
    QColor m_dot;
};

/// 标题：文本控件（字号 24 粗体、最大宽 300、超出显示省略号）。
/// 其中"拉伸 + 最大宽"会让文本框固定 300 宽并在 365 宽的列里居中，
/// 文字在框内左对齐——所以这里宽度固定 300、文字左对齐并做省略。
class TimelineTitle : public QWidget
{
public:
    TimelineTitle(const QString &text, QWidget *parent)
        : QWidget(parent)
        , m_text(text)
    {
        setFixedWidth(300);
        Theme::onThemeChanged(this, [this]() { update(); });
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        QFont textFont = font();
        textFont.setPixelSize(24);
        textFont.setBold(true);
        painter.setFont(textFont);
        painter.setPen(Theme::color(ThemeColor::TextPrimary));
        const QString elided = QFontMetrics(textFont).elidedText(m_text, Qt::ElideRight, width());
        painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, elided);
    }

private:
    QString m_text;
};

/// 搜索框：输入卡样式（圆角 10、1px BorderColor、卡片底）+ 24 宽的
/// 放大镜图标列 + 无边框输入框（字号 14）。输入框没有占位文字，只有 ToolTip。
class TimelineSearchBox : public QWidget
{
public:
    TimelineSearchBox(QWidget *parent)
        : QWidget(parent)
    {
        setFixedSize(150, 32);
        // 搜索口径自票 11 起是"内容**或附件名**"（提示语跟着改，免得它还在说只搜内容）
        setToolTip(QStringLiteral("搜索内容或附件名"));
        m_edit = new QLineEdit(this);
        m_edit->setGeometry(24, 0, 150 - 24 - 8, 32);
        m_edit->setFrame(false);
        m_edit->setTextMargins(0, 0, 0, 0);
        m_edit->setStyleSheet(
            QStringLiteral("QLineEdit { background: transparent; border: none; color: %1;"
                           " font-size: 14px; }")
                .arg(Theme::current().textPrimary.name()));
        refreshIcon();
        Theme::onThemeChanged(this, [this]() {
            refreshIcon();
            update();
        });
    }

    QLineEdit *edit() const { return m_edit; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(Theme::color(ThemeColor::BorderColor), 1));
        painter.setBrush(Theme::color(ThemeColor::CardBackground));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        // 放大镜：16x16 居中于左侧 24 宽列（网格 Column 24）
        painter.drawPixmap(4, (height() - 16) / 2, m_icon);
    }

private:
    void refreshIcon()
    {
        m_icon = renderVectorIcon(QString::fromUtf8(kSearchIconPath),
                                  Theme::color(ThemeColor::TextTertiary), 16, devicePixelRatioF());
    }

    QLineEdit *m_edit = nullptr;
    QPixmap m_icon;
};


/// 40x32 的图标按钮（交互按钮 + 边框圆角 8 + HoverColor 底 + 16x16 描边图标）。
HoverScaleButton *iconButton(const QPainterPath &icon, const QString &tooltip, QWidget *parent)
{
    auto *button = new HoverScaleButton(parent);
    button->setFixedSize(40, 32);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(tooltip);
    button->setIconSize(QSize(16, 16));
    button->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: none;"
                                         " border-radius: 8px; }")
                              .arg(Theme::current().hoverColor.name()));
    setThemedStrokeIcon(button, icon, ThemeColor::TextSecondary, 16, 2.0);
    return button;
}

/// 纯色圆角文字按钮（这里各处写死的背景/文字色，含交互按钮的悬停放大）。
HoverScaleButton *textButton(const QString &text, int width, int height, int radius,
                             const QColor &background, const QColor &foreground, int fontSize,
                             QWidget *parent)
{
    auto *button = new HoverScaleButton(parent);
    button->setText(text);
    button->setFixedSize(width, height);
    button->setCursor(Qt::PointingHandCursor);
    button->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; color: %2;"
                                         " border: none; border-radius: %3px; font-size: %4px; }")
                              .arg(background.name(), foreground.name())
                              .arg(radius)
                              .arg(fontSize));
    return button;
}

/// 探针分段计时（`--debug-timeline-perf`）。`active` 为 false 时**不读时钟**——生产路径里
/// 每个分段只剩一次布尔判断。析构时把这一段加进目标累加器，所以用作用域把一段圈起来即可。
class PerfTimer
{
public:
    PerfTimer(bool active, qint64 &target)
        : m_target(target)
    {
        if (active) {
            m_clock.start();
        }
    }
    ~PerfTimer() { stop(); }

    void stop()
    {
        if (m_clock.isValid()) {
            m_target += m_clock.nsecsElapsed();
            m_clock.invalidate();
        }
    }

private:
    QElapsedTimer m_clock;
    qint64 &m_target;
};
} // namespace

int TimelineWindow::collapsedThumbnailLimit(const QWidget *rowContainer)
{
    // 卡片上**收起时最多显示几张缩略图**：三行、每行几张按卡片正文那一列的宽度算。
    // 卡片宽度跟着窗口（窗口可缩放），而"三行"是规格，所以按宽度折算张数，而不是写死一个数
    // （写死会在窄窗口下变成六行、把上限放跑）。宽度与 `buildEntryRow` 里那道加法同源：
    // 行 = [时间轴列 24][间距 3][卡片]，卡片自己还有 (内边距 16 + 阴影余量 6) 的一圈。
    //
    // 建卡那一刻布局可能还没跑（容器宽度是 0）：那时按**设计宽度**算——本窗是按当前设计
    // 550x660 固定尺寸设计的，两种宽度下"一行放得下几张"是同一个数（180+8 在 400 出头只放得下 2 张）。
    //
    // 它挂在这个类上（static）而不是文件局部：**探针问的是同一份算式**（`--card-attachments-probe`
    // 的期望值），两处各写一份，改一处另一处会静默分家。
    const int rowWidth = rowContainer != nullptr && rowContainer->width() > 0
                             ? rowContainer->width()
                             : kWindowWidth - 2 * kOuterMargin;
    const int innerWidth = rowWidth - kRailWidth - kRailGap - 2 * (kCardPadding + kShadowMargin);
    const int perRow = qMax(1, (innerWidth + kThumbGap) / (kThumbWidth + kThumbGap));
    return kAttachmentThumbRows * perRow;
}

TimelineWindow::TimelineWindow(const AppContext &context, const QString &goalId,
                               const QString &goalTitle, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_goalId(goalId)
    , m_goalTitle(goalTitle)
    // 应用级媒体缓存（P1-6）：所有时间线窗/快速记录窗共用同一份；最后一个窗口关掉时租约释放，
    // 缓存随之析构（`MediaCacheStore` 只持弱引用），所以关窗后内存仍会下降。
    , m_mediaCacheLease(context.mediaCaches->acquire())
    , m_videoThumbs(m_mediaCacheLease->videos)
    , m_imageThumbs(m_mediaCacheLease->images)
    , m_mediaFacts(m_mediaCacheLease->facts)
    // 录音会话拿窗口当**弹框的父窗**（不是 QObject 的 parent：那样会把成员析构两次，
    // 见 `windows/VoiceRecordSession.h`）。
    , m_voice(context, this)
{
    setWindowTitle(QStringLiteral("时间线"));
    // 显式声明为顶层窗：调用方可能把宿主窗口当 parent 传进来（如目标页右键"时间线"），
    // Qt 默认会把带父窗的 QWidget 当成父窗里的**子控件**嵌进去。声明后父窗只作 owner
    // （居中于父窗口的语义也靠它）。
    setWindowFlags(Qt::Window);
    // 宽/高是"整窗含边框"的尺寸；这里先按整窗给一个初值，
    // 首次上屏后再按真实边框厚度折算成客户区尺寸（见 showEvent）。
    resize(kWindowWidth, kWindowHeight);
    // 居中于父窗口：记下打开它的窗口，上屏时居中到它上面
    m_ownerWindow = parent != nullptr ? parent->window() : QApplication::activeWindow();

    // 数据变更与搜索都**去抖**：Watcher 每 1s 一拍，搜索每敲一个字符一次；20k 行重排一次
    // 约 100ms，连续触发必须合成一次。后台窗口只记脏，showEvent 再补跑。
    m_reloadTimer = new QTimer(this);
    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(150);
    connect(m_reloadTimer, &QTimer::timeout, this, &TimelineWindow::reload);
    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(200);
    connect(m_searchTimer, &QTimer::timeout, this, &TimelineWindow::rebuildList);

    buildUi();
    // 首屏取数前，列表区先有一句说明（标题 / 筛选已经能看见了，不再是一整窗空白）。
    m_loadingLabel = new QLabel(QStringLiteral("正在加载时间线…"), m_scroll->viewport());
    m_loadingLabel->setAlignment(Qt::AlignCenter);
    m_loadingLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_loadingLabel->setStyleSheet(
        QStringLiteral("color: %1; background: transparent; font-size: 14px;")
            .arg(Theme::current().textTertiary.name()));
    m_loadingLabel->hide();
    // 数据变更由 `m_context.watcher` 统一判定（goals.json / sessions.json / settings.json
    // 三个文件、mtime + size + 内容哈希，见 data/DataChange.h）——本窗口不再自己算指纹。
    // 打开期间别人写入（快速记录窗、计时落盘、早期实现、另一个实例）会在一个 tick 内
    // 触发 reload()，不必"关一次再开"。
    //
    // **只认 goals.json**：时间线只读它；sessions.json 变化（计时落盘）与 settings.json 变化
    // 不该让整条时间线重排。`notifyStale()`（换数据目录）会报全部被监视文件，所以那条路照旧。
    // 150ms 的单次定时器把连续 tick 合成一次；窗口不可见时只记脏，`showEvent` 再补。
    connect(m_context.watcher, &Watcher::dataChangedPaths, this,
            [this](const QVector<QString> &paths) {
                if (!anyPathChanged(paths, {m_context.goalsPath})) {
                    return;
                }
                if (m_probes != nullptr) {
                    m_probes->noteWatcherReload();
                }
                if (!isVisible()) {
                    m_reloadPending = true;
                    return;
                }
                m_reloadTimer->start();
            });

    // ---- 录音（票 09 / 票 12）----
    //
    // 录音器是**窗口的成员**（`m_voice`，见 `windows/VoiceRecordSession.h`）：两个入口
    // （添加面板 / 行内编辑卡）都拿它录，而"谁在录"只在会话里一处记着。行内编辑卡会被重建
    // （附件一变、数据变更 tick 一次都换一张新卡），录音器若住在卡片里，一次重建就把正录着的
    // 那一段弄丢了。
    //
    // 这里只接一件事：**录完的那一项落到哪一份待存列表上**——别的（谁的按钮变"停止"、已录时长、
    // 失败那句话与那次反馈、"点了保存但还在录"的补跑）都在会话里，快速记录窗用的是同一个类。
    m_voice.setFinishedHandler([this](voice_recording::EntryPoint point,
                                      const QString &relativePath) {
        if (!relativePath.isEmpty()) {
            attachRecordedVoice(point, relativePath);
        }
    });

    // 磁盘图片的小图在工作线程解（批量拖入不占 UI 线程）：回调用稳定 token 认项——
    // 结果回来时用户可能已经删掉前面几项，不能按下标回填。
    m_imageLoader = new AttachmentImageLoader(this);
    m_imageLoader->setCallbacks(
        [this](quint64 token, const QImage &preview) { applyPendingPreview(token, preview); },
        [this](quint64 token, const QString &path) { rejectPendingPreview(token, path); });
    // 保存也走工作线程：解原图 + PNG 编码不占 UI 线程；失败/取消时由这里回滚。
    m_saveJob = new AttachmentSaveJob(this);
    m_saveOverlay = new SaveProgressOverlay(this);

    // ---- 语音内联播放（票 10 / 票 04）----
    //
    // 那个**唯一**的播放模型住在 `AppContext`（决定票 07）：窗口只拿同一个指针、
    // 只订阅。真后端的工厂由 `main.cpp` 在启动时注入（ADR-0082：第一次真的要放某一条时
    // 才创建），所以这里不再建自己的模型，也不介入"别处正在响"——结构上只有一个实例。

    // 听写入口租约（ADR-0093）：窗口活着就 retain；最后一个窗口关掉时 release 立刻卸模型。
    dictation::Service::engine()->retain();

    // **首次取数不放在构造里**：构造里做完 `reload()` 再 `show()`，大时间线会让窗口在
    // 第一帧之前一直没东西可画（用户看到整窗空白，且时间随条目/图片数增长）。这里只标
    // 一个"待加载"，`showEvent()` 先让标题 / 筛选 / 背景上屏，再取数建行。
    m_initialLoadPending = true;
}

TimelineWindow::~TimelineWindow()
{
    // 从这条时间线打开的视频窗是**独立顶层窗**（owner 只用于居中），不归本窗所有：
    // 关时间线既不停播、也不删它——它自己关窗时才停播（`VideoPlayerWindow::closeEvent`）。
    // 这里只负责本窗自己起的语音播放（下面的 `stopIfOwner`）。
    //
    // 窗口关掉时把**还没落盘的录音**收拾掉（与"取消不留文件"同一件事）：数据目录里不该多出
    // 没人引用的 m4a。正在录的那一段由 `m_voice`（它内部的 `VoiceRecorder`）的析构负责收尾并
    // 删除（它会等一小会儿）——那一步在成员析构里，比这里晚，所以这里先发一枪"取消"。
    m_voice.cancel();
    if (m_imageLoader != nullptr) {
        m_imageLoader->cancelAll(); // 在途小图不必再解（结果也不会回填）
    }
    if (m_saveJob != nullptr) {
        m_saveJob->cancel(); // 工作线程会把这一次写出的图片删掉
    }
    m_savingAttachments = false;
    attachment_pipeline::discardPendingVoiceFiles(m_context.dataPath, m_pendingAttachments);
    attachment_pipeline::discardPendingVoiceFiles(m_context.dataPath,
                                                  m_edit.pendingAttachments());
    // 正在响的那一段也停下（**只停自己起的**）：应用级模型只有一份，关掉这扇窗不该把
    // 另一扇窗/独立视频窗正在放的东西停掉（决定票 07 第 4 条）。先停掉再拆，免得拆窗过程中
    // 还有一拍 `positionChanged` 打到正在拆的行上。
    if (m_context.playback != nullptr) {
        m_context.playback->stopIfOwner(&m_playbackOwner);
    }
    // 出听写入口租约；如果是最后一个窗口，模型当场还回去（ADR-0093）。
    dictation::Service::engine()->release();
}

void TimelineWindow::buildUi()
{
    // 外层留白 20，里面只有一个滚动区：标题/添加面板/筛选/条目一起滚（单个滚动区）
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(kOuterMargin, kOuterMargin, kOuterMargin, kOuterMargin);
    rootLayout->setSpacing(0);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_scroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, m_scroll));
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    // 内容列用 ScrollSurface（不透明页面底 + WA_OpaquePaintEvent），滚动时才走位块搬移
    auto *content = new ScrollSurface;
    content->setObjectName(QStringLiteral("timelineScrollContent"));
    auto *contentLayout = new QVBoxLayout(content);
    // 右边距 = 阴影余量：内容列右缘落在 501，各行再各自留 6 → 视觉右缘 495（按当前设计）；
    // 条目卡片行不留这 6，好让卡片控件（含阴影余量）铺到 501、本体正好落在 495。
    contentLayout->setContentsMargins(0, 0, kShadowMargin, kContentBottomGap);
    contentLayout->setSpacing(0);

    contentLayout->addSpacing(kHeaderTopGap);
    contentLayout->addWidget(buildHeaderRow(content));
    contentLayout->addSpacing(kHeaderBottomGap);
    contentLayout->addWidget(buildInputPanel(content));
    contentLayout->addWidget(buildFilterPanel(content));

    m_listContainer = new QWidget(content);
    Theme::setTransparentBackground(m_listContainer);
    m_listLayout = new QVBoxLayout(m_listContainer);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(kRowGap);
    // 宿主只负责键控复用与退役顺序：**筛掉的行只隐藏不退役**（`hideUnclaimed`）——
    // 切筛选（全部/想法/操作/问题）时同一批数据只是换个自己看，退役了切回来就得重建，
    // 那正是"切 tab 闪一下"。挂载/重排/窗口外的退役都由本窗口自己决定（ADR-0073）。
    m_rowHost.setLayout(m_listLayout);
    contentLayout->addWidget(m_listContainer);
    // 尾部留白**必须带非零 stretch 因子**（不能写裸 `addStretch()`）。
    //
    // 内容列的高度"只增不减"（ADR-0013 第 6 节：把下限钉在历史最高值），于是行很少的分类
    // （思考/决策/系统，或任何短列表）会拿到一块**远超可见行总高**的容器高度。`addStretch()`
    // 的 stretch 因子是 0，Qt 在没有非零 stretch 时会把多出来的空间分给**所有还能长大的项**
    // ——列表容器也是 Preferred，于是它与这条尾巴各分一半；容器再把这半份摊给自己的可见行，
    // 短记录卡被拉高、正文下面留一大片白（实测：两张短系统卡被撑到 1805px）。
    // 给了因子（`addStretch(1)`）之后，多余空间只落在尾巴上，容器与每一行都保持自己的高度，
    // 空白留在列表下方——正是 ADR-0013 说的"可以往下滚进空白"（`contentH`/滚动范围照旧钉住）。
    contentLayout->addStretch(1);

    m_scroll->setWidget(content);
    rootLayout->addWidget(m_scroll, 1);

    // 添加面板是在 `content` **还没挂进本窗口**时建的，那一次 `wireDictation()` 里的
    // `findChildren<QTextEdit*>()` 找不到它——听写按钮会一直停在构造时的"不可用"。
    // 挂进树之后补刷一次（编辑卡是运行中才建的，本来就在树里）。
    refreshDictationButtons();

    // **滚动更新按帧合并**（ADR-0079）：拖动滚动条时 `valueChanged` 一秒可能上百次，一次
    // `updateRowWindow()` 在 20k 行时要 8~11ms——逐次同步跑的话，滚动条自己的重绘也得排在
    // 后面，事件越积越多，手感就是"拖不动/不跟手"。这里只启一只 16ms 的单次定时器：这一帧
    // 内的多次滚动合成一次，回调直接读**当前**滚动位置（中间那些位置不必建行）。
    m_scrollTimer = new QTimer(this);
    m_scrollTimer->setSingleShot(true);
    m_scrollTimer->setTimerType(Qt::PreciseTimer);
    m_scrollTimer->setInterval(kScrollUpdateCoalesceMs);
    connect(m_scrollTimer, &QTimer::timeout, this, [this]() {
        m_scrollUpdatePending = false;
        updateRowWindow();
    });

    // **滚动 → 只建新进视口的那几行**（架构审查候选 2）：窗口外的行收起来、由上下空档占住
    // 它们的高度，总高不变（算术在 `windows/RowWindow.h`，有测试）。长列表因此只在打开与滚动时
    // 建"看得见的那几行"，而不是整条时间线。
    connect(m_scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        if (windowsRows()) {
            scheduleScrollUpdate();
        }
    });

    updateFilterStyles();
    updateSortIcon();
    // 筛选项激活色里含语义蓝（与浅色主题强调色同值），靠"按值替换"分不清，
    // 换主题时直接按新主题重建一次样式表（资源重新求值）。
    Theme::onThemeChanged(this, [this]() { updateFilterStyles(); });
}

QWidget *TimelineWindow::buildHeaderRow(QWidget *parent)
{
    auto *header = new QWidget(parent);
    header->setFixedHeight(kHeaderHeight);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, kShadowMargin, 0);
    headerLayout->setSpacing(0);

    // 标题：365 宽的列里放 300 宽的文本框并居中（拉伸 + 最大宽=300 的效果）
    auto *titleSlot = new QWidget(header);
    Theme::setTransparentBackground(titleSlot);
    auto *titleSlotLayout = new QHBoxLayout(titleSlot);
    titleSlotLayout->setContentsMargins(0, 0, 0, 0);
    titleSlotLayout->setSpacing(0);
    titleSlotLayout->addStretch();
    m_titleLabel = new TimelineTitle(m_goalTitle, titleSlot);
    titleSlotLayout->addWidget(m_titleLabel);
    titleSlotLayout->addStretch();
    headerLayout->addWidget(titleSlot, 1);

    headerLayout->addSpacing(20); // 按钮组布局外边距 20,0,0,0
    m_sortButton = iconButton(chevronUpPath(), QStringLiteral("倒序"), header);
    connect(m_sortButton, &QPushButton::clicked, this, &TimelineWindow::toggleSort);
    headerLayout->addWidget(m_sortButton);
    headerLayout->addSpacing(10); // 添加按钮外边距 10,0,0,0
    m_addButton = iconButton(plusPath(), QStringLiteral("添加"), header);
    connect(m_addButton, &QPushButton::clicked, this, &TimelineWindow::toggleInputPanel);
    headerLayout->addWidget(m_addButton);
    return header;
}

QWidget *TimelineWindow::buildInputPanel(QWidget *parent)
{
    const Theme &theme = Theme::current();

    m_inputPanel = new QWidget(parent);
    Theme::setTransparentBackground(m_inputPanel);
    auto *panelLayout = new QVBoxLayout(m_inputPanel);
    panelLayout->setContentsMargins(kFilterLeftGap, 0, kShadowMargin, kHeaderBottomGap);
    panelLayout->setSpacing(0);

    // 输入卡样式：圆角 10、1px BorderColor、卡片底（另有 4% 阴影，
    // 这里不画：Qt 的阴影要占布局余量，而这块卡片的尺寸/位置按版式精确对齐更要紧）
    auto *card = new QFrame(m_inputPanel);
    card->setObjectName(QStringLiteral("timelineInputCard"));
    card->setStyleSheet(QStringLiteral(
        "QFrame#timelineInputCard { background-color: %1; border: 1px solid %2;"
        " border-radius: 10px; }")
                            .arg(theme.cardBackground.name(), theme.borderColor.name()));
    auto *cardLayout = new QVBoxLayout(card);
    // 1px 描边占掉的内边距（QSS 的 border 不会自动缩进布局）
    cardLayout->setContentsMargins(1, 1, 1, 1);
    cardLayout->setSpacing(0);

    // 输入框：MinHeight 48、Padding 16、FontSize 14，随内容长高
    m_inputEdit = new TimelineTextEdit(
        [this](const QList<QImage> &images) {
            // 粘贴/拖入的图片：与"挑图片"走同一条待存管道（顺序也接在末尾）
            attachToList(pendingImages(images), m_pendingAttachments, false);
        },
        card);
    // 拖进来的**文件**（图片 / 视频 / 其它文件，含文件夹）走这里（票 07）：与"添加附件"按钮
    // 同一条尾（`addPendingFiles`），所以"拖"与"挑"的归类、拦截与反馈不可能分家。
    m_inputEdit->setFileSink([this](const QStringList &files) { addPendingFiles(files); });
    m_inputEdit->setSaveHandler([this]() { saveNewEntry(); });
    m_inputEdit->setEscapeHandler([this]() {
        // Esc 先取消听写（面板不关）；没在听写才收起添加面板。
        if (m_dictation && m_dictation->isBusy()) {
            m_dictation->cancel();
            return;
        }
        toggleInputPanel();
    });
    m_inputEdit->setEnterSaves(false); // Enter 换行：Enter 换行，保存用按钮
    m_inputEdit->setPlaceholderText(QStringLiteral("记录一些想法或者感受吧"));
    // 这里**不要**写 color：QSS 一旦给了 color，Qt 会把占位文字按"该色 + 50% 透明度"
    // 绘制（实测 #111827@50%），比 TextTertiary #6B7280 淡约 20% 且改调色板无效。
    // 正文色由应用调色板的 QPalette::Text（= textPrimary）提供，与原来一致。
    m_inputEdit->setStyleSheet(QStringLiteral(
        "QTextEdit { background: transparent; font-size: 14px; padding: 16px;"
        " border: none; }"));
    m_inputEdit->setAutoGrow(48, 32, kInputTextMaxHeight);
    // 听写按钮已经在底排正中（下方那行），框内那颗让位、操作带收回。
    m_inputEdit->setDictationButtonExternal(true);
    cardLayout->addWidget(m_inputEdit);
    wireDictation(m_inputEdit);

    // **整张卡**都是接收面（票 07 的扩张）：文本框只占卡片顶部那 48–50 像素，拖到预览区、
    // 按钮行或卡片留白上从前什么都不发生（用户报"区域太窄"）。落点与文本框那两条 sink
    // **完全一样**，所以"拖在框里"与"拖在卡上"归的是同一类、说的是同一句话。
    // （用户明确不要虚线高亮，见 `controls/AttachmentDropTarget.h` 里那段"明确不做"。）
    attachment_drop_target::install(
        card, [this](const QStringList &files) { addPendingFiles(files); },
        [this](const QList<QImage> &images) {
            attachToList(pendingImages(images), m_pendingAttachments, false);
        });

    // 待存附件的排布（图片/视频缩略图排 + 语音播放条 + 其它文件行）：**与快速记录窗同一个控件**
    // （`controls/AttachmentPreviewArea.h`，票 12）——"排布与时间线添加面板一致"因此靠的是只有
    // 一份实现，而不是两处各自照着摆。版式上两窗只差缩略图上限与底色（版式里真实存在的
    // 差异，见 README 的"共用同一套件"），排布本身没有参数。
    m_inputPreview = new AttachmentPreviewArea(m_context, card);
    m_inputPreview->setAsyncThumbnailProvider(m_videoThumbs.asyncProvider());
    m_inputPreview->setVoicePlayback(&playback());
    m_inputPreview->setPlaybackOwner(playbackOwner());
    // 待存区里那几条语音播放条要时长时也问同一份容器头备忘（候选 4）。
    m_inputPreview->setMediaFacts(&m_mediaFacts);
    // "点开一项"不走这里的手回调：那是**附件区组装模块的默认**（图片进查看器、视频进播放窗，
    // 三处逐字同一份实现，见 `controls/AttachmentAreaView.h` 的 `openEntry`）。
    m_inputPreview->setRemoveHandler([this](const QString &key) {
        // key = 待存项的稳定身份（候选 05b）：列表里可能有内容相同的两项，按值删会多删；
        // 按旧下标又会随插入 / 删除移位。`removePendingFromPanel` 现场换回当前下标。
        removePendingFromPanel(key);
    });
    cardLayout->addWidget(m_inputPreview);

    // 底部行：类型 / 添加附件 / 录音 | 听写（**整行正中**） | 取消 / 保存
    // （网格外边距 16,8,16,16）。听写按钮与录音图标已互换：听写=麦克风、录音=波形。
    auto *bottomRow = new QWidget(card);
    Theme::setTransparentBackground(bottomRow);
    auto *bottomGrid = new QGridLayout(bottomRow);
    bottomGrid->setContentsMargins(kPad16, kInputGap, kPad16, kPad16);
    bottomGrid->setHorizontalSpacing(0);
    bottomGrid->setVerticalSpacing(0);

    auto *leftGroup = new QWidget(bottomRow);
    Theme::setTransparentBackground(leftGroup);
    auto *leftLayout = new QHBoxLayout(leftGroup);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);

    // 字号要在构造前定好：CustomComboBox 的框内文字/弹出菜单字号取自控件自身 font()
    QFont comboFont = font();
    comboFont.setPixelSize(12);
    leftGroup->setFont(comboFont);
    m_typeCombo = new CustomComboBox(leftGroup);
    // 选项文字与"下标 → 分类编号"都来自同一份（controls/CustomComboBox.h）：
    // 只有用户能写的三类，**没有"系统"**——系统条目由核心自动写（计时记录、目标状态镜像），
    // 不该由用户手工挑。两窗必须完全一致，所以文字也不在调用点各写一遍。
    m_typeCombo->addItems(timelineComboLabels());
    m_typeCombo->setFixedSize(70, 36);
    m_typeCombo->setCursor(Qt::PointingHandCursor);
    leftLayout->addWidget(m_typeCombo);
    leftLayout->addSpacing(kRowSpacing);

    auto *addAttachmentButton = new HoverScaleButton(leftGroup);
    addAttachmentButton->setFixedSize(36, 36);
    addAttachmentButton->setCursor(Qt::PointingHandCursor);
    addAttachmentButton->setToolTip(QStringLiteral("添加附件（图片 / 视频 / 其它文件）"));
    addAttachmentButton->setIconSize(QSize(16, 16));
    addAttachmentButton->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: none;"
                                                      " border-radius: 8px; }")
                                           .arg(theme.hoverColor.name()));
    setThemedIcon(addAttachmentButton, QString::fromUtf8(session_icons::kFolderIcon),
                  ThemeColor::TextSecondary, 16);
    connect(addAttachmentButton, &QPushButton::clicked, this, [this]() {
        addPendingFiles(pickAttachmentFiles());
    });
    leftLayout->addWidget(addAttachmentButton);
    leftLayout->addSpacing(kRowSpacing);

    // 录音（票 09 / 需求第 6 条）：一颗圆形**波形**图标按钮——录着时图标变红（不换图标、
    // 不显示时长、也没有取消按钮）。它登记进**窗口的录音会话**（谁在录、失败那句话都在那边）。
    auto *inputVoiceBar = new VoiceRecordBar(leftGroup);
    inputVoiceBar->setProperty("jiweiVoiceTarget",
                               QString::fromLatin1(voice_recording::entryPointName(
                                   voice_recording::EntryPoint::Input)));
    inputVoiceBar->setHandlers(
        [this]() { m_voice.start(voice_recording::EntryPoint::Input); },
        [this]() { m_voice.stop(); });
    m_voice.registerBar(inputVoiceBar, voice_recording::EntryPoint::Input);
    leftLayout->addWidget(inputVoiceBar);

    // 听写（票 03）：整行正中，与录音同一排。空结果/失败的提示是**按钮上方的覆盖层**，
    // 不占这一行的布局（用户报过提示一长就把底排往右撑）。
    auto *centerGroup = new QWidget(bottomRow);
    Theme::setTransparentBackground(centerGroup);
    auto *centerLayout = new QHBoxLayout(centerGroup);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(0);
    auto *inputDictationButton = new DictationButton(centerGroup);
    inputDictationButton->setDiameter(40); // 同行按钮 36：听写稍微大一点
    inputDictationButton->setState(DictationButton::State::Unavailable,
                                   QStringLiteral("语音听写不可用"));
    inputDictationButton->setHandlers([this]() { startDictation(m_inputEdit); },
                                      [this]() { stopDictation(); });
    centerLayout->addWidget(inputDictationButton);
    m_inputDictationButton = inputDictationButton;
    m_inputHint = new FloatingHint(card); // 父级是整张卡：能盖住按钮上方

    auto *rightGroup = new QWidget(bottomRow);
    Theme::setTransparentBackground(rightGroup);
    auto *rightLayout = new QHBoxLayout(rightGroup);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);

    auto *cancelButton = textButton(QStringLiteral("取消"), kActionButtonWidth, kActionButtonHeight,
                                    kActionRadius, theme.hoverColor, theme.textSecondary,
                                    kButtonFontSize, rightGroup);
    connect(cancelButton, &QPushButton::clicked, this, &TimelineWindow::toggleInputPanel);
    rightLayout->addWidget(cancelButton);
    rightLayout->addSpacing(kRowSpacing); // 取消时间线按钮外边距 0,0,8,0

    auto *saveButton = textButton(QStringLiteral("保存"), kActionButtonWidth, kActionButtonHeight,
                                  kActionRadius, Theme::color(ThemeColor::StatusGreen), Qt::white,
                                  kButtonFontSize, rightGroup);
    connect(saveButton, &QPushButton::clicked, this, &TimelineWindow::saveNewEntry);
    rightLayout->addWidget(saveButton);

    // 左右两组**同宽**、两侧等分弹性空间：中间那颗因此落在整行的正中心（不是两堆按钮的缝里）。
    bottomGrid->addWidget(leftGroup, 0, 0, Qt::AlignLeft | Qt::AlignVCenter);
    bottomGrid->addWidget(centerGroup, 0, 1, Qt::AlignCenter);
    bottomGrid->addWidget(rightGroup, 0, 2, Qt::AlignRight | Qt::AlignVCenter);
    const int sideWidth = qMax(leftGroup->sizeHint().width(), rightGroup->sizeHint().width());
    bottomGrid->setColumnMinimumWidth(0, sideWidth);
    bottomGrid->setColumnMinimumWidth(2, sideWidth);
    bottomGrid->setColumnStretch(0, 1);
    bottomGrid->setColumnStretch(2, 1);

    cardLayout->addWidget(bottomRow);
    panelLayout->addWidget(card);
    m_inputPanel->setVisible(false);
    return m_inputPanel;
}

QWidget *TimelineWindow::buildFilterPanel(QWidget *parent)
{
    const Theme &theme = Theme::current();

    auto *panel = new QWidget(parent);
    Theme::setTransparentBackground(panel);
    auto *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(kFilterLeftGap, 0, kShadowMargin, kFilterBottomGap);
    panelLayout->setSpacing(0);

    // 第一行：类型筛选（4 个 60x32）+ 搜索框（150x32，右对齐）
    auto *filterRow = new QWidget(panel);
    Theme::setTransparentBackground(filterRow);
    filterRow->setFixedHeight(kFilterRowHeight);
    auto *filterLayout = new QHBoxLayout(filterRow);
    filterLayout->setContentsMargins(0, 0, 0, 0);
    filterLayout->setSpacing(0);

    // 五档：全部 + 四类。文字与档位编号都取自 TimelineRows.h 那一份口径，
    // 这里不再各写一遍字面量（否则"tab 叫什么"与"下拉叫什么"会各改各的）。
    for (int i = 0; i < kFilterButtonCount; ++i) {
        auto *button = new HoverScaleButton(filterRow);
        button->setText(timelineKindLabel(kFilterKinds[i]));
        // 宽度 52（原 60）：多了一档之后，five 档 × 60 会把这一行顶出内容列。
        // 实测可用宽 = 内容列 506 - 左内缩 12 - 右内缩 6 = 488；
        // 5×52 + 4×9(间隙) + 搜索框 150 + 重置 45 + 行距 10 = 486，留 2px 余量。
        button->setFixedSize(52, kFilterRowHeight);
        button->setCursor(Qt::PointingHandCursor);
        // 与计时页"计时/倒计时"、番茄钟页"专注/休息"同一档文字样式（见 chipLabelFont）
        button->setFont(chipLabelFont(button->font()));
        connect(button, &QPushButton::clicked, this, [this, value = kFilterKinds[i]]() {
            m_filterType = value;
            updateFilterStyles();
            rebuildList();
        });
        m_filterButtons[i] = button;
        if (i > 0) {
            filterLayout->addSpacing(9); // 各筛选按钮外边距 10,0,0,0（多一档后收到 9）
        }
        filterLayout->addWidget(button);
    }
    filterLayout->addStretch();

    auto *searchBox = new TimelineSearchBox(filterRow);
    m_searchEdit = searchBox->edit();
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_search = text;
        // 每敲一个字符重建一次在 20k 行上是 ~100ms 级；等用户停 200ms 再重排。
        m_searchTimer->start();
    });
    filterLayout->addWidget(searchBox);
    panelLayout->addWidget(filterRow);
    panelLayout->addSpacing(kDateRowGap);

    // 第二行：时间段：起止日期选择器 + 重置
    auto *dateRow = new QWidget(panel);
    Theme::setTransparentBackground(dateRow);
    dateRow->setFixedHeight(kDatePickerHeight);
    auto *dateLayout = new QHBoxLayout(dateRow);
    dateLayout->setContentsMargins(0, 0, 0, 0);
    dateLayout->setSpacing(0);

    auto *dateLabel = new QLabel(QStringLiteral("时间段："), dateRow);
    dateLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 14px; border: none;"
                                            " background: transparent;")
                                 .arg(theme.secondaryText.name()));
    dateLayout->addWidget(dateLabel);
    dateLayout->addSpacing(8); // 文本控件外边距 0,0,8,0

    const auto addPicker = [&](const QString &tooltip) {
        auto *picker = new CalendarDatePicker(dateRow);
        picker->setFixedSize(120, kDatePickerHeight);
        picker->setToolTip(tooltip);
        connect(picker, &CalendarDatePicker::dateChanged, this, [this](const QDate &) {
            m_startDate = m_startPicker->selectedDate();
            m_endDate = m_endPicker->selectedDate();
            rebuildList();
        });
        dateLayout->addWidget(picker);
        return picker;
    };
    m_startPicker = addPicker(QStringLiteral("开始日期"));

    // 中间列固定 20 宽，"至"居中
    auto *toLabel = new QLabel(QStringLiteral("至"), dateRow);
    toLabel->setFixedWidth(20);
    toLabel->setAlignment(Qt::AlignCenter);
    toLabel->setStyleSheet(dateLabel->styleSheet());
    dateLayout->addWidget(toLabel);

    m_endPicker = addPicker(QStringLiteral("结束日期"));
    dateLayout->addSpacing(10); // 清除日期筛选按钮外边距 10,0,0,0

    auto *resetButton = new HoverScaleButton(dateRow);
    m_resetButton = resetButton;
    resetButton->setText(QStringLiteral("重置"));
    resetButton->setFixedSize(45, 32);
    resetButton->setCursor(Qt::PointingHandCursor);
    // 与筛选按钮同一档文字样式（两者是同一行的同类小胶囊，观感必须一致）
    resetButton->setFont(chipLabelFont(resetButton->font()));
    resetButton->setStyleSheet(chipLabelStyleSheet(theme.secondaryBackground, theme.textSecondary, 8));
    connect(resetButton, &QPushButton::clicked, this, [this]() {
        m_startPicker->clear();
        m_endPicker->clear();
        m_startDate = QDate();
        m_endDate = QDate();
        rebuildList();
    });
    dateLayout->addWidget(resetButton);
    dateLayout->addStretch();

    panelLayout->addWidget(dateRow);
    return panel;
}

void TimelineWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // 设置暗色标题栏（重复调用由 Theme::registerThemeWindow 内部幂等处理）
    Theme::registerThemeWindow(this);
    // Window.宽/高是"整窗含可见边框"的尺寸，而 QWidget::resize 设的是客户区。
    // 客户区 = 整窗 - 边框与标题栏；边框厚度按系统度量算（Qt 的 frameGeometry() 在 Windows
    // 上不可靠：实测它报左右边框为 0，而真实值是 SM_CXSIZEFRAME + SM_CXPADDEDBORDER）。
    //   左右：2 * (SM_CXSIZEFRAME + SM_CXPADDEDBORDER)
    //   上下：SM_CYCAPTION + (SM_CXSIZEFRAME + SM_CXPADDEDBORDER)
    // 200% DPI 下这两个值分别是 13 / 29 逻辑像素，与参考截图实测完全一致（客户区 537x631）。
    if (!m_frameAdjusted) {
        m_frameAdjusted = true;
        const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
        const int frameX = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
        const int clientWidth = kWindowWidth - qRound(2.0 * frameX / dpr);
        const int clientHeight =
            kWindowHeight - qRound((GetSystemMetrics(SM_CYCAPTION) + frameX) / dpr);
        resize(clientWidth, clientHeight);
        // 居中于父窗口：居中到打开它的窗口上
        if (m_ownerWindow != nullptr && m_ownerWindow != this && m_ownerWindow->isVisible()) {
            const QRect owner = m_ownerWindow->frameGeometry();
            const QSize frame = frameGeometry().size();
            move(owner.center() - QPoint(frame.width() / 2, frame.height() / 2));
        }
    }
    // 首次打开：先让这一帧（标题 / 筛选 / 背景）真的画出来，再取数。
    // 16ms 是"一帧"的量级；它保证重活不会抢在首帧前面，用户不会先看到整窗空白。
    if (m_initialLoadPending) {
        m_initialLoadPending = false;
        if (m_loadingLabel != nullptr && m_scroll != nullptr) {
            m_loadingLabel->setGeometry(m_scroll->viewport()->rect());
            m_loadingLabel->show();
            m_loadingLabel->raise();
        }
        QTimer::singleShot(16, this, [this]() { reload(); });
    }
    // 后台期间 goals.json 变过：现在上屏了再补一次（不在隐藏时白重排）。
    if (m_reloadPending) {
        m_reloadPending = false;
        m_reloadTimer->start(0);
    }
}

void TimelineWindow::closeEvent(QCloseEvent *event)
{
    if (m_savingAttachments) {
        // 点了保存又点关闭：把"关"记下来，等后台准备 + 写记录那一拍回来再关。
        // 不能在这里取消任务——用户已经明确保存了，静默丢掉比稍等一下更坏。
        m_closeAfterSave = true;
        event->ignore();
        return;
    }
    QWidget::closeEvent(event);
}

bool TimelineWindow::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
    // 暗色主题下新窗口上屏第一帧的白闪（见 Theme::eraseWindowBackgroundWithTheme）
    if (type == QByteArrayLiteral("windows_generic_MSG")
        && eraseWindowBackgroundWithTheme(message, result)) {
        return true;
    }
    return QWidget::nativeEvent(type, message, result);
}

void TimelineWindow::reload()
{
    // 任何一条 reload（首屏延迟那次 / 数据变更 / 探针直接调）都算"首屏取数已经发生"。
    m_initialLoadPending = false;
    if (m_reloadTimer != nullptr) {
        m_reloadTimer->stop();
    }
    m_reloadPending = false;
    if (m_probes != nullptr) {
        m_probes->noteReload();
    }
    // 这里**不**清编辑态：`reload()` 也会被数据变更监视器调用（编辑期间别处写了盘就会来一次），
    // 那一次不该把用户正在编辑的那张卡拆掉。退出编辑由 `saveEdit()` / `cancelEdit()` 显式做，
    // 它们会走编辑会话的同一个 `end()` 再 `reload()`。
    loadRows();
    // 编辑期间那一行被别处删掉了（例如核心清理/另一个入口删除）：编辑已经没有对象可落，
    // 直接退出编辑态，免得停在一张没有对应记录的编辑卡上。**记录还在时也要重绑下标**：
    // 上面删一条会让后面的行整体前移，只判断"还在"会让编辑卡按旧下标绑到另一条记录上。
    const EditSession::EndResult endedByReload = m_edit.rebindAfterReload(m_rows);
    if (endedByReload.ended) {
        retireEditingPooledRow();
    }
    // 正在响的那一条**还在数据里吗**（票 10）：这一条记录被删掉 / 被改成别的附件之后，
    // 声音不该还响着——那时界面上已经找不到它的播放条了（"在响的是谁"与"看得见的那一条"
    // 必须一致）。
    keepPlayingOnlyIfStillReferenced();
    rebuildList();
    // 首屏那句"正在加载时间线…"留到这一轮真正结束再撤：取数/建计划期间不是空白，
    // 新行已经在冻结重绘的那一轮里摆好，这里一撤就接着画内容。
    if (m_loadingLabel != nullptr) {
        m_loadingLabel->hide();
    }
}

void TimelineWindow::keepPlayingOnlyIfStillReferenced()
{
    if (playback().currentId().isEmpty()) {
        return;
    }
    // 判据：**此刻界面上/待存列表里**还有没有解析到同一个绝对位置的语音。三处都要看：
    //   1. 落盘的记录（`m_rows`）；
    //   2. 添加面板的待存项——**刚录完还没保存**的那一段正在放时，数据变更 tick 会来一次
    //      `reload()`；只看 `m_rows` 的话那一段会被当成"没人引用了"而停下（用户听到的是
    //      "录完一听就断了"）；
    //   3. 行内编辑卡的待存项，同上。
    // 按绝对位置比（不是按相对路径），因为模型的 id 就是绝对位置（组装模块交给播放条的那条路径）。
    // **只有 owner 窗有权判**：应用级模型只有一份，时间线 reload 不该把独立视频窗里的视频停掉。
    playback().dropIfNotIn(&m_playbackOwner, [this](const QString &id) {
        for (const TimelineRow &row : std::as_const(m_rows)) {
            for (const TimelineAttachment &attachment : row.attachments) {
                if (isVoicePlaybackKind(attachment.kind)
                    && attachment_store::attachmentFullPath(m_context.dataPath, attachment.path)
                           == id) {
                    return true;
                }
            }
        }
        const QList<PendingAttachment> *pendingLists[] = {
            &m_pendingAttachments, &m_edit.pendingAttachments()};
        for (const QList<PendingAttachment> *pending : pendingLists) {
            for (const PendingAttachment &item : *pending) {
                if (isVoicePlaybackKind(item.kind)
                    && attachment_store::attachmentFullPath(m_context.dataPath, item.path) == id) {
                    return true;
                }
            }
        }
        return false;
    });
}

int TimelineWindow::loadRows()
{
    if (m_probes != nullptr) {
        m_probes->noteLoadRows();
    }
    m_rows.clear();
    m_rowCheapDigests.clear();

    // 取数拆四段（只服务 `--debug-timeline-perf`；生产里每段只剩一次 if）：
    // goals.json 解析 / 借用视图查询 / FFI 行批次 / Qt 值转换。
    PerfTimer goalsTimer(m_perf.active, m_perf.loadGoalsNs);
    jiwei::GoalsGuard goals = m_context.goals->openForWrite();
    goalsTimer.stop();
    if (goals.isNull()) {
        return 0;
    }

    PerfTimer queryTimer(m_perf.active, m_perf.timelineQueryNs);
    jiwei_timeline_handle *timeline =
        jiwei_timeline_query(goals.get(), m_goalId.toUtf8().constData());
    queryTimer.stop();
    if (timeline == nullptr) {
        return 0;
    }
    // 时间线句柄也走统一守卫（不再手写 jiwei_timeline_free）。**必须先于 goals 释放**：
    // 它借用 goals 里那个目标的 timeline（寿命约定见 jiwei_ffi.h / ADR-0075）。
    HandleGuard<jiwei_timeline_free> timelineGuard(timeline);

    QVector<const jiwei_timeline_row_t *> rows;
    QVector<const char *> attachmentRows;
    {
        PerfTimer rowsTimer(m_perf.active, m_perf.timelineRowsNs);
        // 条目行一次取回整批（此前是每行 4 条字段 getter + 逐张图片一条 getter）
        const int count = qMax(0, jiwei_timeline_rows(timelineGuard.get(), nullptr, 0));
        if (count > 0) {
            rows.resize(count);
            jiwei_timeline_rows(timelineGuard.get(), rows.data(), count);
            // 附件列也一次取回：每行的编码文本在句柄里只编码一次，这里拿到的
            // `const char *` 是**借用指针**（生命周期 = 句柄），不 free。
            const int attachmentCount =
                qMax(0, jiwei_timeline_attachment_rows(timelineGuard.get(), nullptr, 0));
            if (attachmentCount > 0) {
                attachmentRows.resize(attachmentCount);
                jiwei_timeline_attachment_rows(timelineGuard.get(), attachmentRows.data(),
                                               attachmentCount);
            }
        }
    }

    PerfTimer qtTimer(m_perf.active, m_perf.qtRowsNs);
    m_rows.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const jiwei_timeline_row_t *source = rows.at(i);
        if (source == nullptr) {
            continue;
        }
        TimelineRow row;
        row.index = source->index;
        row.timestamp = source->timestamp;
        row.type = source->entry_type;
        // content 是借用视图（所有权在目标句柄），只读、不释放；长度单独给
        row.content = source->content != nullptr
                          ? QString::fromUtf8(source->content, source->content_len)
                          : QString();
        row.id = source->id != nullptr ? QString::fromUtf8(source->id, source->id_len)
                                       : QString();
        // 附件：整列一次取回（每项 `类别号,路径`，与 jiwei_timeline_add 同一约定）。
        // **整份收下**（不只图片）：界面只用图片，别的类别要原样带回去——
        // 编辑一条记录不该把它身上别的附件悄悄删掉。
        const char *attachmentText = i < attachmentRows.size() ? attachmentRows.at(i) : nullptr;
        row.attachments = timelineAttachmentsFromText(
            attachmentText != nullptr ? QString::fromUtf8(attachmentText) : QString());
        m_rows.append(row);
    }
    // 摘要与 `m_rows` 对齐；这里只放 0（没算过），第一次建计划时再按行算。
    m_rowCheapDigests.resize(m_rows.size());
    qtTimer.stop();
    return m_rows.size();
}







void TimelineWindow::rebuildList()
{
    // 任何一次重建都消费掉挂起的搜索：重建读的是当前的 `m_search`，再补一次只是白重排。
    if (m_searchTimer != nullptr) {
        m_searchTimer->stop();
    }
    // **重建不可重入**。逐行增量更新的账（`m_pool` 按主键 → 控件）只有在一轮
    // `beginRound()` → `claim()` → `hideUnclaimed()` 完整跑完时才是自洽的：重建期间**再进一次**（卡片自己的信号触发 rebuild 的路径：
    // 缩略图 ×、贴图、排序、编辑态切换）会让内层那一轮把外层刚建好的行退役掉。所以重入时
    // 只记一个待办并立刻返回，这一轮跑完后再补一次（待办用的编辑会话与数据都更新）。
    // 用 0ms 单次定时器而不是在这轮末尾直接再调：嵌套那一层此刻仍在调用栈上，同拍再进还会踩同一条。
    if (m_rebuildDepth > 0) {
        if (m_probes != nullptr) {
            m_probes->noteRebuildReentry();
        }
        if (!m_rebuildPending) {
            m_rebuildPending = true;
            QTimer::singleShot(0, this, [this]() {
                m_rebuildPending = false;
                rebuildList();
            });
        }
        return;
    }
    ++m_rebuildDepth;
    {
        struct RebuildDepthGuard
        {
            int &depth;
            ~RebuildDepthGuard() { --depth; }
        } guard{m_rebuildDepth};

        // 停绘范围与目标页对齐：真正在切换时被重画的是**滚动区视口**（实测 viewportPaints 为 1、
        // 行与顶层窗口都是 0），所以冻结提到滚动区上，视口在整轮重建期间一次都不画。
        if (m_scroll != nullptr) {
            m_scroll->setUpdatesEnabled(false);
        }
        // `m_editTextEdit` 只在**编辑卡这一轮真的被换掉**时才失效（那时 `buildCardBody()` 会
        // 重新赋值）。这里不能无条件清空：编辑卡里的附件一变（点"添加附件"、点缩略图上的 ✕）
        // 就会走 `rebuildList()`，而那一轮编辑卡是**复用**的、不会再建一次——指针清掉就没人
        // 赋回来，随后 `saveEdit()` 在 `m_editTextEdit == nullptr` 处**静默返回**，用户改了半天的
        // 内容连同刚选的图片一起丢掉。实测判据：`--debug-timeline-edit-probe save-edit-image`
        // 里 `editTextAfterImage=<null>`、点保存后 `editingRow` 仍是编辑中。
        //
        // 判据只看**布局里还在不在**：被换掉的卡由 `retireNow()` 立即摘出布局，所以"不在布局里"
        // 就等于"这张编辑卡已经不是当前这一张"。
        if (!layoutHoldsEditCard()) {
            m_editTextEdit = nullptr;
        }
        if (m_probes != nullptr) {
            m_probes->noteRebuildBegin();
        }
        buildRows();
        // 内容列**只增不减**：切换筛选时把内容控件的高度下限钉在历史最高值（ADR-0013 第 6 节）。
        //
        // 下限还要**同时**满足这一轮 `contentLayout` 的最小高度。只钉"历史最高"是不够的：
        // 新内容（例如编辑卡里多出来的一排缩略图）可能比历史最高还高，那时内容控件仍旧偏矮，
        // 差额会被下游布局按比例压掉——实测 `contentLayout` 需要 1263 而 content 只有 1245，
        // 缺的 18px 全落在列表容器上，卡片被压扁、缩略图与按钮行叠在一起。
        if (QWidget *content = m_scroll->widget()) {
            // 数据目录换过（设置页可以切）就重新起算：旧目录的高度下限对新数据没有意义。
            if (m_pinnedForDataPath != m_context.dataPath) {
                m_pinnedForDataPath = m_context.dataPath;
                m_maxContentHeight = 0;
                content->setMinimumHeight(0);
            }
            m_maxContentHeight = std::max(m_maxContentHeight, content->height());
            const int needed = content->layout() != nullptr
                                   ? content->layout()->minimumSize().height()
                                   : 0;
            const int floorHeight = std::max(m_maxContentHeight, needed);
            if (content->minimumHeight() < floorHeight) {
                content->setMinimumHeight(floorHeight);
            }
        }
        if (m_scroll != nullptr) {
            m_scroll->setUpdatesEnabled(true);
        }
        // 录音栏每次重建之后都要重摆一遍（票 09）：编辑卡是**新建**的，它那一栏得知道自己
        // （或另一处）正在录——只靠按钮回调去摆的话，重建出来的新一栏永远是"空闲"的样子，
        // 而录音器其实还在录（用户看到的是"按钮变回'录音'了，但录的那段还在跑"）。
        m_voice.refresh();
    } // RebuildDepthGuard 的作用域：到这里这一轮重建才算结束（重入判定靠它）
}

void TimelineWindow::buildRows()
{
    PerfTimer planTimer(m_perf.active, m_perf.planNs);
    // 这一轮的计划键：行高缓存用它判断"这条还在不在计划里"（见 pruneHeightCache）。
    ++m_heightGeneration;
    m_rowPlanStableHeight = -1;

    // 本轮要显示的行：过滤 + 排序走纯函数（windows/TimelineRows.h，有测试）。
    const TimelineFilter filter = currentFilter();
    // 筛/排只产出**下标**：`TimelineRow` 带着正文与附件列表，把整行复制一遍再排一遍是
    // 20k 行重建里最大的一笔白花（实测约 1.2ms/轮）。窗口按下标建计划，行数据仍只有
    // `m_rows` 那一份；需要整行副本的测试/探针仍走 `visibleTimelineRows()`。
    QList<int> visibleIndexes;
    {
        PerfTimer timer(m_perf.active, m_perf.filterSortNs);
        visibleIndexes = visibleTimelineIndexes(m_rows, filter);
    }

    // ---- 1. 定计划（纯数据，不碰控件）：这一轮要显示哪些行、每行什么身份 / 形态 ----
    //
    // 身份与形态两条判据的来由见下面 `updateRowWindow` 与 ADR-0013 第 8 节。窗口每次变化都读
    // 这份计划，不重新筛一遍、也不重新排——滚动因此是 O(窗口里的行数)，不是 O(行数)。
    m_rowPlan.clear();
    m_rowPlan.reserve(visibleIndexes.size());
    // 附件分类**一整段计时**（不再每行起停一次 `QElapsedTimer`：20k 行光计时本身就占掉
    // 可观的一截）。身份键不在这段里——它按需算，计时在 `ensurePlanKeys()` 那一处
    // （架构审查候选 05）。
    {
        PerfTimer attachmentTimer(m_perf.active, m_perf.attachmentNs);
        for (int rowPosition : std::as_const(visibleIndexes)) {
            // 单行补丁（`applyMutationResult`）走的是同一个 `makePlanForRow()`，两处不会分家。
            m_rowPlan.append(makePlanForRow(rowPosition));
        }
    }
    // 行下标 → 计划下标（纯 int，不碰身份键）：退役窗口外的池行按它找位置。
    m_planIndexByRow.fill(-1, m_rows.size());
    // 存储态键 → 计划下标：**边算边收**（`ensurePlanKeys()`），这里先清空。
    // 右键/移除/重定位按身份查行因此是 O(1)，且只覆盖真的算过键的行。
    m_storedKeyIndex.clear();
    m_alwaysBuildRows.clear();
    {
        PerfTimer indexTimer(m_perf.active, m_perf.planIndexNs);
        for (int i = 0; i < m_rowPlan.size(); ++i) {
            const RowPlan &plan = m_rowPlan.at(i);
            const int rowIndex = rowOf(plan).index;
            if (rowIndex >= 0 && rowIndex < m_planIndexByRow.size()) {
                m_planIndexByRow[rowIndex] = i;
            }
            if (plan.editing) {
                m_alwaysBuildRows.append(i);
            }
        }
    }

    // 这一份计划轻不轻，**在摆窗口之前**定下来：`windowsRows()` 与滚动槽都读它。
    // （放在附件分类之后：预算要看 `totalAttachments`。）
    m_planFitsFullBuild = planFitsFullBuild();

    // ---- 2. 摆窗口（只建屏幕上的行；小列表走与从前逐字相同的那条路）----
    planTimer.stop(); // 计划到这儿结束；下面 `updateRowWindow()` 单独记 `windowNs`
    updateRowWindow();
    // 待存附件的排布**只在计划重建时刷新**（滚动不碰它——滚动是每格一次，而待存列表没变）。
    // `AttachmentPreviewArea::setPending()` 自己也会对"同一批内容"早退，所以切筛选/数据变更
    // 的重复调用同样不重建控件。
    {
        PerfTimer timer(m_perf.active, m_perf.previewNs);
        m_inputPreview->setPending(m_pendingAttachments);
    }
    pruneHeightCache();
}

TimelineFilter TimelineWindow::currentFilter() const
{
    TimelineFilter filter;
    filter.search = m_search;
    filter.type = m_filterType;
    filter.startDate = m_startDate;
    filter.endDate = m_endDate;
    filter.descending = m_descending;
    return filter;
}

TimelineWindow::RowPlan TimelineWindow::makePlanForRow(int rowPosition)
{
    RowPlan plan;
    plan.rowPosition = rowPosition;
    const TimelineRow &row = m_rows.at(rowPosition);
    // 编辑中那一行的键按"正在预览的附件"算，所以**附件本身就是身份的一部分**：
    // 插一张图、点 ✕ 删一张都会换出一个新键——这张卡于是被当成"不是原来那一张"重建，
    // 缩略图当场跟着变。此前靠 `m_editImagesDirty` 那个布尔补丁强制换卡，现在不需要了。
    plan.editing = m_edit.ownsRow(row.index);
    // **身份键不在这里算**（候选 05）：窗口外的行这一轮不建控件，先不为它造 QString。
    // 真正要用时由 `ensurePlanKeys()` 算一次并缓存（可见行 / 池行 / 编辑行）。
    //
    // **缩略图的尺寸先不解析**（P1-5）：计划阶段只按类别放一个保守占位盒，窗口外的行
    // 因此一次文件 I/O 都不做。进入窗口/真正要建时才由 `resolvePlanAttachments()` 读
    // 图片文件头或视频容器头；坏视频落 `Unavailable`，不再强制整条时间线都建出来。
    // 分流的规矩与卡片一致：文件还在的图片与视频进缩略图排，其余（其它文件、丢了的任何一类）
    // 进附件行——"丢没丢"同样要等可见时才量（`resolvePlanAttachments`）。
    plan.attachmentLayout = attachment_rows::deferred(row.attachments);
    plan.geometrySignature = attachment_geometry::signature(plan.attachmentLayout.thumbnails);
    // 摘要只跟行内容走：搜索/切筛选/改排序时行没变，不必每次把整段正文再哈希一遍。
    // `0` 是"还没算过"的哨兵（真正算出 0 的概率可以忽略；真撞上只会多算一次）。
    quint64 &digest = m_rowCheapDigests[rowPosition];
    if (digest == 0) {
        PerfTimer digestTimer(m_perf.active, m_perf.planDigestNs);
        digest = timelineCheapHeightDigest(row);
    }
    plan.cheapDigest = digest;
    return plan;
}

const TimelineRow &TimelineWindow::rowOf(const RowPlan &plan) const
{
    return m_rows.at(plan.rowPosition);
}

int TimelineWindow::planIndexForRow(int rowIndex) const
{
    return rowIndex >= 0 && rowIndex < m_planIndexByRow.size() ? m_planIndexByRow.at(rowIndex)
                                                               : -1;
}

int TimelineWindow::insertionPlanIndexFor(int rowPosition) const
{
    // 与 `visibleTimelineIndexes()` 的 stable_sort 同一条顺序：先比时间戳；相同时间戳保持
    // 输入（存储）顺序，也就是下标小的在前——升降序都一样。
    const TimelineRow &row = m_rows.at(rowPosition);
    for (int i = 0; i < m_rowPlan.size(); ++i) {
        const TimelineRow &other = rowOf(m_rowPlan.at(i));
        if (row.timestamp == other.timestamp && row.index < other.index) {
            return i;
        }
        if (m_descending ? row.timestamp > other.timestamp : row.timestamp < other.timestamp) {
            return i;
        }
    }
    return m_rowPlan.size();
}

void TimelineWindow::rebuildPlanIndexes()
{
    m_planIndexByRow.fill(-1, m_rows.size());
    m_storedKeyIndex.clear();
    m_alwaysBuildRows.clear();
    for (int i = 0; i < m_rowPlan.size(); ++i) {
        const RowPlan &plan = m_rowPlan.at(i);
        const int rowIndex = rowOf(plan).index;
        if (rowIndex >= 0 && rowIndex < m_planIndexByRow.size()) {
            m_planIndexByRow[rowIndex] = i;
        }
        if (plan.keysReady && !plan.storedKey.isEmpty()
            && !m_storedKeyIndex.contains(plan.storedKey)) {
            m_storedKeyIndex.insert(plan.storedKey, i);
        }
        if (plan.editing) {
            m_alwaysBuildRows.append(i);
        }
    }
}

bool TimelineWindow::applyMutationResult(const MutationResult &result)
{
    // 这一次写是本进程发出的：把监视器的基线对齐到刚写下的内容，免得 150ms 后它把
    // **自己写的这一下**当成外部改动、再整份 `reload()` 一遍（那会把这一条补丁的收益全吃掉）。
    // 只对齐 goals.json 一份（与 Settings 的 `rebase(path)` 同一条做法），不是无参整轮 rebase。
    //
    // **不必再读盘算哈希**（架构审查候选 10）：写会话已经对写出的字节算过 FNV
    // （`MutationResult::savedStamp`，ADR-0151），监视器只补一次 `QFileInfo`。
    // 指纹为空 / 形状不对 / 文件此刻不在时，`rebase(path, stamp)` 自己回落成旧的
    // `rebase(path)`——宁可多读一次盘，也不能把基线对错。
    if (result.success) {
        m_context.watcher->rebase(m_context.goalsPath, result.savedStamp);
    }
    // **补丁只在"写会话打开的那棵树 == 界面手上这份"时才成立**。基线指纹由调用方在写前
    // 从 `m_rows` 算出来交给写会话，写会话在写前用自己的句柄再算一次；对不上（别处写过、
    // 或调用方没给基线）就返回 false，调用方走整份 `reload()`——宁可多读一次盘，也不能把
    // 一行补到一份已经过期的列表上。
    if (!result.success || !result.timelineBaseMatched
        || result.timelineChange == MutationResult::TimelineChange::None) {
        return false;
    }

    const TimelineFilter filter = currentFilter();
    switch (result.timelineChange) {
    case MutationResult::TimelineChange::Added: {
        if (result.timelineIndex != m_rows.size()
            || result.timelineEntry.index != result.timelineIndex
            || result.timelineCount != m_rows.size() + 1) {
            return false;
        }
        const TimelineRow row = timelineRowFromSnapshot(result.timelineEntry);
        m_rows.append(row);
        m_rowCheapDigests.append(0); // 新行：第一次建计划时再算
        const int rowPosition = m_rows.size() - 1;
        if (timelineRowMatchesFilter(row, filter)) {
            m_rowPlan.insert(insertionPlanIndexFor(rowPosition), makePlanForRow(rowPosition));
        }
        break;
    }
    case MutationResult::TimelineChange::Updated: {
        if (result.timelineIndex < 0 || result.timelineIndex >= m_rows.size()
            || result.timelineEntry.index != result.timelineIndex
            || result.timelineCount != m_rows.size()) {
            return false;
        }
        const TimelineRow before = m_rows.at(result.timelineIndex);
        const TimelineRow after = timelineRowFromSnapshot(result.timelineEntry);
        // 更新不动时间戳与分类；真变了说明语义与这里的假设不符，交给整份重载。
        if (before.timestamp != after.timestamp || before.type != after.type) {
            return false;
        }
        m_rows[result.timelineIndex] = after;
        // 内容/附件变了：这一格摘要作废，别的行不动。
        m_rowCheapDigests[result.timelineIndex] = 0;
        const int rowPosition = result.timelineIndex;
        const int planIndex = planIndexForRow(result.timelineIndex);
        const bool visible = timelineRowMatchesFilter(after, filter);
        if (planIndex >= 0) {
            if (visible) {
                m_rowPlan[planIndex] = makePlanForRow(rowPosition);
            } else {
                m_rowPlan.removeAt(planIndex);
            }
        } else if (visible) {
            m_rowPlan.insert(insertionPlanIndexFor(rowPosition), makePlanForRow(rowPosition));
        }
        break;
    }
    case MutationResult::TimelineChange::Removed: {
        const int removedIndex = result.timelineIndex;
        if (removedIndex < 0 || removedIndex >= m_rows.size()
            || result.timelineCount != m_rows.size() - 1) {
            return false;
        }
        const int planIndex = planIndexForRow(removedIndex);
        if (planIndex >= 0) {
            m_rowPlan.removeAt(planIndex);
        }
        m_rows.removeAt(removedIndex);
        m_rowCheapDigests.removeAt(removedIndex);
        // 核心的下标是存储下标：后面的行整批前移一位（身份键不含下标，所以键不用动）。
        for (int i = removedIndex; i < m_rows.size(); ++i) {
            --m_rows[i].index;
        }
        // 计划只记 `m_rows` 的位置：删掉一项后，后面的位置整批前移一位。
        for (RowPlan &plan : m_rowPlan) {
            if (plan.rowPosition > removedIndex) {
                --plan.rowPosition;
            }
        }
        const EditSession::EndResult endedByRemoval = m_edit.afterRowRemoved(removedIndex);
        if (endedByRemoval.ended) {
            // 删掉的正好是编辑中的那条（正常路径不会发生：编辑卡上没有删除）：与 reload
            // 发现"编辑对象没了"时同一个收尾。
            retireEditingPooledRow();
        }
        break;
    }
    case MutationResult::TimelineChange::None:
        return false;
    }

    rebuildPlanIndexes();
    m_planFitsFullBuild = planFitsFullBuild();
    // 计划只动了一两项：其它行的便宜估高（`stableHeight`）仍然有效，但前缀和必须重算，
    // 否则位置模型会停在旧的“哪一行从哪开始”。
    m_rowTopsGeneration = -1;
    m_rowPlanStableHeight = -1;
    updateRowWindow();
    keepPlayingOnlyIfStillReferenced();
    pruneHeightCache(); // 只做上限检查（generation 没变，不会误删这一轮的精确值）
    return true;
}

bool TimelineWindow::planFitsFullBuild() const
{
    // 全建的代价 ≈ 每张卡 0.1~0.2ms + 首屏布局；48 行实测 `reload()` 7ms。
    // 三个预算一起看，任何一项超了就退回行窗口：
    //   - 行数：120 行以内；
    //   - 附件：16 项以内（图片/视频的建卡与解码比纯文本重）；
    //   - 正文：总字数 12000 以内（长正文的 QTextLayout 更贵，也更容易把行撑高）。
    constexpr int kFullBuildRowLimit = 120;
    constexpr int kFullBuildAttachmentLimit = 16;
    constexpr qsizetype kFullBuildTextCharLimit = 12000;
    if (m_rowPlan.size() > kFullBuildRowLimit) {
        return false;
    }
    int attachments = 0;
    qsizetype textChars = 0;
    for (const RowPlan &plan : m_rowPlan) {
        attachments += plan.attachmentLayout.total;
        textChars += rowOf(plan).content.size();
        if (attachments > kFullBuildAttachmentLimit || textChars > kFullBuildTextCharLimit) {
            return false;
        }
    }
    return true;
}

bool TimelineWindow::windowsRows() const
{
    // 行数少于阈值时整列全建：**所有夹具与既有探针都在这一档**，它们看到的行数、几何与
    // 数字因此一个都不动（虚拟化只对"打开会卡住"的长列表生效）。40 这个数是"一屏多一点点"
    // 的量级——到这儿为止"全建"的代价还在几十毫秒里，不值得为它引入窗口的那套账。
    constexpr int kWindowFromRowCount = 40;
    if (m_rowPlan.size() < kWindowFromRowCount) {
        return false;
    }
    // **轻量计划整列建出来**（ADR-0080）：行数不多、附件少、正文也不长时，全建只要几毫秒
    // （48 行实测构造期 reload 7ms），换来的是**原生滚动**——没有窗口外的行，也就没有大幅
    // 滚动中间那一帧空白。重/长列表仍走行窗口（阈值见 `planFitsFullBuild`）。
    return !m_planFitsFullBuild;
}

int TimelineWindow::estimatedContentWidth() const
{
    // 卡片正文那一列的宽度：与 `buildEntryRow` 的加法同源（行 = [时间轴列][间距][卡片]，卡片
    // 自己再让出一圈内边距 + 阴影余量）。容器宽度为 0（建卡那一刻布局还没跑）时按设计宽度。
    const int rowWidth = m_listContainer != nullptr && m_listContainer->width() > 0
                             ? m_listContainer->width()
                             : kWindowWidth - 2 * kOuterMargin;
    return qMax(1, rowWidth - kRailWidth - kRailGap - 2 * (kCardPadding + kShadowMargin));
}

bool TimelineWindow::rowExpandedForEstimate(const RowPlan &plan) const
{
    // 见头文件：展开态按**便宜估高摘要**查（候选 11）。这里读的是每行已有的
    // `cheapDigest`，所以窗口外的行不必造 `timelineRowKey` 字符串。
    const bool expanded = m_expandedAttachments.contains(plan.cheapDigest);
    if (m_perf.active && expanded) {
        ++m_perf.expandedSetHits;
    }
    return expanded;
}

bool TimelineWindow::rowTextExpandedForEstimate(const RowPlan &plan) const
{
    // 正文展开与附件展开是两份状态（`m_expandedCards` / `m_expandedAttachments`），
    // 与上面同一条：都按摘要查。
    const bool expanded = m_expandedCards.contains(plan.cheapDigest);
    if (m_perf.active && expanded) {
        ++m_perf.expandedSetHits;
    }
    return expanded;
}

int TimelineWindow::rowHeightFromText(const RowPlan &plan, int textHeight, int contentWidth,
                                      bool expanded) const
{
    // 正文高度之外的那一块（缩略图排 + 附件行 + 展开链接）。精确估高与便宜估高都走这里，
    // 所以两档的加法不会漂移。
    //
    // 它**不读文件**：缩略图几何是计划里的状态（`AttachmentGeometry.h`）。窗口外的项是
    // `Deferred`，按保守整盒估；坏视频是 `Unavailable`，按固定 16:9 兜底盒估；可见行解析过
    // 之后才是真实尺寸——**估得偏高**是**有意**的（宁可滚动范围长一点，也不能短到"还有内容
    // 却滚不到"；ADR-0013 第 6 节本来就接受能往下滚进空白）。
    row_height::VisibleParts parts;
    parts.textHeight = textHeight;

    const int thumbLimit = collapsedThumbnailLimit(m_listContainer);
    const int totalThumbs = plan.attachmentLayout.thumbnailCount();
    const int totalRows = plan.attachmentLayout.rowCount();
    const int shownThumbs = expanded ? totalThumbs : qMin(totalThumbs, thumbLimit);
    const int shownRows = expanded ? totalRows : qMin(totalRows, kAttachmentRowRows);
    parts.stripWidth = contentWidth;
    const QSize box(kThumbWidth, kThumbHeight);
    for (int i = 0; i < shownThumbs; ++i) {
        parts.thumbnailBodies.append(attachment_geometry::estimatedBody(
            plan.attachmentLayout.thumbnails.at(i), box));
    }
    parts.attachmentRows = shownRows;
    parts.hasMoreLink = (totalThumbs + totalRows) > 0
                        && (totalThumbs > shownThumbs || totalRows > shownRows);
    return row_height::rowHeight(parts);
}

int TimelineWindow::estimatedRowHeight(const RowPlan &plan, int contentWidth, bool expanded) const
{
    QFont textFont = QWidget::font();
    textFont.setPixelSize(14); // 与 `CardText::textFont()` 同一个口径

    const TimelineRow &row = rowOf(plan);
    int textHeight = 0;
    if (!row.content.isEmpty()) {
        const int maxLines = rowTextExpandedForEstimate(plan) ? 0 : kCardTextMaxLines;
        textHeight = row_height::textHeight(row.content, contentWidth, maxLines, textFont);
    }
    return rowHeightFromText(plan, textHeight, contentWidth, expanded);
}

int TimelineWindow::cheapRowHeight(const RowPlan &plan, int contentWidth, bool expanded) const
{
    QFont textFont = QWidget::font();
    textFont.setPixelSize(14);
    const TimelineRow &row = rowOf(plan);
    int textHeight = 0;
    if (!row.content.isEmpty()) {
        const int maxLines = rowTextExpandedForEstimate(plan) ? 0 : kCardTextMaxLines;
        textHeight = row_height::approximateTextHeight(row.content, contentWidth, maxLines,
                                                       textFont);
    }
    return rowHeightFromText(plan, textHeight, contentWidth, expanded);
}

void TimelineWindow::resolvePlanAttachments(RowPlan &plan)
{
    // **只给进入窗口的行**（P1-5）：窗口外的行保持 `Deferred`，不读图片文件头、不读视频
    // 容器头、也不 stat 文件。同一份计划只解析一次；计划重建后重新解析时，三份会话内备忘
    // （图片尺寸 / 视频事实 / 抽帧）让同一路径不再产生新的文件 I/O。
    if (plan.attachmentsResolved) {
        return;
    }
    plan.attachmentsResolved = true;

    const QSize box(kThumbWidth, kThumbHeight);
    const TimelineRow &row = rowOf(plan);
    // **一次算出"哪些成为行"**（架构审查候选 03）：`attachment_rows::resolved()` 是唯一判据，
    // 文件不在、坏图片、以及非缩略图类别一律成行；坏视频仍留在缩略图排（固定 16:9 兜底）。
    // 估高与卡片组装此后都只读 `plan.attachmentLayout`，不再各自用 `attachment_area::plan` 推导。
    plan.attachmentLayout = attachment_rows::resolved(
        row.attachments, [this, &box](int, const TimelineAttachment &attachment) {
            const attachment_file_facts::Facts file = attachmentFileFacts(attachment);
            return attachmentGeometryFacts(attachment, file, box);
        });
    plan.geometrySignature = attachment_geometry::signature(plan.attachmentLayout.thumbnails);
}

attachment_rows::Facts TimelineWindow::attachmentGeometryFacts(
    const TimelineAttachment &attachment, const attachment_file_facts::Facts &file,
    const QSize &box) const
{
    attachment_rows::Facts facts;
    facts.exists = file.exists;
    // 文件不在（成行）与非缩略图类别（成行）都不必读头：与改前一样，只有缩略图类别会碰盘。
    if (!facts.exists || !isThumbnailAttachmentKind(attachment.kind)) {
        return facts;
    }
    const QString fullPath =
        attachment_store::attachmentFullPath(m_context.dataPath, attachment.path);
    if (attachment.kind == AttachmentKind::kVideo) {
        // **只问容器头，不为估算抽帧**（ADR-0047）：mp4 家族当场就有几何；mkv / avi /
        // 坏文件读不出显示尺寸，落 `Unreadable`——但它仍留在缩略图排，用固定 16:9 兜底
        // （ADR-0033 / 0047 / 0059），不降级成文件行。
        const media_facts::Facts media = m_mediaFacts.get(fullPath);
        if (media.displaySize.isValid()) {
            facts.readiness = attachment_rows::Readiness::Readable;
            facts.body = media.displaySize.scaled(box, Qt::KeepAspectRatio);
        } else {
            facts.readiness = attachment_rows::Readiness::Unreadable;
        }
        return facts;
    }
    const QSize body = m_imageThumbs.sizeOf(fullPath, box);
    if (body.isValid()) {
        facts.readiness = attachment_rows::Readiness::Readable;
        facts.body = body;
    } else {
        // 文件在、但图片头读不出尺寸：卡片那一侧也画不出这一项（`ImageStrip` 跳过）。
        // 判 `Unreadable` → **成一行**，估高与卡片画的就是同一条 44px 行，不再留幽灵高度。
        facts.readiness = attachment_rows::Readiness::Unreadable;
    }
    return facts;
}

void TimelineWindow::ensurePlanKeys(int index)
{
    if (index < 0 || index >= m_rowPlan.size()) {
        return;
    }
    RowPlan &plan = m_rowPlan[index];
    if (plan.keysReady) {
        return;
    }
    PerfTimer timer(m_perf.active, m_perf.keyNs);
    // 每行的身份**只在第一次要用时算一次**（候选 05）：
    //   - `storedKey` 是这一行在 `m_rows` 里的键（右键 / 移除 / 重定位按它查）；
    //   - `key` 是这一刻池子里该用的键。非编辑行两者**同一份**（只算一把）；
    //     编辑行才多算一把预览键（附件还没落盘，两把不能混用）。
    const TimelineRow &row = rowOf(plan);
    plan.storedKey = timelineRowKey(row);
    plan.key = plan.editing
                   ? previewRowKey(row, m_edit.keptAttachments(), m_edit.pendingAttachments())
                   : plan.storedKey;
    plan.keysReady = true;
    if (m_perf.active) {
        m_perf.keyComputes += plan.editing ? 2 : 1;
    }
    // 右键的 O(1) 查找从这里长出来：键算过就进索引（只收算过的行；同键重复只留第一条）。
    if (!m_storedKeyIndex.contains(plan.storedKey)) {
        m_storedKeyIndex.insert(plan.storedKey, index);
    }
}

void TimelineWindow::ensureAllPlanKeys()
{
    for (int i = 0; i < m_rowPlan.size(); ++i) {
        ensurePlanKeys(i);
    }
}

void TimelineWindow::ensureRowTops(int contentWidth)
{
    if (m_rowTopsGeneration == m_heightGeneration && m_rowTopsWidth == contentWidth
        && m_rowTops.size() == m_rowPlan.size()) {
        return;
    }
    if (m_rowTopsWidth != contentWidth) {
        m_rowTopsWidth = contentWidth;
        for (RowPlan &plan : m_rowPlan) {
            plan.stableHeight = -1;
        }
    }
    // 展开态按 **`plan.cheapDigest`** 查（候选 11）：`m_expandedCards` / `m_expandedAttachments`
    // 都是 `QSet<quint64>`，O(1) 且不需要窗口外的行造 `timelineRowKey`。**不要再**因为
    // "有展开态"就 `ensureAllPlanKeys()`——那会把一次展开的代价摊到之后每一次搜索/切筛选/
    // 排序/单行补丁的整份计划（20k 行）上。
    m_rowTops.clear();
    m_rowTops.reserve(m_rowPlan.size());
    const int thumbnailLimit = collapsedThumbnailLimit(m_listContainer);
    int y = 0;
    for (RowPlan &plan : m_rowPlan) {
        const bool expanded = rowExpandedForEstimate(plan);
        if (plan.stableHeight < 1) {
            // 便宜估高的跨计划缓存（ADR-0149）：只收**窗口外**那一档（附件几何还是 Deferred）。
            // 展开态与宽度单独比对——它们决定两种完全不同的高度；行内容/附件已经进 digest。
            bool fromCache = false;
            const bool cacheable = !plan.attachmentsResolved;
            if (cacheable) {
                const bool textExpanded = rowTextExpandedForEstimate(plan);
                const auto found = m_cheapHeightCache.constFind(plan.cheapDigest);
                if (found != m_cheapHeightCache.constEnd() && found->width == contentWidth
                    && found->expanded == expanded && found->textExpanded == textExpanded
                    && found->thumbnailLimit == thumbnailLimit) {
                    plan.stableHeight = found->height;
                    ++m_cheapHeightCacheHits;
                    fromCache = true;
                } else {
                    PerfTimer timer(m_perf.active, m_perf.cheapEstimateNs);
                    plan.stableHeight = qMax(1, cheapRowHeight(plan, contentWidth, expanded));
                    ++m_cheapHeightComputes;
                    m_cheapHeightCache.insert(
                        plan.cheapDigest, CheapHeightEntry{contentWidth, expanded, textExpanded,
                                                           thumbnailLimit, plan.stableHeight});
                }
            }
            if (!fromCache && plan.stableHeight < 1) {
                PerfTimer timer(m_perf.active, m_perf.cheapEstimateNs);
                plan.stableHeight = qMax(1, cheapRowHeight(plan, contentWidth, expanded));
                ++m_cheapHeightComputes;
            }
        }
        m_rowTops.append(y);
        y += plan.stableHeight + kRowGap;
    }
    m_rowPlanStableHeight = m_rowPlan.isEmpty() ? 0 : y - kRowGap;
    m_rowTopsGeneration = m_heightGeneration;
}

bool TimelineWindow::heightCacheMatches(const RowPlan &plan, const HeightCacheEntry &entry,
                                        int contentWidth, bool expanded, bool textExpanded) const
{
    return entry.width == contentWidth && entry.expanded == expanded
           && entry.textExpanded == textExpanded
           && entry.attachmentRows == plan.attachmentLayout.rowCount()
           && entry.thumbnailCount == plan.attachmentLayout.thumbnailCount()
           && entry.geometrySignature == plan.geometrySignature
           && entry.totalAttachments == plan.attachmentLayout.total;
}

void TimelineWindow::rememberHeight(const RowPlan &plan, int contentWidth, bool expanded,
                                    bool textExpanded, int height)
{
    HeightCacheEntry entry;
    entry.width = contentWidth;
    entry.expanded = expanded;
    entry.textExpanded = textExpanded;
    entry.attachmentRows = plan.attachmentLayout.rowCount();
    entry.thumbnailCount = plan.attachmentLayout.thumbnailCount();
    entry.geometrySignature = plan.geometrySignature;
    entry.totalAttachments = plan.attachmentLayout.total;
    entry.height = qMax(1, height);
    entry.generation = m_heightGeneration;
    m_heightCache.insert(plan.key, entry);
}

void TimelineWindow::pruneHeightCache()
{
    for (auto it = m_heightCache.begin(); it != m_heightCache.end();) {
        if (it->generation != m_heightGeneration) {
            it = m_heightCache.erase(it);
        } else {
            ++it;
        }
    }
    // 极端情况（用户滚过整条长列表）下缓存会攒到"访问过的行数"；超过这个上限就整批丢掉，
    // 下一次 `updateRowWindow()` 只为窗口附近重建——精确值本来也只对窗口附近有意义。
    constexpr int kMaxHeightCacheEntries = 4096;
    if (m_heightCache.size() > kMaxHeightCacheEntries) {
        m_heightCache.clear();
    }
    // 便宜估高缓存按行内容/附件做键，不随 generation 剪枝（切筛选再切回来还要用它）；
    // 只给一个上界，超过就整批丢——真实数据远到不了这一档。
    constexpr int kMaxCheapHeightCacheEntries = 32768;
    if (m_cheapHeightCache.size() > kMaxCheapHeightCacheEntries) {
        m_cheapHeightCache.clear();
    }
}


void TimelineWindow::applyRowSpacers(int top, int bottom)
{
    const auto ensure = [this](QSpacerItem *&item, int height, bool atTop) {
        if (height <= 0) {
            if (item != nullptr) {
                m_listLayout->removeItem(item);
                delete item;
                item = nullptr;
            }
            return;
        }
        if (item == nullptr) {
            item = new QSpacerItem(0, height, QSizePolicy::Minimum, QSizePolicy::Fixed);
            if (atTop) {
                m_listLayout->insertSpacerItem(0, item);
            } else {
                m_listLayout->addSpacerItem(item);
            }
        } else {
            item->changeSize(0, height, QSizePolicy::Minimum, QSizePolicy::Fixed);
        }
    };
    ensure(m_topSpacer, top, /*atTop=*/true);
    ensure(m_bottomSpacer, bottom, /*atTop=*/false);
    m_listLayout->invalidate();
}

void TimelineWindow::scheduleScrollUpdate()
{
    if (!windowsRows()) {
        // 小列表整列都在，滚动不改窗口；顺手把待办清掉，免得它一直挂着。
        m_scrollUpdatePending = false;
        return;
    }
    m_scrollUpdatePending = true;
    if (m_updatingWindow) {
        return; // 这一轮退出时会补一次（见 updateRowWindow 末尾）
    }
    if (m_scrollTimer != nullptr && !m_scrollTimer->isActive()) {
        // `start()` 会重置剩余时间——所以只在**没在跑**时启，连续事件因此合并成一次而不是
        // 被推成"停下才跑"的防抖（那样拖动期间内容会一直停在旧位置）。
        m_scrollTimer->start();
    }
}

void TimelineWindow::flushScrollUpdate()
{
    if (!m_scrollUpdatePending) {
        return;
    }
    if (m_scrollTimer != nullptr) {
        m_scrollTimer->stop();
    }
    m_scrollUpdatePending = false;
    updateRowWindow();
}

void TimelineWindow::updateRowWindow()
{
    if (m_updatingWindow) {
        return; // 摆空档会改滚动范围、可能再触发一次滚动信号：这一轮里不重入
    }
    // 真正落定：挂起的滚动位置已经由这一遍读到，合并表不必再跑。
    if (m_scrollTimer != nullptr) {
        m_scrollTimer->stop();
    }
    m_scrollUpdatePending = false;
    ++m_rowWindowUpdates;
    PerfTimer windowTimer(m_perf.active, m_perf.windowNs);
    m_updatingWindow = true;
    struct Guard
    {
        bool &flag;
        ~Guard() { flag = false; }
    } guard{m_updatingWindow};

    // **本轮"文件事实"收成一份**（`exists` + `size`；ADR-0052 的一轮表，候选 05 把大小也收进来）：
    // 见 `m_fileFactsRound` 的说明。出轮即清，所以下一轮重新量（文件刚被删 / 刚被重新定位，
    // 下一轮就该看见）。
    attachment_file_facts::RoundFacts::Scope fileFactsRound{m_fileFactsRound};

    // ---- 1. 高度与位置：位置只读前缀和；窗口内才精确 ----
    //
    // **窗口外的行不跑 `QTextLayout`**（ADR-0055），位置模型（`m_rowTops`）每份计划/宽度算一次；
    // 滚动时只二分（ADR-0058），不再为整列重算高度或重新铺一遍数组。
    const bool windowed = windowsRows();
    const int contentWidth = estimatedContentWidth();
    int first = 0;
    int last = m_rowPlan.size() - 1;

    const auto exactHeightFor = [&](int index) -> int {
        // 精确估高与精确行高缓存都按 `plan.key` 记，所以这一行必须先有键（候选 05）。
        ensurePlanKeys(index);
        RowPlan &plan = m_rowPlan[index];
        const bool expanded = rowExpandedForEstimate(plan);
        const bool textExpanded = rowTextExpandedForEstimate(plan);

        QWidget *pooled = m_rowHost.pooledRow(plan.key);
        // 池子里那个控件是不是**这一行的当前形态**：形态对不上时它马上要被换掉，
        // 量它的高度就会把旧的数字当成新的（编辑卡比普通卡高得多）。
        const bool sameShape =
            pooled != nullptr && pooled->property("jiweiRowEditing").toBool() == plan.editing;
        // 刚建出来/还没跑布局时 `height()` 是 0 或 1，不能当成真实值（否则下空档会拿到一个
        // 荒唐的差额）；那一档走精确估高，等下一轮布局跑完再量。
        if (sameShape && pooled->height() > 1) {
            const int actual = pooled->height();
            rememberHeight(plan, contentWidth, expanded, textExpanded, actual);
            return actual;
        }

        auto cached = m_heightCache.find(plan.key);
        if (cached != m_heightCache.end()
            && heightCacheMatches(plan, *cached, contentWidth, expanded, textExpanded)) {
            cached->generation = m_heightGeneration;
            return qMax(1, cached->height);
        }

        PerfTimer timer(m_perf.active, m_perf.estimateNs);
        const int height = qMax(1, estimatedRowHeight(plan, contentWidth, expanded));
        ++m_estimatedHeightComputes;
        rememberHeight(plan, contentWidth, expanded, textExpanded, height);
        return height;
    };

    if (!windowed) {
        // 小列表照旧全建：估高也全部精确，几何与从前逐字相同。缩略图也全解析——这一档行数
        // 少（< 40），不是"窗口外不读"要保护的长列表。
        for (int i = 0; i < m_rowPlan.size(); ++i) {
            resolvePlanAttachments(m_rowPlan[i]);
        }
        int y = 0;
        for (int i = 0; i < m_rowPlan.size(); ++i) {
            y += exactHeightFor(i) + kRowGap;
        }
        applyRowSpacers(0, 0);
        m_rowPlanTotalHeight = m_rowPlan.isEmpty() ? 0 : y - kRowGap;
    } else {
        ensureRowTops(contentWidth);
        const int scroll = m_scroll->verticalScrollBar()->value();
        const int listTop = m_listContainer->y(); // 列表列在内容里的位置（标题/筛选在它上面）
        const int viewport = qMax(1, m_scroll->viewport()->height());
        row_window::Window window;
        {
            PerfTimer timer(m_perf.active, m_perf.rowWindowNs);
            window = row_window::computeFromTops(m_rowTops, m_rowPlanStableHeight, kRowGap,
                                                 scroll - listTop, viewport, viewport);
        }

        first = window.first;
        last = window.last;
        int topSpacer = window.topSpacer;
        int bottomSpacer = window.bottomSpacer;
        if (!window.isEmpty()) {
            // **只有这一轮进入窗口的行才解析缩略图几何**（P1-5）：窗口外的行保持
            // `Deferred`，首开不再是 N 次文件头/容器头 I/O。位置模型（`m_rowTops`）已经按
            // 占位盒定好，解析出来的真实尺寸只影响可见行的精确高度，差额由下空档吸收。
            for (int i = first; i <= last; ++i) {
                resolvePlanAttachments(m_rowPlan[i]);
            }
            int kept = 0;
            for (int i = first; i <= last; ++i) {
                // 可见行要精确值：它们就要被建出来，差几像素会直接变成下空档的空白。
                kept += exactHeightFor(i);
            }
            kept += kRowGap * (last - first);
            bottomSpacer = qMax(0, m_rowPlanStableHeight - topSpacer - kept);
        } else if (window.first >= int(m_rowTops.size()) || window.topSpacer > 0) {
            // 整列都在视口上方：只留下档。
            topSpacer = m_rowPlanStableHeight;
            bottomSpacer = 0;
        } else {
            // 整列都在视口下方：只留上档。
            topSpacer = 0;
            bottomSpacer = m_rowPlanStableHeight;
        }
        applyRowSpacers(topSpacer, bottomSpacer);
        m_rowPlanTotalHeight = m_rowPlanStableHeight;
    }

    // ---- 3. 建这一轮该建的行 ----
    //
    // **开一轮**：清掉上一轮的 claim 记录。它是"可见性"那一半契约的前提——`m_claimed` 不清就
    // 只增不减，`hideUnclaimed()` 会认为所有行都还在用、一个都不隐藏；行因此越积越多，
    // 而 `reorderVisibleRows` 看到的"可见行数"也会被那些陈旧行撑成与目标相等，于是**新行
    // 永远不会被挂上**（实测：移除一个附件之后那一行整张卡都不见了）。
    m_rowHost.beginRound();
    //
    // 复用的判据是**两个**：主键相同（时间戳/分类/内容/**附件**都没变）**且**卡片形态相同
    // （普通 / 编辑）。形态这一条不能省：**进编辑态那一刻**编辑卡的键与普通卡完全相同，
    // 池里那个普通控件按主键看"就是这一行"——只有控件自己（`jiweiRowEditing`）说得清形态。
    QVector<QWidget *> visibleRows; // 这一轮**可见**的行（窗口里的那些）
    int built = 0;
    PerfTimer claimTimer(m_perf.active, m_perf.claimNs);

    // **窗口外的旧行退役**：只遍历池子（约一屏），不再为整份计划做 N 次哈希查找。
    // 不在当前计划里的行（切筛选留下的）照旧留着；编辑中的行不退役。
    if (windowed) {
        PerfTimer retireTimer(m_perf.active, m_perf.retireNs);
        const QStringList pooledKeys = m_rowHost.pooledKeys();
        for (const QString &key : pooledKeys) {
            QWidget *pooled = m_rowHost.pooledRow(key);
            if (pooled == nullptr) {
                continue;
            }
            // 用控件上记的**行下标**找回计划位置（不依赖身份键）：窗口外还没算键的行也能退役。
            const int rowIndex = pooled->property("jiweiRowIndex").toInt();
            int index = planIndexForRow(rowIndex);
            if (index < 0) {
                continue; // 池里这一行已经不在计划里（切筛选留下的）：与从前一样留着
            }
            // 增删会让 `TimelineRow::index` 整批移位，控件上那份可能已经指着另一行。
            // 拿计划里的键与池里的键对一次：对不上就这一轮回退到整份计划算键（少见）。
            ensurePlanKeys(index);
            if (m_rowPlan.at(index).key != key) {
                ensureAllPlanKeys();
                index = -1;
                for (int i = 0; i < m_rowPlan.size(); ++i) {
                    if (m_rowPlan.at(i).key == key) {
                        index = i;
                        break;
                    }
                }
                if (index < 0) {
                    continue; // 键已经不在计划里：留着（与"不在计划里的池行"同一条口径）
                }
            }
            if (index >= first && index <= last) {
                continue;
            }
            if (m_rowPlan.at(index).editing) {
                continue;
            }
            m_rowHost.retireNow(pooled);
        }
    }

    const auto buildOne = [&](int i, bool show) {
        ensurePlanKeys(i); // 这一行真要建了，身份键到这一刻才算（候选 05）
        const RowPlan &plan = m_rowPlan.at(i);
        // 编辑卡的键一变（插/删一张图）就等于换了一张卡，上一张要**立刻退役**（而不是只隐藏）：
        // 宿主对没被取用的行只隐藏不销毁（`hideUnclaimed`），来回插删攒下的编辑卡会
        // 各带一份缩略图一直挂到窗口关掉。编辑卡同一时刻只该有一张。
        if (plan.editing) {
            retireEditingPooledRowExcept(plan.key);
        }
        // 形态对不上：先把旧的换掉（`claim()` 拿不到它，后面会新建一张同形态的）
        //
        // 判据有两条，都**不在主键里**（主键说的是"这是哪一条数据"）：
        //   - **编辑形态**（普通卡 / 编辑卡）：进编辑态那一刻两者的键完全相同；
        //   - **丢失指纹**（票 08）：文件在不在也不在主键里，但它决定这一行画缩略图还是一行
        //     "文件找不到了"。文件刚被删掉 / 刚被重新定位好时，只有这条判据看得出来。
        {
            PerfTimer staleTimer(m_perf.active, m_perf.staleNs);
            if (QWidget *stale = m_rowHost.pooledRow(plan.key)) {
                if (stale->property("jiweiRowEditing").toBool() != plan.editing
                    || stale->property("jiweiRowMissing").toString()
                           != missingShapeOf(rowOf(plan), plan.editing)) {
                    m_rowHost.retireNow(stale);
                }
            }
        }
        QWidget *rowWidget = m_rowHost.claim(
            plan.key, [this, &plan]() {
                // P1-7：把"新建一张卡"从 claim 里单独计时——滚动的大头如果是这里，才值得改
                // 卡片构建/回收（或更深的 model/view）；如果大头在布局/挂载，改错地方。
                PerfTimer buildTimer(m_perf.active, m_perf.buildNs);
                return buildEntryRow(rowOf(plan), plan.editing, plan.key, plan.storedKey,
                                     plan.cheapDigest, plan.attachmentLayout);
            });
        if (rowWidget == nullptr) {
            return;
        }
        // 复用的控件不会重新走 `buildEntryRow()`：增删让行下标移位时，控件上那份旧下标
        // 会让下一轮的退役循环多走一次"整份算键"的兜底。这里当场校正。
        rowWidget->setProperty("jiweiRowIndex", rowOf(plan).index);
        ++built;
        if (show) {
            if (rowWidget->isHidden()) {
                PerfTimer showTimer(m_perf.active, m_perf.showNs);
                rowWidget->show();
            }
            visibleRows.append(rowWidget);
        } else if (!rowWidget->isHidden()) {
            PerfTimer showTimer(m_perf.active, m_perf.showNs);
            rowWidget->hide(); // 建出来了但不在窗口里（只有编辑中那一行）
        }
    };

    const int buildFirst = windowed ? first : 0;
    const int buildLast = windowed ? last : m_rowPlan.size() - 1;
    for (int i = buildFirst; i <= buildLast; ++i) {
        buildOne(i, /*show=*/true);
    }
    // 窗口外**必须建**的行只剩编辑中的那一行（就地改一条，藏起来就没法编辑）。
    if (windowed) {
        for (int index : std::as_const(m_alwaysBuildRows)) {
            if (index < first || index > last) {
                buildOne(index, /*show=*/false);
            }
        }
    }
    claimTimer.stop();
    if (m_probes != nullptr) {
        m_probes->noteRowsToMount(visibleRows); // 探针：这一轮"应该挂上"的行
    }
    m_lastBuiltRowCount = built;
    m_lastPlannedRowCount = m_rowPlan.size();

    // ---- 4. 挂载 + 顺序 ----
    // 可见性收尾（**必须在重排之前**）：`hideUnclaimed()` 把"这一轮没被取用"的池行藏起来
    // ——切筛选时不属于该档的行因此不显示；它们**不退役**（退役是窗口自己按窗口/计划做的，
    // 见上面那段），滚回来 / 切回来是原地显示。
    PerfTimer mountTimer(m_perf.active, m_perf.mountNs);
    m_rowHost.hideUnclaimed();
    // 重排只在**可见行**之间做（窗口外那些已经藏起来、不占位、也不参与顺序）。
    // **同一套"先摘后插"的换位**在两种情形下都要跑：提前返回只对"顺序真的没变"才是优化，
    // 而**刚换了卡的那一轮**恰恰是"可见行集合与目标集合逐项相等、但其中一项是刚建的新控件"
    // ——那条捷径会正好跳过挂载，于是新卡永远上不了屏、旧卡随后销毁。
    reorderVisibleRows(visibleRows);
    mountTimer.stop();
    if (m_probes != nullptr) {
        QWidget *content = m_scroll != nullptr ? m_scroll->widget() : nullptr;
        m_probes->noteLayoutSample(visibleRowCount(),
                                   content != nullptr ? content->height() : -1);
    }

    // ---- 5. 收尾 ----
    //
    // 内容列**只增不减**：切换筛选时把内容控件的高度下限钉在历史最高值（ADR-0013 第 6 节）。
    // 下限还要**同时**满足这一轮 `contentLayout` 的最小高度（新内容可能比历史最高还高）。
    if (QWidget *content = m_scroll->widget()) {
        // 数据目录换过（设置页可以切）就重新起算：旧目录的高度下限对新数据没有意义。
        if (m_pinnedForDataPath != m_context.dataPath) {
            m_pinnedForDataPath = m_context.dataPath;
            m_maxContentHeight = 0;
            content->setMinimumHeight(0);
        }
        m_maxContentHeight = std::max(m_maxContentHeight, content->height());
        const int needed =
            content->layout() != nullptr ? content->layout()->minimumSize().height() : 0;
        const int floorHeight = std::max(m_maxContentHeight, needed);
        if (content->minimumHeight() < floorHeight) {
            content->setMinimumHeight(floorHeight);
        }
    }

    // 待存附件的排布**不在这里**：它只在 `buildRows()` 里刷新（滚动不碰待存列表；
    // `AttachmentPreviewArea::setPending()` 对同一批内容也会早退）。

    // 这一轮跑的期间滚动条又动过（拖动的常态）：**不在这里递归**，等这一轮真正退出后再
    // 合并一次。先置回 false 才启合并表；`guard` 的析构会再置一次 false，重复置无副作用。
    m_updatingWindow = false;
    if (m_scrollUpdatePending) {
        scheduleScrollUpdate();
    }
}

void TimelineWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_loadingLabel != nullptr && m_loadingLabel->isVisible() && m_scroll != nullptr) {
        m_loadingLabel->setGeometry(m_scroll->viewport()->rect());
        m_loadingLabel->raise();
    }
    // 窗口宽度一变，"一行多高"就变（正文换行几行、缩略图排一行放几张都跟着宽度），所以窗口要
    // 重算。**与滚动共用同一条按帧合并**（ADR-0079）：拖动边框时事件会排队，逐次跑一次
    // 8–11 ms 的 `updateRowWindow()` 会把光标拖住；16 ms 的单次表把排队的那几个合成一次，
    // 回调读的是最终宽度（布局这时也已跑完，不会拿到上一档的旧宽度）。
    // 实测：同一轮里挤 8 个 resize 时，重算 8 → 3 次（300 行夹具）。
    if (windowsRows()) {
        scheduleScrollUpdate();
    }
}

bool TimelineWindow::layoutHoldsEditCard() const
{
    // 判据：**布局里现在还挂着这一行此刻该有的那张编辑卡**吗？
    //
    // 不能拿 `m_editTextEdit` 当判据：那个指针在"编辑卡被换掉"之后会留在原地（等
    // `deleteLater()`），也可能已经被上一轮清空——两种情况下它都不能回答"现在还在不在"。
    // 只认布局：被 `retireNow()` 换掉的卡会立刻摘出布局，而"复用编辑卡"的那些轮次它一直都在。
    //
    // 比的是**此刻该有的身份键**（含"正在预览的附件"）：编辑卡里插一张图之后键就变了，
    // 布局里那张还是旧键、这一轮会被换掉，所以这里必须说"没有"。
    if (!m_edit.active()) {
        return false;
    }
    const TimelineRow edited = rowForKey(m_edit.storedKey());
    if (edited.index < 0) {
        return false; // 那一行已经不在了（`reload()` 里另有一步处理这种情形）
    }
    const QString key = currentRowKey(edited);
    for (int i = 0; i < m_listLayout->count(); ++i) {
        QWidget *row = m_listLayout->itemAt(i) != nullptr ? m_listLayout->itemAt(i)->widget()
                                                          : nullptr;
        if (row != nullptr && row->property("jiweiRowEditing").toBool()
            && row->property("jiweiRowKey").toString() == key) {
            return true;
        }
    }
    return false;
}















void TimelineWindow::reorderVisibleRows(const QVector<QWidget *> &orderedRows)
{
    // 可见行的布局项，按当前顺序
    QVector<QLayoutItem *> visibleItems;
    for (int i = 0; i < m_listLayout->count(); ++i) {
        QLayoutItem *item = m_listLayout->itemAt(i);
        QWidget *widget = item != nullptr ? item->widget() : nullptr;
        if (widget != nullptr && !widget->isHidden()) {
            visibleItems.append(item);
        }
    }
    if (visibleItems.size() != orderedRows.size()) {
        // 数据不一致（不该发生）：退回"逐个插到目标位置"，至少顺序是对的
        for (int target = 0; target < orderedRows.size(); ++target) {
            QWidget *rowWidget = orderedRows.at(target);
            if (m_listLayout->indexOf(rowWidget) == targetIndexForVisible(target)) {
                continue;
            }
            m_listLayout->removeWidget(rowWidget);
            m_listLayout->insertWidget(targetIndexForVisible(target), rowWidget);
        }
        return;
    }

    // 顺序已经一致就一个布局项都不动。这一条是 400 行刷新能停在毫秒级的关键：下面那段
    // "全部摘出再插回"即便不碰控件，400 行的项指针搬移也不是白给的，而绝大多数刷新
    // （新增一条、改一条内容、数据监视器 tick）**行的顺序根本没变**。
    //
    // 安全前提：**挂载**已经由调用方在进来之前做完了（`buildRows()` 里逐行 `claim()` 之后
    // 自己挂载）。此处只负责顺序，不再承担"把新行挂上去"的职责，所以这里提前返回不会
    // 让任何行漏挂——这正是此前那条"顺序没变就 return"出事的原因，现在职责分开了。
    bool sameOrder = true;
    for (int i = 0; i < visibleItems.size(); ++i) {
        if (visibleItems.at(i)->widget() != orderedRows.at(i)) {
            sameOrder = false;
            break;
        }
    }
    if (sameOrder) {
        return;
    }

    // 换位：把这些项从布局里摘出来（`takeAt` 只动布局项），再按目标顺序插回**可见行的槽位**。
    // 控件本身一直留在原父控件、可见状态不变，所以不会触发它们的重绘。
    for (QLayoutItem *item : std::as_const(visibleItems)) {
        const int index = m_listLayout->indexOf(item);
        if (index >= 0) {
            m_listLayout->takeAt(index);
        }
    }
    for (int target = 0; target < orderedRows.size(); ++target) {
        QWidget *rowWidget = orderedRows.at(target);
        for (QLayoutItem *item : std::as_const(visibleItems)) {
            if (item->widget() != rowWidget) {
                continue;
            }
            m_listLayout->insertItem(targetIndexForVisible(target), item);
            break;
        }
    }
}



int TimelineWindow::targetIndexForVisible(int visibleIndex) const
{
    // "第 visibleIndex 个可见行"应当待的布局下标。
    // 从 0 扫到可见行数 = visibleIndex 的那个位置；可见行不够（要插在最后）时**落在下档之前**。
    int seen = 0;
    for (int i = 0; i < m_listLayout->count(); ++i) {
        QWidget *existing = m_listLayout->itemAt(i)->widget();
        if (existing == nullptr || existing->isHidden()) {
            continue;
        }
        if (seen == visibleIndex) {
            return i;
        }
        ++seen;
    }
    // 可见行不够时**不能直接返回 count()**：布局末尾还挂着下档空档，插到它后面就等于把
    // 这一屏的行全推到整列末尾（行确实建了、也确实 isVisible，但落在大空档下面，用户看到
    // 的是空白）。实测：48 行的目标首次打开时间线整屏空白，`--timeline-window-probe` 的
    // `built=11`、截图里一行都没有，控件几何是 `y=3661`（= 下档高度）；切一次筛选（行数
    // 掉到 40 以下、走"整列全建"那条路，空档被撤掉）才突然出现。
    //
    // 判据用**下档对象本身**在布局里的下标，而不是"最后一个可见行 +1"：可见行不足时
    // 中间可能还夹着被隐藏的旧行（它们不占位、也不参与顺序）。
    if (m_bottomSpacer != nullptr) {
        const int bottomIndex = m_listLayout->indexOf(m_bottomSpacer);
        if (bottomIndex >= 0) {
            return bottomIndex;
        }
    }
    return m_listLayout->count();
}

int TimelineWindow::visibleRowCount() const
{
    int count = 0;
    for (int i = 0; i < m_listLayout->count(); ++i) {
        QWidget *existing = m_listLayout->itemAt(i)->widget();
        if (existing != nullptr && !existing->isHidden()) {
            ++count;
        }
    }
    return count;
}

QWidget *TimelineWindow::buildEntryRow(const TimelineRow &row, bool editing, const QString &rowKey,
                                       const QString &storedKey, quint64 digest,
                                       const attachment_rows::Plan &attachmentLayout)
{
    auto *rowWidget = new QWidget(m_listContainer);
    Theme::setTransparentBackground(rowWidget);
    auto *rowLayout = new QHBoxLayout(rowWidget);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(0);

    rowLayout->addWidget(new TimelineRail(kindColor(row.type), rowWidget));
    rowLayout->addSpacing(kRailGap);

    auto *card = new HoverCardFrame(rowWidget);
    card->setShadowStyle(ThemeColor::CardBackground, kCardRadius, kShadowMargin);
    auto *cardLayout = new QVBoxLayout(card);
    // 内边距 = contentStack 外边距 16 + 阴影余量（本体因此正好是"内容 + 32"）
    cardLayout->setContentsMargins(kCardPadding + kShadowMargin, kCardPadding + kShadowMargin,
                                   kCardPadding + kShadowMargin, kCardPadding + kShadowMargin);
    cardLayout->setSpacing(0);
    rowLayout->addWidget(card, 1);

    buildCardBody(row, editing, card, digest, storedKey, attachmentLayout);

    // **只有探针读的三样**（架构审查候选 06）：图片路径表、分类、整段正文。生产里没有读者，
    // 而正文与图片路径是两份文本副本——所以只在探针存在的进程里挂。探针晚到时由
    // `TimelineProbes::attachRow()` 从计划里补挂（见 `probes/TimelineProbes.cpp`）。
    if (m_probes != nullptr) {
        rowWidget->setProperty("jiweiRowImages", imagePathsOf(row.attachments));
        // 分类与内容各挂一份：身份键现在**还含附件**，"从键里切出内容/分类"那种读法从此会切错
        // （内容里也可以有换行），探针要报这两样就直接读属性，别再自己解析键的格式。
        rowWidget->setProperty("jiweiRowType", row.type);
        rowWidget->setProperty("jiweiRowContent", row.content);
    }
    // 行下标：退役窗口外的池行时，先按它找回计划位置（不再依赖身份键），再拿键核对一次。
    rowWidget->setProperty("jiweiRowIndex", row.index);
    // 这一行建的是哪种卡片体（普通 / 编辑）。**必须**挂上去：同一条数据的两种形态说的是
    // 同一个身份，`buildRows()` 靠它判断"池子里这个控件能不能接这一轮的形态"。
    rowWidget->setProperty("jiweiRowEditing", editing);
    // 这一行**呈现形态**里"丢了哪些附件"的指纹（票 08）：文件在不在不是数据身份（见
    // `timelineRowKey`），但"丢了一张图"会改变这一行该画什么。`buildRows()` 拿它与当前值比，
    // 不同就把控件换掉重建——不复用的话，文件刚被删掉/刚被重新定位这件事界面上什么都看不出来。
    rowWidget->setProperty("jiweiRowMissing", missingShapeOf(row, editing));
    // 身份键：生产里**只有编辑卡**要它（`layoutHoldsEditCard()` 认"布局里还是不是当前这张
    // 编辑卡"）；普通行的键只在探针报告里读，所以生产不挂（候选 06）。
    if (editing || m_probes != nullptr) {
        rowWidget->setProperty("jiweiRowKey", rowKey);
    }
    if (m_probes != nullptr) {
        m_probes->noteRowBuilt(rowWidget); // 探针：新建了一行（>0 = 没有复用）+ 装上重绘计数器
    }

    // 右键菜单：编辑 / 删除（挂在 contentBorder 上）。
    // **捕获身份键而不是行内容**：行控件会被复用，若把 `row` 按值捕进来，删除一条之后
    // 它在别的行上的 `index` 就是错的（indices 会整批移位）。动作触发时按主键去
    // 当前 `m_rows` 里查。
    //
    // 键取**存储态**那份（计划里已经算好传进来）：查的是 `m_rows` 里的记录，而编辑卡那份键
    // 含"正在预览的附件"，在 `m_rows` 里本来就查不到。这里不再重算（架构审查候选 05）。
    card->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(card, &QWidget::customContextMenuRequested, this,
            [this, card, storedKey](const QPoint &pos) {
                const TimelineRow current = rowForKey(storedKey);
                if (current.index >= 0) {
                    showEntryMenu(card->mapToGlobal(pos), current);
                }
            });
    return rowWidget;
}

TimelineRow TimelineWindow::rowForKey(const QString &key) const
{
    // **先查索引**（架构审查候选 05）：右键一次是 O(1) 的哈希查找，不再为 `m_rows` 的每一行
    // 重算一把键。索引里的键都来自当前计划（`buildRows()` 里算好的 `storedKey`）。
    const auto found = m_storedKeyIndex.constFind(key);
    if (found != m_storedKeyIndex.constEnd()) {
        const int index = found.value();
        if (index >= 0 && index < m_rowPlan.size() && m_rowPlan.at(index).storedKey == key) {
            return rowOf(m_rowPlan.at(index));
        }
        // 索引与计划不一致（理论上不该有）：落到下面的回退，宁可多扫一遍也别返回错行。
    }

    // **回退**：这一行不在当前计划里——被筛选筛掉了、编辑中的行被筛掉了、或计划还没建出来。
    // 这三种情形下"索引里没有"不等于"这一行已经不在了"，所以仍按存储态键扫 `m_rows`。
    // 计数只为探针：一次回退 = 每个候选一把键（O(n × 正文)）；索引命中时为 0。
    ++m_rowForKeyFallbacks;
    for (const TimelineRow &candidate : m_rows) {
        ++m_rowForKeyKeyComputes;
        if (timelineRowKey(candidate) == key) {
            return candidate;
        }
    }
    return TimelineRow{}; // index 保持 -1：调用方据此跳过（这一行已经不在了）
}

QString TimelineWindow::currentRowKey(const TimelineRow &row) const
{
    if (!m_edit.ownsRow(row.index)) {
        return timelineRowKey(row);
    }
    // 编辑中那一行的键按"正在预览的样子"算（口径在 `TimelineRows.h` 的 `previewRowKey`，
    // 那里是纯函数、有测试）：这里只负责把"这一行 + 它手上的图片"喂进去。
    return previewRowKey(row, m_edit.keptAttachments(), m_edit.pendingAttachments());
}



QWidget *TimelineWindow::buildCardBody(const TimelineRow &row, bool editing, HoverCardFrame *card,
                                       quint64 digest, const QString &storedKey,
                                       const attachment_rows::Plan &attachmentLayout)
{
    const Theme &theme = Theme::current();
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());

    // 时间戳（12px TextTertiary，下留白 8）
    auto *timeText = new QLabel(formatTimestamp(row.timestamp), card);
    timeText->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; border: none;"
                                          " background: transparent;")
                                .arg(theme.textTertiary.name()));
    cardLayout->addWidget(timeText);
    cardLayout->addSpacing(8);

    if (!editing) {
        if (!row.content.isEmpty()) {
            // 正文：**换行按"任意位置可断"**（`QLabel` 的换行只断词，超长英文词会跑出卡片），
            // **最多 `kCardTextMaxLines` 行**，多出来的以 `…` 收尾并给一行「展开全文 / 收起」。
            // 展开状态按**便宜估高摘要**记在窗口上（`m_expandedCards`，候选 11），卡片重建
            // / 切筛选 / 搜索后还在。这里直接用计划传下来的摘要，不再造身份键。
            auto *contentText = new CardText(card);
            contentText->setObjectName(QStringLiteral("jiweiCardContent"));
            contentText->setMaxLines(kCardTextMaxLines);
            contentText->setText(row.content);
            contentText->setExpanded(m_expandedCards.contains(digest));
            connect(contentText, &CardText::toggleRequested, this, [this, digest, contentText]() {
                // **就地换形态**（不重建列表）：行的身份键里没有"展开没展开"这一项，而
                // `RowHost` 按身份键复用行——重建一次并不会重新建这张卡（第一版就这么写的，
                // 点了没反应）。展开状态仍然记在窗口上（`m_expandedCards`），卡片哪天真被重建
                // （改内容、切筛选）时还认得它。
                //
                // 冻住重绘 → 改 → 把布局当场算完 → 放开（`layout_settle`，与目标卡片的展开
                // 共用那一份）。不这么做就会**闪一下**：自绘正文先被标脏，而布局要等下一轮
                // 才把它撑高，于是第一帧画的是"多出来的那几行挤在收起时那个矮盒子里"。
                // 实测判据见 `--card-toggle-paints`：一次开关里正文画两次，第一次它自己还只有
                // 收起时那么高。
                const bool expand = !m_expandedCards.contains(digest);
                layout_settle::withoutIntermediateFrame(contentText, [this, digest, expand,
                                                                     contentText]() {
                    if (expand) {
                        m_expandedCards.insert(digest);
                    } else {
                        m_expandedCards.remove(digest);
                    }
                    contentText->setExpanded(expand);
                });
            });
            cardLayout->addWidget(contentText);
            cardLayout->addSpacing(8);
        }

        if (!row.attachments.isEmpty()) {
            // 附件区：**缩略图排（图片/视频）+ 行（语音 / 其它文件与一切丢失的附件）**。
            // 分流、组内顺序、行序（**按添加顺序混排**）都归 `attachment_area::plan`（唯一判据，
            // 见 ADR-0042）——丢了的任何类别一律成行，所以"文件不在了"既不会静默不显示、
            // 也不会静默摘掉；一处实现，三个渲染点不会各说一套。
            //
            // **溢出机制是本窗口的事**（两条方言都是用户点名的，不属于组装本身）：
            // 缩略图排按"三行、每行几张按宽度算"（`collapsedThumbnailLimit`）收起、行区最多
            // 3 行，超出的由 `assemble` 交回（已 hide），末尾给一行「展开更多」；展开状态按
            // **便宜估高摘要**记在窗口上（`m_expandedAttachments`，候选 11），卡片重建之后
            // 还认得。移除/重定位仍用存储态身份（`storedKey`），那是真键才做的事。
            QList<attachment_area::Entry> entries;
            entries.reserve(row.attachments.size());
            for (const TimelineAttachment &attachment : row.attachments) {
                entries.append(attachment_area::entryOfAttachment(
                    attachment, attachmentFileFacts(attachment),
                    [this, storedKey, attachment]() {
                        removeAttachmentFromEntry(storedKey, attachment);
                    },
                    [this, storedKey, attachment]() {
                        relocateAttachment(storedKey, attachment);
                    }));
            }
            // 分组直接读计划里那份**唯一结果**（候选 03）：估高用的是它，卡片摆的也是它。
            // 不再让 `attachment_area::plan` 按 `row.attachments` 重新推一遍——那样坏图片
            // 会被重新放进缩略图组（`ImageStrip` 建不出它），估高却算了一行。
            attachment_area::Plan grouped;
            grouped.thumbnails.reserve(attachmentLayout.thumbnailCount());
            for (const attachment_geometry::Item &item : attachmentLayout.thumbnails) {
                if (item.attachmentIndex >= 0 && item.attachmentIndex < entries.size()) {
                    grouped.thumbnails.append(entries.at(item.attachmentIndex));
                }
            }
            grouped.rows.reserve(attachmentLayout.rowCount());
            for (int attachmentIndex : attachmentLayout.rows) {
                if (attachmentIndex >= 0 && attachmentIndex < entries.size()) {
                    grouped.rows.append(entries.at(attachmentIndex));
                }
            }

            attachment_area_view::Options options;
            options.thumbWidth = kThumbWidth;
            options.thumbHeight = kThumbHeight;
            options.thumbBackground = ThemeColor::HoverColor;
            options.removable = false; // 卡片是"读"的一侧：缩略图只读（没有 ×）
            options.maxThumbnails = collapsedThumbnailLimit(m_listContainer);
            options.maxRows = kAttachmentRowRows;
            const attachment_area_view::Assembled assembled = attachment_area_view::assemble(
                entries, options, m_context, this, &playback(), playbackOwner(), &m_imageThumbs,
                &m_mediaFacts, m_videoThumbs.asyncProvider(), &grouped);

            if (assembled.thumbnails != nullptr || assembled.rows != nullptr) {
                // 展开态按**便宜估高摘要**记在窗口上（`m_expandedAttachments`，候选 11），
                // 卡片重建之后还认得它——而 `assemble` 交回来的两块内容默认是**收起态**
                // （超限的那些已藏好）。所以展开态在这里当场复原：把超限项放出来（收起态
                // 什么都不用做）。
                const bool expanded = m_expandedAttachments.contains(digest);
                if (expanded) {
                    for (QWidget *item : std::as_const(assembled.overflowItems)) {
                        item->setVisible(true);
                    }
                }

                auto *area = new QWidget(card);
                Theme::setTransparentBackground(area);
                auto *column = new QVBoxLayout(area);
                column->setContentsMargins(0, 0, 0, 0);
                // 间距全部由每一项自己让出（缩略图是项边距、行是自身的下边距），容器不设 spacing。
                column->setSpacing(0);
                if (assembled.thumbnails != nullptr) {
                    column->addWidget(assembled.thumbnails);
                }
                if (assembled.rows != nullptr) {
                    column->addWidget(assembled.rows);
                }

                if (!assembled.overflowItems.isEmpty()) {
                    // **就地换形态**（不重建列表，与正文那一行同一条理由）：行的身份键里没有
                    // "附件收没收起来"这一项，重建一次不会重画这张卡。展开状态仍记在窗口上。
                    auto *more = new LinkRow(area);
                    more->setObjectName(QStringLiteral("jiweiAttachmentMore"));
                    more->setText(attachmentMoreLabel(expanded, assembled.overflowItems.size()));
                    more->setClickHandler([this, digest, more, items = assembled.overflowItems,
                                           strip = assembled.thumbnails]() {
                        const bool expand = !m_expandedAttachments.contains(digest);
                        // 冻住重绘 + 当场算完（与「展开全文」共用那一份）：一次开关只画一帧。
                        layout_settle::withoutIntermediateFrame(more, [&]() {
                            if (expand) {
                                m_expandedAttachments.insert(digest);
                            } else {
                                m_expandedAttachments.remove(digest);
                            }
                            for (QWidget *item : items) {
                                item->setVisible(expand);
                            }
                            if (strip != nullptr) {
                                // 缩略图排的高度是 `ImageStrip` 写死的固定值（隐藏的项不占位置，
                                // 但固定高度要按当前可见的那几项重钉一次）。
                                strip->pinHeightForWidth(strip->width());
                            }
                            more->setText(attachmentMoreLabel(expand, items.size()));
                        });
                    });
                    column->addWidget(more);
                }
                cardLayout->addWidget(area);
            }
        }
        return card;
    }

    // 行内编辑：整支编辑卡体在 `buildEditCardBody` 那一册里
    //（架构审查候选 3：它与普通卡片是两件不同的事——卡片读的是快照里那份附件，编辑卡摆的是
    // "已存 + 本次新加 + 丢失的"三种来源；混在一个函数里，改哪一边都要穿过另一边的细节）。
    return buildEditCardBody(row, card);
}

QWidget *TimelineWindow::buildEditCardBody(const TimelineRow &row, HoverCardFrame *card)
{
    const Theme &theme = Theme::current();
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());

    // 编辑卡会被重建（附件一变就要重建：附件是身份的一部分，见 `currentRowKey`），而重建时
    // **用户已经打进去的文字必须留着**——否则"先写几句、再插一张图"就把刚写的内容吞了。
    // 旧编辑器如果还在（`QPointer` 会在它真被销毁时自动置空，所以不会读到悬空对象），
    // 就用它当前的文本；否则（首次进编辑态）用记录里的原内容。守卫归编辑会话所有，
    // A 取消后进 B 的编辑时它已经被清掉——上一条的文字不会串过来。
    const QString editText = m_edit.draftText(row.content);
    m_editTextEdit = new TimelineTextEdit(
        [this](const QList<QImage> &images) {
            // 粘贴/拖入的图片与"添加附件"走同一条待存管道（顺序也接在末尾），所以"刚挂上一张图
            // 之后还能接着在末尾打字"这件事也只有一处要管（`attachToList` 交还光标）。
            // 不必再置"附件变过"的标记：附件进了行的身份，下一轮自然换一张新卡。
            attachToList(pendingImages(images), m_edit.mutablePendingAttachments(), true);
        },
        card);
    m_editTextEdit->setPlainText(editText);
    m_edit.setEditor(m_editTextEdit);
    // 编辑卡的输入框同样接得住拖进来的文件（票 07）：落点是**这一条记录**的待存列表。
    // 今天拖一张图进来也是这样挂到这条记录上的，"与今天拖图片的手感一致"就是这一条。
    m_editTextEdit->setFileSink([this](const QStringList &files) { addEditFiles(files); });
    m_editTextEdit->setSaveHandler([this]() { saveEdit(); });
    m_editTextEdit->setEscapeHandler([this]() {
        if (m_dictation && m_dictation->isBusy()) {
            m_dictation->cancel();
            return;
        }
        cancelEdit();
    });
    m_editTextEdit->setEnterSaves(false);
    m_editTextEdit->setStyleSheet(QStringLiteral("QTextEdit { background: transparent; color: %1;"
                                                " font-size: 14px; border: none; }")
                                     .arg(theme.textPrimary.name()));
    m_editTextEdit->setAutoGrow(20, 0, kEditTextMaxHeight);
    // 编辑卡的听写按钮在**底排录音右边**（用户要求）：框内那颗让位，操作带收回，
    // 提示也改到底排（见 `showDictationHint`）。
    m_editTextEdit->setDictationButtonExternal(true);
    cardLayout->addWidget(m_editTextEdit);
    wireDictation(m_editTextEdit);
    cardLayout->addSpacing(8);

    // 编辑卡同样**整张卡**都是接收面：落点是**这一条记录**的待存列表（与文本框那条 sink 一样）
    attachment_drop_target::install(
        card, [this](const QStringList &files) { addEditFiles(files); },
        [this](const QList<QImage> &images) {
            attachToList(pendingImages(images), m_edit.mutablePendingAttachments(), true);
        });
    // 探针按名字找它（"拖到卡上"那一条要投给卡片，而不是文本框）：与添加面板那张卡对称
    card->setObjectName(QStringLiteral("jiweiEditCard"));

    // 附件区（缩略图排 + 行区）：两块都由 `AttachmentAreaView` 摆好（分流 / 顺序 / 键一处，
    // 见 ADR-0042），这里按原次序包上"最多 3 行、超出的在它自己那块里滚"的容器——
    // 编辑卡是"干活"的一面，溢出是滚而不是收起（与卡片那一处的方言不同）。
    appendEditAttachmentAreas(cardLayout, card);

    // 底部：添加附件 / 录音（左）| 听写（**整行正中**）| 取消 / 保存（右）。
    // 编辑态按钮用的是写死的 #F3F4F6 / #4B5563；听写图标与录音已互换（听写=麦克风、录音=波形）。
    auto *buttons = new QWidget(card);
    Theme::setTransparentBackground(buttons);
    auto *buttonsGrid = new QGridLayout(buttons);
    buttonsGrid->setContentsMargins(0, 8, 0, 0);
    buttonsGrid->setHorizontalSpacing(0);
    buttonsGrid->setVerticalSpacing(0);

    auto *leftGroup = new QWidget(buttons);
    Theme::setTransparentBackground(leftGroup);
    auto *leftLayout = new QHBoxLayout(leftGroup);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);

    auto *addAttachmentButton = new HoverScaleButton(leftGroup);
    addAttachmentButton->setFixedSize(36, 36);
    addAttachmentButton->setCursor(Qt::PointingHandCursor);
    addAttachmentButton->setToolTip(QStringLiteral("添加附件（图片 / 视频 / 其它文件）"));
    addAttachmentButton->setIconSize(QSize(16, 16));
    addAttachmentButton->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: none;"
                                                     " border-radius: 8px; }")
                                          .arg(Theme::color(ThemeColor::Gray100).name()));
    setThemedIcon(addAttachmentButton, QString::fromUtf8(session_icons::kFolderIcon), ThemeColor::Gray600, 16);
    connect(addAttachmentButton, &QPushButton::clicked, this, [this]() {
        addEditFiles(pickAttachmentFiles());
    });
    leftLayout->addWidget(addAttachmentButton);
    leftLayout->addSpacing(8);

    // 录音（票 09）：行内编辑卡里也有**一颗**——与添加面板同一条管道（同一个录音会话、同一个
    // 录音栏控件），只是落点是这一条记录的待存列表。编辑卡会被换成新的，所以每次建卡都重新登记
    // 一栏（会话里 `QPointer` 会把退役的那一栏自动丢掉）。
    auto *editVoiceBar = new VoiceRecordBar(leftGroup);
    editVoiceBar->setProperty("jiweiVoiceTarget",
                              QString::fromLatin1(voice_recording::entryPointName(
                                  voice_recording::EntryPoint::Edit)));
    editVoiceBar->setHandlers(
        [this]() { m_voice.start(voice_recording::EntryPoint::Edit); },
        [this]() { m_voice.stop(); });
    m_voice.registerBar(editVoiceBar, voice_recording::EntryPoint::Edit);
    leftLayout->addWidget(editVoiceBar);

    // 听写（票 03）：整行正中，与录音同一排（框内那颗已让位，见上面的
    // `setDictationButtonExternal`）。三处入口仍是同一个控件、同一套开始/停止语义。
    auto *centerGroup = new QWidget(buttons);
    Theme::setTransparentBackground(centerGroup);
    auto *centerLayout = new QHBoxLayout(centerGroup);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(0);
    auto *editDictationButton = new DictationButton(centerGroup);
    editDictationButton->setDiameter(40); // 同行按钮 36：听写稍微大一点
    editDictationButton->setState(DictationButton::State::Unavailable,
                                  QStringLiteral("语音听写不可用"));
    editDictationButton->setHandlers([this]() { startDictation(m_editTextEdit); },
                                     [this]() { stopDictation(); });
    centerLayout->addWidget(editDictationButton);
    m_editDictationButton = editDictationButton;
    // 提示是覆盖层：父级是整张卡（能盖住按钮上方），不进底排布局。
    m_editHint = new FloatingHint(card);

    auto *rightGroup = new QWidget(buttons);
    Theme::setTransparentBackground(rightGroup);
    auto *rightLayout = new QHBoxLayout(rightGroup);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);

    auto *cancelButton = textButton(QStringLiteral("取消"), 70, 36, 10,
                                    Theme::color(ThemeColor::Gray100),
                                    Theme::color(ThemeColor::Gray600), 14, rightGroup);
    connect(cancelButton, &QPushButton::clicked, this, &TimelineWindow::cancelEdit);
    rightLayout->addWidget(cancelButton);
    rightLayout->addSpacing(10); // 取消按钮外边距 0,0,10,0

    auto *saveButton = textButton(QStringLiteral("保存"), 70, 36, 10,
                                  Theme::color(ThemeColor::StatusGreen), Qt::white, 14, rightGroup);
    connect(saveButton, &QPushButton::clicked, this, &TimelineWindow::saveEdit);
    rightLayout->addWidget(saveButton);
    // 编辑态的两颗按钮：探针点它们（与用户点击完全同一条路径），不在探针里另写保存逻辑
    m_editCancelButton = cancelButton;
    m_editSaveButton = saveButton;

    // 左右两组同宽、两侧等分弹性空间：中间那颗因此落在整行的正中心。
    buttonsGrid->addWidget(leftGroup, 0, 0, Qt::AlignLeft | Qt::AlignVCenter);
    buttonsGrid->addWidget(centerGroup, 0, 1, Qt::AlignCenter);
    buttonsGrid->addWidget(rightGroup, 0, 2, Qt::AlignRight | Qt::AlignVCenter);
    const int sideWidth = qMax(leftGroup->sizeHint().width(), rightGroup->sizeHint().width());
    buttonsGrid->setColumnMinimumWidth(0, sideWidth);
    buttonsGrid->setColumnMinimumWidth(2, sideWidth);
    buttonsGrid->setColumnStretch(0, 1);
    buttonsGrid->setColumnStretch(2, 1);

    cardLayout->addWidget(buttons);
    // 底排那颗按钮是刚建的（`wireDictation` 跑在它之前）——在这里把状态摆对。
    refreshDictationButtons();
    return card;
}

void TimelineWindow::appendEditAttachmentAreas(QVBoxLayout *cardLayout, QWidget *card)
{
    // 编辑卡摆的是**两种出处混排**的一批附件：已存（还留着的那些）+ 本次新加（待存）。
    // 顺序 = 已存在前、新加在后（输入顺序）——与"保存时留下的留在原位、新加的接在末尾"一致。
    //
    // 两个动作的落点都是**先改手上那份列表**（真正落盘在"保存"那一步）：已存的走
    // `removeKeptAttachment`（自产且文件还在的先问一句）、新加的走 `removePendingAttachment`
    // （只有已落盘的录音要问）；"重新定位"在编辑卡里**立刻写盘**（它是一次修复，不是一次编辑）。
    //
    // 溢出（超出 3 行的那些）归本窗口：两块各包一层 `CappedScrollArea`（"最多 3 行、超出的
    // 在它自己那块里滚"）——与卡片那一处的"收起 + 展开更多"是不同的方言（两条都是用户点名的，
    // 见 ADR-0042）；组装那一步只交"两块内容"。
    QList<attachment_area::Entry> entries;
    entries.reserve(m_edit.keptAttachments().size() + m_edit.pendingAttachments().size());
    const QSize geometryBox(kThumbWidth, kThumbHeight);
    for (const TimelineAttachment &attachment : m_edit.keptAttachments()) {
        const attachment_file_facts::Facts file = attachmentFileFacts(attachment);
        // 编辑卡是"看得见的一档"，可以在这里问一次缩略图几何（卡片那一侧读的是计划里的
        // 同一份结果）：坏图片 / 坏视频因此也进**行区**，不再在缩略图排里静默消失。
        const attachment_rows::Facts geometry =
            attachmentGeometryFacts(attachment, file, geometryBox);
        entries.append(attachment_area::entryOfAttachment(
            attachment, file, [this, attachment]() { removeKeptAttachment(attachment); },
            [this, attachment]() { relocateAttachment(m_edit.storedKey(), attachment); },
            !geometry.exists || geometry.readiness != attachment_rows::Readiness::Unmeasured,
            geometry.body));
    }
    for (int i = 0; i < m_edit.pendingAttachments().size(); ++i) {
        // 下标是**建卡那一刻**的：附件一变本卡就重建（身份键里含附件，见 `currentRowKey`），
        // 所以回调里这个下标仍指着同一项。
        entries.append(attachment_area::entryOfPending(m_edit.pendingAttachments().at(i), [this, i]() {
            // 票 03：移除一项待存视频时，先把编辑卡上还没送达的取帧请求摘掉（整个缩略图排
            // 反正要随这张卡退役；控件走 deleteLater，不能等它析构才取消）。
            if (auto *strip = findChild<ImageStrip *>(QStringLiteral("jiweiEditImageArea"))) {
                strip->cancelPendingFrames();
            }
            removePendingAttachment(m_edit.mutablePendingAttachments(), i);
            rebuildList();
        }));
    }

    attachment_area_view::Options options;
    options.thumbWidth = kThumbWidth;
    options.thumbHeight = kThumbHeight;
    options.thumbBackground = ThemeColor::Gray100; // 编辑态的缩略图底色
    options.removable = true;                      // 编辑卡每一项都能删（右上角 ×）
    options.removeSide = 24;
    options.removeRadius = 3;
    options.removeFontSize = 16;
    // `imageThumbnails` 不再是 nullptr（候选 05）：编辑卡的已存图仍**当场解**（ADR-0044 的
    // 裁切口径不变），但按 `(绝对路径, 180x120)` 命中窗口级备忘——同一张图在编辑卡重建
    // （加/删附件、数据 tick）时不再重新解码、也不再重新缩一次。
    const attachment_area_view::Assembled assembled = attachment_area_view::assemble(
        entries, options, m_context, card, &playback(), playbackOwner(), &m_imageThumbs,
        &m_mediaFacts, m_videoThumbs.asyncProvider());

    if (assembled.thumbnails != nullptr) {
        assembled.thumbnails->setObjectName(QStringLiteral("jiweiEditImageArea"));
        auto *imageScroll = new CappedScrollArea(card);
        imageScroll->setObjectName(QStringLiteral("jiweiEditImageScroll"));
        imageScroll->setMaxRows(attachment_preview_area::kMaxVisibleRows,
                                kThumbHeight + kPreviewItemMargin);
        imageScroll->setContent(assembled.thumbnails, [strip = assembled.thumbnails](int width) {
            strip->pinHeightForWidth(width);
            return strip->height();
        });
        cardLayout->addWidget(imageScroll);
    }
    if (assembled.rows != nullptr) {
        assembled.rows->setObjectName(QStringLiteral("jiweiEditFileArea"));
        auto *fileScroll = new CappedScrollArea(card);
        fileScroll->setObjectName(QStringLiteral("jiweiEditFileScroll"));
        fileScroll->setMaxRows(attachment_preview_area::kMaxVisibleRows,
                               attachment_row_chassis::kRowHeight + attachment_row_chassis::kRowGap);
        fileScroll->setContent(assembled.rows, [rowsArea = assembled.rows](int) {
            const int needed =
                rowsArea->layout() != nullptr ? rowsArea->layout()->minimumSize().height() : 0;
            rowsArea->setFixedHeight(needed);
            return needed;
        });
        cardLayout->addWidget(fileScroll);
    }
}

void TimelineWindow::addPendingFiles(const QStringList &files)
{
    if (m_savingAttachments) {
        return;
    }
    // 拖放与"添加附件"按钮**共用这一条尾**（两处落点：添加面板 / 行内编辑卡）：它们只有
    // "文件从哪来"与"挂到哪一份列表"不同，归类、拦截与反馈必须一模一样——否则"拖进来能挂、
    // 挑进来挂不上"这类分裂必然出现。
    //
    // 归类、拦截与"收下的那些怎么变成待存项"都在**共用的待存管道**里
    // （`windows/AttachmentPipeline.h`，票 12）：快速记录窗走的是同一个函数，所以"挑得到、
    // 挂不上"这类分家不可能只在某一个窗口里出现。抽帧那一步由本窗口的备忘注入
    // （同一个视频在一次会话里只解一次）。
    const attachment_pipeline::PickedFiles picked =
        attachment_pipeline::pendingFromFiles(files);
    attachToList(picked.pending, m_pendingAttachments, false);
    reportRejectedFiles(picked.rejected);
}

void TimelineWindow::addEditFiles(const QStringList &files)
{
    if (m_savingAttachments) {
        return;
    }
    const attachment_pipeline::PickedFiles picked =
        attachment_pipeline::pendingFromFiles(files);
    attachToList(picked.pending, m_edit.mutablePendingAttachments(), true);
    reportRejectedFiles(picked.rejected);
}

void TimelineWindow::attachToList(const QList<PendingAttachment> &pending,
                                  QList<PendingAttachment> &target, bool restoreEditorFocus)
{
    if (m_savingAttachments) {
        return; // 保存期间待存列表是只读的（拖入 / 录音收尾都不许改它）
    }
    // **四个入口共用这一段**（拖文件 / 挑文件 / 粘贴位图 × 添加面板 / 行内编辑卡）：
    // "接在末尾 → 重建一次 → 把光标交还给新的编辑器"只有这一份实现，各写一份就会漂移
    // （一处忘了重建、一处忘了交还光标，都是静默的）。
    if (pending.isEmpty()) {
        return; // 一项都没收下：界面没有任何变化，不白重建一轮、不白重绘一帧
    }
    // 编辑卡这一轮会被**换成一张新卡**（附件进了行的身份），而用户的光标与焦点在旧那个编辑器上：
    // 换卡之后它们不会自己跟过去，刚挂上附件接着打字就会打到空处。所以先把光标位置记下来，
    // 重建之后交给新的编辑器。添加面板那一路不用（它的输入框没有被换掉）。
    const int caret = restoreEditorFocus && m_editTextEdit != nullptr
                          ? m_editTextEdit->textCursor().position()
                          : -1;
    const int firstNew = target.size();
    target += pending;
    // **添加面板这一路只需要动预览的那一格**（候选 05b）：待存项不进时间线的行身份，
    // 添加一条附件不会改变任何一条已存记录的计划/行控件。此前为了刷新预览整份
    // `rebuildList()`（20k 行约 10.7–16.2 ms），候选 05 又退成"整排 `setPending` 重装"
    // （第 N 张要建 N 个控件，O(N²)）；现在逐项 `insertPending`，加一张只新建它自己那一格。
    // 编辑卡那一路仍走重建——附件是那一行身份的一部分，换卡是既有语义。
    if (&target == &m_pendingAttachments && m_inputPreview != nullptr) {
        // 一批只 refresh 一次（N 张图不再触发 N 次滚动区重排）。磁盘图片的像素由后台补。
        m_inputPreview->insertPendingBatch(firstNew, pending);
        loadPendingPreviews(pending);
        return;
    }
    rebuildList();
    // 编辑卡已经按"已存 + 待存"的身份重建过一次；磁盘图片的占位格现在才在控件树里。
    loadPendingPreviews(pending);
    if (caret >= 0 && m_editTextEdit != nullptr) {
        QTextCursor cursor = m_editTextEdit->textCursor();
        cursor.setPosition(qMin(caret, m_editTextEdit->toPlainText().size()));
        m_editTextEdit->setTextCursor(cursor);
        m_editTextEdit->setFocus();
    }
}

void TimelineWindow::loadPendingPreviews(const QList<PendingAttachment> &pending)
{
    if (m_imageLoader != nullptr) {
        m_imageLoader->loadPreviews(pending);
    }
}

void TimelineWindow::applyPendingPreview(quint64 token, const QImage &preview)
{
    if (preview.isNull()) {
        return;
    }
    // 同一个窗口的添加面板与编辑卡**不会同时**有内容（startEdit 先收起面板），但两份列表都
    // 按 token 查一遍：token 全局唯一，命中哪份就更新哪份，不必猜"现在该看哪份"。
    const int inputIndex = pendingIndexOfToken(m_pendingAttachments, token);
    if (inputIndex >= 0) {
        PendingAttachment &item = m_pendingAttachments[inputIndex];
        item.preview = preview;
        item.previewReady = true;
        if (m_inputPreview != nullptr) {
            // 控件按稳定键认项；这里只换那一格，不整排重装。
            m_inputPreview->setPendingPreview(pendingAttachmentKey(item), preview);
        }
    }
    const int editIndex = pendingIndexOfToken(m_edit.pendingAttachments(), token);
    if (editIndex >= 0) {
        PendingAttachment &item = m_edit.mutablePendingAttachments()[editIndex];
        item.preview = preview;
        item.previewReady = true;
        // 编辑卡是 `attachment_area_view::assemble()` 直接摆出来的，没有窗口级预览对象：
        // 按探针/回收共用的对象名找那一排，只换一格。
        if (auto *strip = findChild<ImageStrip *>(QStringLiteral("jiweiEditImageArea"))) {
            strip->setItemImage(pendingAttachmentKey(item), preview);
        }
    }
}

void TimelineWindow::rejectPendingPreview(quint64 token, const QString &path)
{
    bool removed = false;
    const int inputIndex = pendingIndexOfToken(m_pendingAttachments, token);
    if (inputIndex >= 0) {
        const QString key = pendingAttachmentKey(m_pendingAttachments.at(inputIndex));
        m_pendingAttachments.removeAt(inputIndex);
        if (m_inputPreview != nullptr) {
            m_inputPreview->removePending(key);
        }
        removed = true;
    }
    const int editIndex = pendingIndexOfToken(m_edit.pendingAttachments(), token);
    if (editIndex >= 0) {
        m_edit.mutablePendingAttachments().removeAt(editIndex);
        rebuildList();
        removed = true;
    }
    if (removed) {
        // 文件头过了、像素却解不开（截断 / 坏块）：与"扩展名是图片却解不开"同一句反馈，
        // 不把一格灰块留在待存区里让用户以为它挂上了。
        reportRejectedFiles({attachment_drop::RejectedFile{
            path, attachment_drop::DropVerdict::UndecodableImage}});
    }
}

bool TimelineWindow::removePendingAttachment(QList<PendingAttachment> &target, int index)
{
    if (m_savingAttachments) {
        return false;
    }
    // "删除一项"的规矩（自产且**已经落盘**的那一项先问一句、随后把文件删掉；图片还没落盘、
    // 引用型住数据目录之外，都不问）在共用的待存管道里（票 12）——两个窗口同一份实现。
    // 探针抑制模态框时按"点了确认"走：它点不了框，但那条判定与随后的删文件照跑
    // （与 `--debug-file-actions` 同一条约定）。
    // 返回"真的删了"：用户点了取消时调用方不该再动预览（候选 05b）。
    return attachment_pipeline::removePendingFromList(
        m_context.dataPath, target, index, [this]() {
            return m_suppressModals
                   || ConfirmDialog::askDestructive(this, removalConfirmTitle(),
                                                    selfProducedRemovalQuestion(),
                                                    QStringLiteral("移除"));
        });
}

bool TimelineWindow::removePendingFromPanel(const QString &key)
{
    if (m_savingAttachments) {
        return false;
    }
    // ✕ 回调用的是**稳定键**（候选 05b）：现场换回当前下标再走删一项的既有规矩；
    // 删成功才让预览拆那一格。用户取消确认时列表与控件都不动。
    const int index = pendingIndexOfKey(m_pendingAttachments, key);
    if (index < 0) {
        return false;
    }
    if (!removePendingAttachment(m_pendingAttachments, index)) {
        return false;
    }
    if (m_inputPreview != nullptr) {
        m_inputPreview->removePending(key);
    }
    return true;
}

void TimelineWindow::removeKeptAttachment(const TimelineAttachment &attachment)
{
    if (m_savingAttachments) {
        return;
    }
    // 编辑卡的四个落点（缩略图的 ✕、丢了的行、播放条、其它文件行）共用这一处：自产且文件还在的
    // 先问一句（它的文件会跟着没），**引用型与已经丢了的不问**（判定在 `keptAttachmentsAfterRemoval`）。
    //
    // **这一步先不动盘上那条记录**：真正落盘在"保存"那一步（`saveEdit` 交回的"要清哪些文件"），
    // 用户点"取消"退出编辑时条目与文件都该是原样。
    //
    // `m_suppressModals` 在这里**刻意不接**（与 `removePendingAttachment` 不同）：这条确认只有用户
    // 点得到——探针要动已存附件时走的是"直接改列表"那一条（见 `--debug-timeline-edit-probe` 的
    // `-remove`，那里明说不走 ✕ 回调就是因为这里会弹框）；接了旗子等于把"自产先问一句"悄悄变成不问。
    const QList<TimelineAttachment> remaining = keptAttachmentsAfterRemoval(
        m_edit.keptAttachments(), attachment, attachmentFileExists(attachment), [this]() {
            return ConfirmDialog::askDestructive(this, removalConfirmTitle(),
                                                  selfProducedRemovalQuestion(),
                                                  QStringLiteral("移除"));
        });
    m_edit.mutableKeptAttachments() = remaining;
    // 附件变了 → 身份跟着变，下一轮 `buildRows()` 会换一张编辑卡，那一项当场消失。
    rebuildList();
}

void TimelineWindow::attachRecordedVoice(voice_recording::EntryPoint point,
                                         const QString &relativePath)
{
    // 录完的那一项落到**按下录音的那一处**（添加面板 / 编辑卡各有一份待存列表）。
    // 它的路径是数据目录内的相对路径 → 核心认成"自产"（条目删了/用户取消时可以清）。
    const PendingAttachment recorded = pendingReference(AttachmentKind::kVoice, relativePath);
    switch (point) {
    case voice_recording::EntryPoint::Edit:
        attachToList({recorded}, m_edit.mutablePendingAttachments(), true);
        break;
    case voice_recording::EntryPoint::Input:
        attachToList({recorded}, m_pendingAttachments, false);
        break;
    case voice_recording::EntryPoint::Quick:
        // 快速记录窗那一栏由**那个窗口自己的会话**管（它不会走到这个函数：这里只接本窗口两个
        // 入口的收尾）。真走到了就按"没有主人"处理——**绝不留下没人引用的文件**。
        [[fallthrough]];
    case voice_recording::EntryPoint::None:
        // 收尾的时候"按下录音的那一处"已经不存在了（编辑被取消 / 面板关了）：那一段没有主人
        // ——**丢掉**它，不留没人引用的文件。
        QFile::remove(attachment_store::dataFileFullPath(m_context.dataPath, relativePath));
        break;
    }
}



void TimelineWindow::reportRejectedFiles(const QVector<attachment_drop::RejectedFile> &rejected)
{
    // 被拒的**唯一落点**：两条入口（拖放、文件对话框）与两处落点（添加面板、编辑卡）都走它。
    // "记下最近一次 + 延一拍弹出来"在 `controls/AttachmentFeedback.h`（票 12 提到共用：
    // 快速记录窗也要同一句、同一个时机）。
    m_lastRejected = rejected;
    m_lastRejectionText = attachment_feedback::reportRejected(
        rejected, [this]() { return m_suppressModals; }, this);
}

QStringList TimelineWindow::pickAttachmentFiles()
{
    // 过滤器与归类判定同表（`attachment_kinds::fileDialogFilter`）："挑得到"与"认得准"
    // 因此不会分家。第一档是"全部支持的格式"，所以**一次多选混合格式**不必先切到"所有文件"
    // （票 07 清单第 3 条）；"所有文件"那一档照样保留——认不出的扩展名落成"其它文件"，
    // 比"看不到"好。
    return QFileDialog::getOpenFileNames(this, QStringLiteral("选择附件"), QString(),
                                         attachment_kinds::fileDialogFilter());
}

void TimelineWindow::toggleInputPanel()
{
    if (m_savingAttachments) {
        return; // 保存期间收起面板 = 丢掉正在准备的那一份，必须拦住
    }
    const bool showing = m_inputPanel->isHidden();
    m_inputPanel->setVisible(showing);
    // 添加按钮图标 + → −（添加按钮的添加图标 Data 切换）
    setThemedStrokeIcon(m_addButton, showing ? minusPath() : plusPath(), ThemeColor::TextSecondary,
                        16, 2.0);
    m_addButton->setToolTip(showing ? QStringLiteral("关闭") : QStringLiteral("添加"));
    if (!showing) {
        // 收起面板 = 取消这一条：正在录的那一段与**已经录完但还没保存**的那些录音都丢掉
        // （"取消不留文件"，票 09）——数据目录里不会多出一个没人引用的 m4a。
        if (m_voice.target() == voice_recording::EntryPoint::Input) {
            m_voice.cancel();
        }
        // 只在这一刻没有别的待存列表时取消：loader 是窗口级的，若用户把添加面板和编辑卡
        // 同时开着，关掉其中一份不能把另一份的小图任务一起掐掉（那会让编辑卡停在占位图）。
        if (m_imageLoader != nullptr && !m_edit.active()) {
            m_imageLoader->cancelAll();
        }
        attachment_pipeline::discardPendingVoiceFiles(m_context.dataPath, m_pendingAttachments);
        m_inputEdit->clear();
        m_pendingAttachments.clear();
    }
    // 面板开合**不改数据、也不改计划**：只是换一下待存预览与列表在内容列里的起点。
    // 从前这里走 `rebuildList()`（整份重筛 + 全量计划），保存一条之后刚做的单行补丁
    // 立刻被重排一遍（架构审查候选 03）。待存预览的合同仍是 `setPending()`（它自己会对
    // 同一批内容早退），窗口重算只挪空档/可见行。
    m_inputPreview->setPending(m_pendingAttachments);
    updateRowWindow();
    if (showing) {
        // 面板关着的时候模型可能刚下载完：打开时按当前状态重摆一次听写按钮。
        refreshDictationButtons();
        m_inputEdit->setFocus();
    }
}





















void TimelineWindow::toggleSort()
{
    m_descending = !m_descending;
    updateSortIcon();
    rebuildList();
}











void TimelineWindow::setSavingAttachments(bool saving)
{
    if (m_savingAttachments == saving) {
        return;
    }
    m_savingAttachments = saving;
    // 进度圈按"已处理 / 总图片数"推进；没有图片可解时它才短暂转一下（见控件文件头）。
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
    // 添加面板整张卡只读；编辑卡把**当前那一行**只读（按钮、缩略图 ✕、输入框都在里面）。
    // 之后即便数据变更 tick 把编辑卡换了一张新的，下面那些入口仍各自有忙碌位判据。
    if (m_inputPanel != nullptr) {
        m_inputPanel->setEnabled(!saving);
    }
    if (m_listLayout != nullptr) {
        for (int i = 0; i < m_listLayout->count(); ++i) {
            QWidget *row = m_listLayout->itemAt(i) != nullptr ? m_listLayout->itemAt(i)->widget()
                                                              : nullptr;
            if (row != nullptr && row->property("jiweiRowEditing").toBool()) {
                row->setEnabled(!saving);
            }
        }
    }
}

void TimelineWindow::beginSavePending(
    const QList<PendingAttachment> &pending,
    std::function<void(const attachment_pipeline::ResolveResult &)> done)
{
    if (m_saveJob == nullptr || m_savingAttachments) {
        return;
    }
    setSavingAttachments(true);
    const QString dataPath = m_context.dataPath;
    const bool started = m_saveJob->start(
        dataPath, pending, [this, done = std::move(done)](const AttachmentSaveJob::Result &result) {
            setSavingAttachments(false);
            if (done) {
                done(result);
            }
            // 保存期间用户点过关闭：写记录这一拍已经结束，现在才真的关（错误框也先让用户看到）。
            if (m_closeAfterSave) {
                m_closeAfterSave = false;
                close();
            }
        });
    if (!started) {
        // 只可能是"上一次还在跑"（上面的忙碌位会拦住）或任务没起来：恢复界面，不写记录。
        setSavingAttachments(false);
        if (m_closeAfterSave) {
            m_closeAfterSave = false;
            close();
        }
    }
}

void TimelineWindow::saveNewEntry()
{
    if (m_savingAttachments) {
        return; // 前一次还在后台准备 / 写记录：按钮与快捷键都不再触发第二次
    }
    // 听写中/识别中：先停、等文字落完再保存（只在这一处听写时补跑；别的入口在听写不该被拖住）。
    if (m_dictation && m_dictation->isBusyFor(m_inputEdit)) {
        m_dictation->finishThenRun([this]() { saveNewEntry(); });
        return;
    }
    // 还在录这一条（用户没点"停止"就点了保存）：先把这一段停下来留住，等它成了待存项再
    // 补跑一次保存（见 `m_voice.finishThenRun`）。放进 `m_pendingAttachments` 的顺序
    // 因此与别的一样是"添加顺序"——刚录的那段在末尾。
    if (m_voice.isRecording() && m_voice.target() == voice_recording::EntryPoint::Input) {
        m_voice.finishThenRun([this]() { saveNewEntry(); });
        return;
    }
    const QString content = m_inputEdit->toPlainText().trimmed();
    // "什么算有内容"与快速记录窗**同一份判据**（`attachment_pipeline::hasAnythingToSave`：
    // 正文非空 **或** 挂了附件——需求第 10 条）。这里与那个窗口只有一处不同：添加面板的空条目
    // 是**收起面板**（两个都为空时保存没意义），快速记录窗是等同关闭。
    if (!attachment_pipeline::hasAnythingToSave(content, m_pendingAttachments.size())
        || m_goalId.isEmpty()) {
        return;
    }

    // 类型下拉：界面上"系统"排最后而它的编号是 0，所以下标不能直接当编号用
    // （口径见 controls/CustomComboBox.h 的 kTimelineComboKinds）。
    const int entryType = timelineKindForComboIndex(m_typeCombo->currentIndex());
    // 待存项 → 附件（解原图 + 写 PNG）在**工作线程**做：这里只交出列表的一份拷贝，
    // 回来之后才在 UI 线程写记录。忙碌位期间输入卡只读，重复点击与删除都被拦住。
    beginSavePending(
        m_pendingAttachments,
        [this, content, entryType](const attachment_pipeline::ResolveResult &resolved) {
            if (resolved.cancelled) {
                return; // 窗口正在关闭：工作线程已经清掉这一次写出的图片
            }
            if (!resolved.failedImages.isEmpty()) {
                attachment_pipeline::discardWrittenImages(m_context.dataPath, resolved.writtenImages);
                MessageBoxWindow::information(
                    this, QStringLiteral("保存失败"),
                    attachment_pipeline::imageSaveFailureText(resolved.failedImages));
                return; // 待存列表原样留着，用户可以把坏图移除后重试
            }
            // 写入走共用的写会话（ADR-0039）：编码、FFI 与句柄仪式都在 `addTimelineEntry` 里
            // （与快速记录窗同一条入口）。句柄拿不到时 body 不跑，result 保持失败态。
            MutationResult result;
            const quint64 baseDigest = timelineDigestOfRows(m_rows);
            m_context.goals->edit([&](GoalRepository::Edit &edit) {
                result = edit.addTimelineEntry(m_goalId, content, entryType, resolved.attachments,
                                               baseDigest);
            });
            if (!result.success) {
                // 落盘失败（最典型的是当前目标已经被删除）：输入与待存图片都保留，明确提示，
                // 不要静默清空+收起面板——那样用户以为记下了，实际什么都没有。
                attachment_pipeline::discardWrittenImages(m_context.dataPath, resolved.writtenImages);
                const QString reason = coreerror::last();
                MessageBoxWindow::information(this, QStringLiteral("保存失败"),
                                              timelineEntrySaveFailureText(reason));
                return;
            }

            m_pendingAttachments.clear();
            m_inputEdit->clear();
            // 写完只补"新增的这一行"（架构审查候选 03）；基线对不上才回落到整份重读。
            if (!applyMutationResult(result)) {
                reload();
            }
            toggleInputPanel(); // 收起面板并复位输入
        });
}

void TimelineWindow::startEdit(int timelineIndex)
{
    if (m_savingAttachments) {
        return;
    }
    // 关闭已打开的编辑与添加面板
    if (m_edit.active()) {
        cancelEdit();
    }
    if (m_inputPanel->isVisible()) {
        toggleInputPanel();
    }

    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).index == timelineIndex) {
            // 编辑对象的**存储态身份**由会话记一份（时间戳+分类+内容+附件）。`index` 是核心给的
            // 位置下标，保存时若数据已被别处改过（监视器 tick 触发的那次 reload），它可能已经
            // 指向另一条——保存必须按身份重新定位这一次要写的行；reload 也按它把下标绑回来。
            m_edit.begin(timelineIndex, m_rows.at(i));
            // 这一行要换成编辑卡片体。池子里按**存储态身份**存着的那个控件是普通卡片，而进编辑态
            // 这一刻编辑卡的键与它**完全相同**（预览就是现状：一张新图都还没加、一张旧图也没删）。
            // 所以必须**显式把普通卡片退役**：`claim()` 会把它当成"就是这一行"交回来
            // （形态判据要等一轮重建才拦下它，白建一次且中间态可见）。
            retirePooledRowWithShape(m_edit.storedKey(), true);
            rebuildList();
            return;
        }
    }
}

void TimelineWindow::saveEdit()
{
    if (m_savingAttachments) {
        return;
    }
    // 听写中/识别中：先停、等文字落完再保存（与添加面板同一条规矩）。
    if (m_dictation && m_dictation->isBusyFor(m_editTextEdit)) {
        m_dictation->finishThenRun([this]() { saveEdit(); });
        return;
    }
    if (!m_edit.active() || m_editTextEdit == nullptr) {
        return;
    }
    // 还在录这一条（用户没点"停止"就点了保存）：同 `saveNewEntry`——先收尾留住那一段，
    // 等它成了待存项再补跑一次保存。录音失败时那一份内容照样存下来（会话里那条补跑那条路）。
    if (m_voice.isRecording() && m_voice.target() == voice_recording::EntryPoint::Edit) {
        m_voice.finishThenRun([this]() { saveEdit(); });
        return;
    }

    // 按钮点击不做 trim（与"添加"面板不同），但"有没有东西可存"读**同一份判据**
    // （正文非空 或 至少一项附件）：用户把正文删空、附件也全摘掉之后保存，不该写出一条空记录。
    // 与添加面板一致：什么都不动，编辑态与草稿都留着。
    const QString content = m_editTextEdit->toPlainText();
    if (!m_edit.canSave(content)) {
        return;
    }
    // 这一轮要用的身份与"留下来的已存附件"先记下来：后台准备期间可能来一拍数据变更 reload，
    // 写记录时按身份重新定位那一行（不能用旧下标，也不能用可能已换掉的控件）。
    const QString storedKey = m_edit.storedKey();
    const QList<TimelineAttachment> keptAttachments = m_edit.keptAttachments();

    beginSavePending(
        m_edit.pendingAttachments(),
        [this, content, storedKey, keptAttachments](
            const attachment_pipeline::ResolveResult &resolved) {
            if (resolved.cancelled) {
                return; // 窗口正在关闭
            }
            if (!resolved.failedImages.isEmpty()) {
                attachment_pipeline::discardWrittenImages(m_context.dataPath, resolved.writtenImages);
                MessageBoxWindow::information(
                    this, QStringLiteral("保存失败"),
                    attachment_pipeline::imageSaveFailureText(resolved.failedImages));
                return; // 保持编辑态，用户可以把坏图移除后重试
            }
            // 按**身份**定位要写的行（不是位置下标）：后台准备期间数据可能被别处改过。
            const TimelineRow *row = nullptr;
            for (const TimelineRow &candidate : std::as_const(m_rows)) {
                if (timelineRowKey(candidate) == storedKey) {
                    row = &candidate;
                    break;
                }
            }
            if (row == nullptr) {
                attachment_pipeline::discardWrittenImages(m_context.dataPath, resolved.writtenImages);
                MessageBoxWindow::information(
                    this, QStringLiteral("保存失败"),
                    QStringLiteral("这条记录已经不在当前数据里，保存没有写。"));
                return;
            }

            // 落盘顺序：留着的已存附件留在原位，新加的那些接在末尾——与编辑卡预览的顺序一致
            // （同一个纯函数 `attachmentsAfterEdit`，两处不可能分家）。
            const QList<TimelineAttachment> finalAttachments =
                attachmentsAfterEdit(row->attachments, keptAttachments, resolved.attachments);

            // 写会话（ADR-0039）：核心交回**这个条目不再引用、而且整棵树里再没人指着**的自产附件，
            // 这就是"要清哪些文件"的全部答案——界面不自己算"哪些旧图片没了"，也不自己判来源
            // （ADR-0032 / 规格第 6 条）。写失败时那份为空，一个文件都不动。
            MutationResult result;
            const quint64 baseDigest = timelineDigestOfRows(m_rows);
            const bool opened = m_context.goals->edit([&](GoalRepository::Edit &edit) {
                result = edit.updateTimelineEntry(m_goalId, row->index, content, finalAttachments,
                                                  baseDigest);
                if (result.success) {
                    deleteAttachmentFiles(result.removedAttachments);
                }
            });
            if (!opened || !result.success) {
                // 记录没写成：这一次刚写出来的新图片是孤儿，清掉；**编辑态、附件与草稿都留着**
                // （`end(Failed)` 什么都不清），并像添加面板 / 重新定位那样明确提示——此前这里
                // 静默退出编辑，用户以为存下了，实际什么都没写。
                attachment_pipeline::discardWrittenImages(m_context.dataPath,
                                                          resolved.writtenImages);
                const QString reason = coreerror::last();
                if (!m_suppressModals) {
                    MessageBoxWindow::information(this, QStringLiteral("保存失败"),
                                                  timelineEntrySaveFailureText(reason));
                }
                m_edit.end(EditSession::EndReason::Failed);
                return;
            }

            m_edit.end(EditSession::EndReason::Saved);
            // 退出编辑：池子里那一行是**编辑卡片体**，而接下来的这一轮要的是普通卡片。身份键
            // 说的是"哪一条数据"、不含呈现形态，所以必须显式换成普通卡片——否则 `claim()` 会把
            // 编辑卡片交回来，于是"保存/取消之后又多出一张卡／那一行还停在编辑态"。
            retireEditingPooledRow();
            // 写完只补这一行（架构审查候选 03）；句柄拿不到 / 写失败 / 基线对不上一律整份重读。
            if (!applyMutationResult(result)) {
                reload();
            }
        });
}

void TimelineWindow::cancelEdit()
{
    if (m_savingAttachments) {
        return; // 保存期间不允许取消（此时附件可能已经写出一部分）
    }
    // 取消这一条 = 那一段录音也一起取消（正在录的就停下来丢掉、录完还没保存的文件删掉）：
    // "取消不留文件"在编辑卡这一路同样是验收（票 09）。
    if (m_voice.target() == voice_recording::EntryPoint::Edit) {
        m_voice.cancel();
    }
    // 同上：添加面板也开着时不动它的任务（loader 一次只持一代取消位）。
    if (m_imageLoader != nullptr && !m_inputPanel->isVisible()) {
        m_imageLoader->cancelAll();
    }
    // 取消这一条 = 那一段录音也一起取消（正在录的就停下来丢掉、录完还没保存的文件删掉）：
    // "取消不留文件"在编辑卡这一路同样是验收（票 09）。会话把待存项交回来，由这里删文件。
    const EditSession::EndResult ended = m_edit.end(EditSession::EndReason::Cancelled);
    if (ended.ended) {
        attachment_pipeline::discardPendingVoiceFiles(m_context.dataPath,
                                                      ended.releasedPendingAttachments);
    }
    const int cancelledRow = ended.rowIndex;
    retireEditingPooledRow();

    // **取消一个字节都没写**，所以不读盘、也不重排整份计划（架构审查候选 03）：
    // 数据侧 `m_rows` 还是点"编辑"之前那一份，只要把计划里那一行从"编辑形态"改回
    // "普通形态"，再让 `updateRowWindow()` 把这一张卡换回来即可。`reload()` 在这里会
    // 整份解析 goals.json + 全量计划 + 摆窗口（20k 行约 90ms），而它读到的值与手上这份
    // 逐字节相同（取消没有写）。
    const int planIndex = planIndexForRow(cancelledRow);
    if (planIndex >= 0 && m_rowPlan.at(planIndex).editing) {
        RowPlan &plan = m_rowPlan[planIndex];
        plan.editing = false;
        // 预览键必须作废、重算成存储态键：附件/正文都没变，但那把键含"正在预览的附件"，
        // 与普通卡片不是同一把。`storedKey` / 附件几何 / 便宜估高都仍然有效，保留。
        plan.keysReady = false;
        plan.key.clear();
        rebuildPlanIndexes();
        updateRowWindow();
    } else {
        // 编辑行不在这一轮计划里（例如编辑期间切了筛选）：没有要改回形态的卡，退役已经做了。
        updateRowWindow();
    }
    // 取消可能丢掉正在响的那一段"编辑卡里刚录的语音"：与 reload 的收尾一致。
    keepPlayingOnlyIfStillReferenced();
}

void TimelineWindow::retireEditingPooledRow()
{
    retireEditingPooledRowExcept(QString());
    // 只清"当前编辑器"这个视图指针；草稿守卫归 `m_edit` 所有（会话结束时由它清）。
    m_editTextEdit = nullptr;
}

void TimelineWindow::retireEditingPooledRowExcept(const QString &keepKey)
{
    // 把池里**编辑形态**的行换掉（正常只有一行，但历史遗留的多余控件也要一并清掉：
    // 它们的键与普通卡片相同，留着就会被 `claim()` 当成那一行交回来）。
    const QStringList keys = m_rowHost.pooledKeys();
    for (const QString &key : keys) {
        if (key == keepKey) {
            continue;
        }
        QWidget *row = m_rowHost.pooledRow(key);
        if (row != nullptr && row->property("jiweiRowEditing").toBool()) {
            m_rowHost.retireNow(row);
        }
    }
}

void TimelineWindow::retirePooledRowWithShape(const QString &key, bool editingShape)
{
    QWidget *row = m_rowHost.pooledRow(key);
    if (row != nullptr && row->property("jiweiRowEditing").toBool() != editingShape) {
        m_rowHost.retireNow(row);
    }
}

void TimelineWindow::updateFilterStyles()
{
    // 选中色 = 该分类的代表色（与时间轴圆点同色，见 kindColor 的说明）：
    // 全部=主题蓝、记录=紫罗兰 #8B5CF6、思考=紫 #7C3AED、决策=绿 #10B981、系统=灰 #6B7280。
    // 反查"类型值 → 按钮下标"走 kFilterKinds：系统是 0，直接当下标会错标到"全部"上。
    const Theme &theme = Theme::current();
    int activeIndex = 0;
    for (int i = 0; i < kFilterButtonCount; ++i) {
        if (kFilterKinds[i] == m_filterType) {
            activeIndex = i;
            break;
        }
    }
    for (int i = 0; i < kFilterButtonCount; ++i) {
        const bool active = i == activeIndex;
        const QColor background =
            active ? kindColor(kFilterKinds[i]) : theme.secondaryBackground;
        // 字色与模式按钮一致用 TextSecondary（早期实现这里写的是更浅一档的 SecondaryText，
        // 浅色主题下 #4B5563 压在 #F3F4F6 上只有 6.8:1，被反馈"很浅"；模式按钮那排用的
        // 是 #374151，9.3:1）
        const QColor foreground = active ? QColor(Qt::white) : theme.textSecondary;
        // 尺寸 52x32、圆角 8；字号/字体走小标签那一档（见 Theme.h 的 chipLabelFont，
        // 与计时页"计时/倒计时"、番茄钟页"专注/休息"同一套文字样式）
        m_filterButtons[i]->setStyleSheet(chipLabelStyleSheet(background, foreground, 8));
    }
}

void TimelineWindow::updateSortIcon()
{
    // ▲=倒序（新→旧），▼=正序（两段图标路径）
    setThemedStrokeIcon(m_sortButton, m_descending ? chevronUpPath() : chevronDownPath(),
                        ThemeColor::TextSecondary, 16, 2.0);
    m_sortButton->setToolTip(m_descending ? QStringLiteral("倒序") : QStringLiteral("正序"));
}

void TimelineWindow::showEntryMenu(const QPoint &globalPos, const TimelineRow &row)
{
    MenuPanel menu(this);
    QAction *edit = menu.addAction(QStringLiteral("编辑"));
    QAction *remove = menu.addAction(QStringLiteral("删除"));
    QAction *chosen = menu.exec(globalPos);
    if (chosen == edit) {
        startEdit(row.index);
    } else if (chosen == remove) {
        // 设计：删除确认框("确认删除", "确定要删除这条记录吗？", "删除")
        if (!ConfirmDialog::askDestructive(this, QStringLiteral("确认删除"),
                                           QStringLiteral("确定要删除这条记录吗？"),
                                           QStringLiteral("删除"))) {
            return;
        }
        // 删除条目并清理它**自产**的附件文件。核心交回来的清单里只有自产、且整棵树里再没人
        // 指着的那些（引用型的原文件永远不删，见 ADR-0032），界面因此不判来源、也不挑类别。
        // 写入走写会话（ADR-0039）：失败时清单为空、一个文件都不动，条目原样留着。
        MutationResult result;
        const quint64 baseDigest = timelineDigestOfRows(m_rows);
        const bool opened = m_context.goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.deleteTimelineEntry(m_goalId, row.index, baseDigest);
        });
        if (result.success) {
            deleteAttachmentFiles(result.removedAttachments);
        }
        if (!opened || !applyMutationResult(result)) {
            reload();
        }
    }
}

attachment_file_facts::Facts TimelineWindow::attachmentFileFacts(
    const TimelineAttachment &attachment) const
{
    // **唯一**碰磁盘的那一步：先按形状解析出真实位置（绝对原样、相对拼数据目录），再量一次
    // **存在性 + 大小**（同一个 `QFileInfo`）。判定本身（哪一行该标成丢失、丢了的画成什么）
    // 是纯口径 `missing_attachment`，测得到；行控件只呈现这份值。
    //
    // **一轮里同一个位置只问一次盘**（ADR-0052，候选 05 把大小也收进来）：一轮
    // `updateRowWindow()` 里，"丢失指纹"（每个池行一遍、每个建出来的行又一遍）、"建行"与
    // 附件行会问同一批附件——同一份事实收在 `m_fileFactsRound`，所有读法共用。作用域**只在
    // 一轮里**（出轮即清，见 `updateRowWindow` 的 RAII）：文件刚被删 / 刚被重新定位，下一轮
    // 就该看见——跨轮缓存会把"丢失"拖旧。**没有跨轮缓存**，也没有会话级大小缓存。
    const QString fullPath =
        attachment_store::attachmentFullPath(m_context.dataPath, attachment.path);
    bool measured = false;
    const attachment_file_facts::Facts facts = m_fileFactsRound.get(fullPath, &measured);
    if (measured) {
        ++m_fileExistsStats; // 探针：真问了几次盘（本轮表未命中 + 轮外直问）
    }
    return facts;
}

bool TimelineWindow::attachmentFileExists(const TimelineAttachment &attachment) const
{
    return attachmentFileFacts(attachment).exists;
}

missing_attachment::FileExists TimelineWindow::fileExistsFact() const
{
    return [this](const TimelineAttachment &attachment) { return attachmentFileExists(attachment); };
}

QList<TimelineAttachment> TimelineWindow::displayedAttachments(const TimelineRow &row,
                                                               bool editing) const
{
    if (!editing) {
        return row.attachments;
    }
    // 编辑中那一行画的是"留着的已存附件 + 正在预览的待存项"——与身份键（`previewRowKey`）
    // 同源，所以"画出来的"与"算身份的"不可能分家。
    return previewAttachments(row.attachments, m_edit.keptAttachments(),
                              m_edit.pendingAttachments());
}

QString TimelineWindow::missingShapeOf(const TimelineRow &row, bool editing) const
{
    return missing_attachment::missingShape(displayedAttachments(row, editing), fileExistsFact());
}





void TimelineWindow::removeAttachmentFromEntry(const QString &rowKey,
                                               const TimelineAttachment &attachment)
{
    // 普通卡片上的"从条目移除"（票 06 / 需求第 4 条）：真的写盘。
    //
    // 按**身份键**定位（不是建控件时捕获的 `index`）：卡片会被复用，编辑期数据也可能被别处
    // 改过，位置下标早就不指着同一条记录了。
    const TimelineRow row = rowForKey(rowKey);
    if (row.index < 0) {
        return; // 这一条已经不在了（别处删了/改了）：什么都不做，比改错一条好
    }
    // "留下来的那些"走纯口径：**自产且文件还在**的会先问一句（它的文件会一起删）、
    // **引用型**与**已经丢了的**不问（后者没有文件可删，问那句话是假话——票 08）。
    // 多数情况这里根本不会弹框——其它文件与视频都是引用型（ADR-0032）。
    const QList<TimelineAttachment> remaining = keptAttachmentsAfterRemoval(
        row.attachments, attachment, attachmentFileExists(attachment), [this]() {
            return ConfirmDialog::askDestructive(this, removalConfirmTitle(),
                                                 selfProducedRemovalQuestion(),
                                                 QStringLiteral("移除"));
        });
    if (remaining == row.attachments) {
        return; // 用户点了取消：条目与磁盘上的文件都原样不动
    }

    // 与 `saveEdit` 同一个写会话入口（内容原样带回去）：交回的"要清哪些文件"只含自产附件。
    MutationResult result;
    const quint64 baseDigest = timelineDigestOfRows(m_rows);
    const bool opened = m_context.goals->edit([&](GoalRepository::Edit &edit) {
        result = edit.updateTimelineEntry(m_goalId, row.index, row.content, remaining,
                                          baseDigest);
        if (result.success) {
            deleteAttachmentFiles(result.removedAttachments);
        }
    });
    if (!opened || !applyMutationResult(result)) {
        reload();
    }
}

QString TimelineWindow::pickRelocatedFile(const TimelineAttachment &attachment)
{
    // 探针（`--relocate-to`）：直接用给的那个路径。`QFileDialog` 是**阻塞模态**，离屏探针
    // 点不了它（会把进程挂住）——抑制的是对话框，判定与写盘照跑。
    if (!m_probeRelocatePath.isEmpty()) {
        const QString path = m_probeRelocatePath;
        m_probeRelocatePath.clear();
        return path;
    }
    const QString current = attachment_store::attachmentFullPath(m_context.dataPath, attachment.path);
    return QFileDialog::getOpenFileName(
        // 名字只有一份取法（`attachment_display::attachmentDisplayName`）：这里写的与卡片那一行、
        // 拖放被拒那句提示、搜索匹配的是同一份判定（票 11）。
        this,
        QStringLiteral("重新定位附件：%1")
            .arg(attachment_display::attachmentDisplayName(current)),
        QDir::toNativeSeparators(QFileInfo(current).absolutePath()),
        QStringLiteral("所有文件 (*.*)"));
}

void TimelineWindow::relocateAttachment(const QString &rowKey,
                                        const TimelineAttachment &attachment)
{
    const TimelineRow row = rowForKey(rowKey);
    if (row.index < 0) {
        return; // 这一条已经不在了：什么都不做，比改错一条好
    }
    const QString newPath = pickRelocatedFile(attachment);
    if (newPath.isEmpty()) {
        return; // 用户取消了：条目一项都不动
    }
    const QList<TimelineAttachment> updated =
        missing_attachment::attachmentsAfterRelocation(row.attachments, attachment, newPath);
    if (updated == row.attachments) {
        return; // 没挑到新位置 / 这一项已经不在了
    }

    // 与保存同一个写会话入口（内容原样带回去，只把这一项的路径换掉）。
    //
    // **返回值必须被消费**（GLOSSARY.md 的"写会话"）：失败 = 这一次没写成功，得让用户看见
    // （与保存/移除同一条契约——失败是静默的话，界面看着"修好了"，磁盘上其实没动）。
    MutationResult result;
    const quint64 baseDigest = timelineDigestOfRows(m_rows);
    const bool opened = m_context.goals->edit([&](GoalRepository::Edit &edit) {
        result = edit.updateTimelineEntry(m_goalId, row.index, row.content, updated, baseDigest);
    });
    if (!opened || !result.success) {
        // 句柄拿不到（goals.json 读不出来）与写失败走同一条提示——此前句柄拿不到是静默的。
        const QString reason = coreerror::last();
        if (!m_suppressModals) {
            MessageBoxWindow::information(
                this, QStringLiteral("重新定位失败"),
                saveFailureText(QStringLiteral("这个附件没能指到新位置"), reason));
        }
        return; // 什么都没写成：条目一项都不动
    }
    // 成功：交回的那份"要清哪些文件"**刻意不消费**——能走到"重新定位"的只有丢了的附件，
    // 磁盘上本来就没有它的文件（"移除 / 重定位丢失的附件不碰磁盘上的任何文件"是票 08 的
    // 验收，所以这一步连一次 `QFile::remove` 都不发）。

    // 编辑卡里改的是**正在编辑的那一条**：附件是行的身份的一部分，所以编辑对象的存储态身份
    // 与"留着的附件"都要跟着换——不换的话下一次"保存"按旧身份在 `m_rows` 里找不到这一行，
    // 用户写的内容会连同刚修好的附件一起悄悄丢掉（`saveEdit` 找不到行时静默返回）。
    if (m_edit.matchesStoredKey(rowKey)) {
        TimelineRow updatedRow = row;
        updatedRow.attachments = updated;
        m_edit.rebindAfterRelocation(
            updatedRow, missing_attachment::attachmentsAfterRelocation(
                            m_edit.keptAttachments(), attachment, newPath));
    }
    // 写完只补这一行：编辑卡里改附件时补丁会看到 `editing` 仍为真，于是用"预览身份"
    // 换一张编辑卡（附件就是行的身份的一部分，与整份 reload 的结果一致）。
    if (!applyMutationResult(result)) {
        reload();
    }
}

void TimelineWindow::deleteAttachmentFiles(const QList<TimelineAttachment> &cleanable)
{
    // 交回的这份（写会话 `updateTimelineEntry` 的 `removedAttachments`）**只有自产**（引用型
    // 不会出现），所以这里不判来源、也不挑类别：按数据目录里的相对路径直接删。
    //
    // 票 08：**文件不在就不删**——这条判据在纯口径里（`missing_attachment::deletableAttachments`），
    // 因为"移除一个已经丢了的附件不碰磁盘上的任何文件"是那一票的验收，而它错了是静默的
    // （删的是旧数据目录里的真身）。
    const QList<TimelineAttachment> deletable =
        missing_attachment::deletableAttachments(cleanable, fileExistsFact());
    for (const TimelineAttachment &attachment : deletable) {
        QFile::remove(attachment_store::attachmentFullPath(m_context.dataPath, attachment.path));
    }
}























void TimelineWindow::wireDictation(TimelineTextEdit *edit)
{
    if (edit == nullptr) {
        return;
    }
    if (!m_dictation) {
        // 窗口级编排（C4）：采集 + 会话 + 目标/锚点/插入 + 提示回调；模型状态每次看盘。
        m_dictation = std::make_unique<DictationController>(
            dictation::Service::engine(),
            []() { return dictation::Service::modelState(); });
        connect(m_dictation.get(), &DictationController::stateChanged, this,
                [this]() { refreshDictationButtons(); });
        // 设置页下载完模型后由 Service 广播：已经开着的窗口当场把灰掉的按钮点亮。
        connect(dictation::Service::notifier(), &dictation::ServiceNotifier::modelChanged, this,
                [this]() { refreshDictationButtons(); });
    }
    edit->setDictationHandlers([this, edit]() { startDictation(edit); },
                               [this]() { stopDictation(); });
    refreshDictationButtons();
}

void TimelineWindow::startDictation(TimelineTextEdit *edit)
{
    if (!m_dictation || edit == nullptr) {
        return;
    }
    // 模型/忙/锚点/插入都由编排 module 处理；这里只把“提示往哪画”交给它。
    m_dictation->start(edit, [this, edit](const QString &text) { showDictationHint(edit, text); });
}

void TimelineWindow::stopDictation()
{
    if (!m_dictation) {
        return;
    }
    m_dictation->stop();
}

void TimelineWindow::refreshDictationButtons()
{
    // TimelineTextEdit 没有 Q_OBJECT（它是 QTextEdit 的轻量子类），所以不能 findChildren<T>；
    // 先找 QTextEdit 再 dynamic_cast。
    const auto baseEdits = findChildren<QTextEdit *>();
    for (auto *base : baseEdits) {
        auto *edit = dynamic_cast<TimelineTextEdit *>(base);
        if (edit == nullptr) {
            continue;
        }
        QString reason;
        const DictationButton::State state =
            m_dictation != nullptr ? m_dictation->stateFor(edit, &reason)
                                   : DictationButton::State::Unavailable;
        edit->setDictationState(state, reason);
    }
    // 编辑卡底排那颗不在输入框里（框内那颗已藏起），按同一个 `m_editTextEdit` 单独摆状态。
    if (m_inputDictationButton != nullptr) {
        QString reason;
        const DictationButton::State state =
            m_dictation != nullptr ? m_dictation->stateFor(m_inputEdit, &reason)
                                   : DictationButton::State::Unavailable;
        m_inputDictationButton->setState(state, reason);
    }
    if (m_editDictationButton != nullptr) {
        QString reason;
        const DictationButton::State state =
            m_dictation != nullptr ? m_dictation->stateFor(m_editTextEdit, &reason)
                                   : DictationButton::State::Unavailable;
        m_editDictationButton->setState(state, reason);
    }

    // 识别中：不再在按钮上转圈，改由按钮上方的「识别中. .. ...」提示表达（不占布局）。
    // 离开识别中就先收起这一档；空结果/失败那句话紧跟着会作为静态提示显示。
    const bool transcribing = m_dictation != nullptr && m_dictation->isTranscribing();
    if (m_inputHint != nullptr) {
        if (transcribing && m_dictation->target() == m_inputEdit
            && m_inputDictationButton != nullptr) {
            m_inputHint->showBusy(m_inputDictationButton, QStringLiteral("识别中"));
        } else {
            m_inputHint->endBusy();
        }
    }
    if (m_editHint != nullptr) {
        if (transcribing && m_dictation->target() == m_editTextEdit
            && m_editDictationButton != nullptr) {
            m_editHint->showBusy(m_editDictationButton, QStringLiteral("识别中"));
        } else {
            m_editHint->endBusy();
        }
    }
}

void TimelineWindow::showDictationHint(TimelineTextEdit *edit,
                                       const QString &text)
{
    if (edit == nullptr) {
        return;
    }
    if (edit == m_editTextEdit && m_editHint != nullptr && m_editDictationButton != nullptr) {
        m_editHint->showAbove(m_editDictationButton, text);
        return;
    }
    if (edit == m_inputEdit && m_inputHint != nullptr && m_inputDictationButton != nullptr) {
        m_inputHint->showAbove(m_inputDictationButton, text);
        return;
    }
    edit->showHint(text);
}

void TimelineWindow::debugDictationTimeline(const QString &source, const QString &reportPath,
                                            bool edit)
{
    TimelineTextEdit *target = edit ? m_editTextEdit : m_inputEdit;
    if (target == nullptr) {
        // 没有可落字的输入框（空时间线 / 没进编辑态）：报告一条可判定的结果，不崩。
        QFile report(reportPath);
        if (report.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream(&report) << "outcome=no_target\n";
        }
        QApplication::quit();
        return;
    }

    DictationButton *button =
        edit ? m_editDictationButton.data() : m_inputDictationButton.data();
    QString outcome;
    QString failure;
    QString busyHintText;
    int busyHintVisible = 0;
    bool grabbed = false;

    if (source == QStringLiteral("click")) {
        // 真的按一下那颗按钮（与用户点击同一条路径）：Recording → 立刻 cancel。
        // 没有麦克风时这里会落到"没听上"那一档，报告里能看见具体那句话。
        if (button == nullptr) {
            outcome = QStringLiteral("no_button");
        } else if (!button->isEnabled()) {
            outcome = QStringLiteral("disabled");
            failure = button->toolTip();
        } else {
            button->click();
            QEventLoop settle;
            QTimer::singleShot(400, &settle, &QEventLoop::quit);
            settle.exec();
            if (m_dictation != nullptr && m_dictation->isBusy()) {
                outcome = QStringLiteral("started");
                if (m_dictation->isRecording()) {
                    // 停止 → 识别中：按钮不再转圈，上方提示应出现「识别中.」。这里顺带把那一档
                    // 拍下来（`--grab-page`），也报告文本，免得只靠看代码相信动画在走。
                    m_dictation->stop();
                    QEventLoop busyWait;
                    // 50ms：识别刚开始，提示应是「识别中.」（省略号动画的第一拍）。
                    QTimer::singleShot(50, &busyWait, &QEventLoop::quit);
                    busyWait.exec();
                    FloatingHint *hint = edit ? m_editHint.data() : m_inputHint.data();
                    if (hint != nullptr) {
                        busyHintVisible = hint->isVisible() ? 1 : 0;
                        busyHintText = hint->text();
                    }
                    const QStringList cliArgs = QApplication::arguments();
                    const int grabArg = int(cliArgs.indexOf(QStringLiteral("--grab-page")));
                    if (grabArg >= 0 && grabArg + 1 < cliArgs.size()) {
                        grab().save(cliArgs.at(grabArg + 1));
                        grabbed = true;
                    }
                }
                m_dictation->cancel();
            } else {
                outcome = QStringLiteral("not_started");
                failure = m_dictation != nullptr ? m_dictation->lastFailure()
                                                 : QStringLiteral("没有听写会话");
            }
        }
    } else {
        // 不开麦克风：把一段 16k WAV 喂进会话（与快速记录窗那条探针同一做法）。
        QByteArray pcm;
        {
            QFile file(source);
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
        if (pcm.isEmpty()) {
            outcome = QStringLiteral("bad_wav");
        } else if (m_dictation == nullptr
                   || !m_dictation->startWithoutCaptureForProbe(
                       target, [this, target](const QString &text) {
                           showDictationHint(target, text);
                       })) {
            outcome = QStringLiteral("start_failed");
            failure = m_dictation != nullptr ? m_dictation->lastFailure() : QString();
        } else {
            m_dictation->feedForProbe(pcm);

            QEventLoop loop;
            const auto onFinished =
                connect(m_dictation.get(), &DictationController::finished, &loop, [&]() {
                    outcome = QStringLiteral("finished");
                    loop.quit();
                });
            const auto onEmpty =
                connect(m_dictation.get(), &DictationController::empty, &loop, [&]() {
                    outcome = QStringLiteral("empty");
                    loop.quit();
                });
            const auto onFailed =
                connect(m_dictation.get(), &DictationController::failed, &loop,
                        [&](const QString &) {
                            outcome = QStringLiteral("failed");
                            loop.quit();
                        });
            QTimer::singleShot(30000, &loop, &QEventLoop::quit);
            m_dictation->stop();
            // 识别中那一档：真 WAV 的推理是异步的，停完之后这里能拍到「识别中. ..」；
            // 同时报告提示文本，免得只靠看代码相信动画在走。
            {
                QEventLoop busyWait;
                QTimer::singleShot(250, &busyWait, &QEventLoop::quit);
                busyWait.exec();
                FloatingHint *hint = edit ? m_editHint.data() : m_inputHint.data();
                if (hint != nullptr) {
                    busyHintVisible = hint->isVisible() ? 1 : 0;
                    busyHintText = hint->text();
                }
                const QStringList cliArgs = QApplication::arguments();
                const int grabArg = int(cliArgs.indexOf(QStringLiteral("--grab-page")));
                if (grabArg >= 0 && grabArg + 1 < cliArgs.size()) {
                    const QFileInfo target(cliArgs.at(grabArg + 1));
                    const QString busyShot =
                        target.dir().filePath(target.completeBaseName()
                                              + QStringLiteral(".busy.") + target.suffix());
                    grab().save(busyShot);
                    grabbed = true;
                }
            }
            // 静音/纯静音段会在 `stop()` 里**同步**收尾（`empty` 已经发过了）：这时再进事件循环
            // 只会白等 30 秒，提示也早就自己消失了。异步那一档（真识别）才需要等。
            if (outcome.isEmpty()) {
                loop.exec();
            }
            disconnect(onFinished);
            disconnect(onEmpty);
            disconnect(onFailed);
            failure = m_dictation->lastFailure();
        }
    }

    QStringList lines;
    lines << QStringLiteral("modelState=%1")
                 .arg(dictation::modelStateName(dictation::Service::modelState()));
    lines << QStringLiteral("mode=%1").arg(edit ? QStringLiteral("edit")
                                                 : QStringLiteral("add"));
    lines << QStringLiteral("buttonFound=%1 buttonState=%2 buttonEnabled=%3 buttonVisible=%4")
                 .arg(button != nullptr ? 1 : 0)
                 .arg(button != nullptr ? static_cast<int>(button->state()) : -1)
                 .arg(button != nullptr && button->isEnabled() ? 1 : 0)
                 .arg(button != nullptr && button->isVisible() ? 1 : 0);
    lines << QStringLiteral("outcome=%1").arg(outcome);
    if (source == QStringLiteral("click") || busyHintVisible != 0 || !busyHintText.isEmpty()) {
        lines << QStringLiteral("busyHintVisible=%1 busyHintText=%2")
                     .arg(busyHintVisible)
                     .arg(busyHintText);
    }
    lines << QStringLiteral("sessionState=%1")
                 .arg(m_dictation != nullptr ? static_cast<int>(m_dictation->state()) : -1);
    lines << QStringLiteral("buttonStateAfter=%1")
                 .arg(button != nullptr ? static_cast<int>(button->state()) : -1);
    lines << QStringLiteral("text=%1").arg(target->toPlainText());
    lines << QStringLiteral("failure=%1").arg(failure);
    if (FloatingHint *hint = edit ? m_editHint.data() : m_inputHint.data()) {
        lines << QStringLiteral("hintVisible=%1 hintHidden=%2 hintGeom=%3,%4 %5x%6 "
                                "parentVisible=%7 panelVisible=%8")
                     .arg(hint->isVisible() ? 1 : 0)
                     .arg(hint->isHidden() ? 1 : 0)
                     .arg(hint->x())
                     .arg(hint->y())
                     .arg(hint->width())
                     .arg(hint->height())
                     .arg(hint->parentWidget() != nullptr && hint->parentWidget()->isVisible() ? 1 : 0)
                     .arg(m_inputPanel != nullptr && m_inputPanel->isVisible() ? 1 : 0);
    }

    // 可选：`--grab-page <png>` 抓一张（用静音 WAV 走空结果那一档时，能看到按钮上方的覆盖提示）。
    const QStringList cliArgs = QApplication::arguments();
    const int grabArg = int(cliArgs.indexOf(QStringLiteral("--grab-page")));
    if (!grabbed && grabArg >= 0 && grabArg + 1 < cliArgs.size()) {
        QEventLoop settle;
        QTimer::singleShot(200, &settle, &QEventLoop::quit);
        settle.exec();
        grab().save(cliArgs.at(grabArg + 1));
    }

    QFile report(reportPath);
    if (report.open(QIODevice::WriteOnly | QIODevice::Text)) {
        report.write(lines.join(QLatin1Char('\n')).toUtf8());
        report.write("\n");
    }
}

} // namespace jiwei
