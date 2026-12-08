#include "SettingsPage.h"

#include "audio/AudioService.h"
#include "controls/ConfirmDialog.h"
#include "controls/HoverEffects.h"
#include "controls/LayoutSettle.h" // 展开/收起：冻住重绘 + 当场算完，不闪中间帧
#include "controls/SaveFailureText.h" // 保存失败那一句（与时间线两窗共用一份写法）
#include "controls/ScrollSurface.h"   // 滚动内容列：整块不透明页面底，滚动走位块搬移
#include "core/CoreError.h"
#include "data/Settings.h"
#include "data/SettingsText.h"
#include "dictation/ModelCatalog.h"
#include "dictation/ModelDownloader.h"
#include "dictation/Service.h"
#include "lifecycle/Autostart.h"
#include "lifecycle/AutostartContract.h"
#include "theme/Theme.h"
#include "update/UpdateService.h"

#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSlider>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace jiwei
{
namespace
{
constexpr int kNoiseCount = 10;
/// 滑杆停手多久算「这一串改动结束了」：一次拖动最多约 100 个 valueChanged，落盘只要最后一格。
/// 选定时器而不是 `sliderReleased`：键盘方向键、点轨道、程序改值都没有可靠的那一下松手。
constexpr int kSliderCommitDelayMs = 250;

// ---- 卡片几何（逐项） ----
// 卡片样式：圆角 16 / 内边距 22 / 外边距 0,0,0,18；
// 卡片标题 Margin 0,0,0,24；卡片内各行 Margin 0,0,0,20（小组件卡片为 16）。
// 阴影余量：卡片本体从控件矩形四周内缩该值，所以布局间距要相应减去 2*余量，
// 视觉间距才与外边距一致（阴影绘制需要这份余量，见 HoverEffects.h）。
constexpr int kShadowMargin = 6;
constexpr int kCardRadius = 16;
constexpr int kCardPadding = 22;
constexpr int kCardGap = 18 - 2 * kShadowMargin;
constexpr int kTitleGap = 24;
constexpr int kRowGap = 20;
constexpr int kWidgetRowGap = 16;

// ---- 表单字段 → 设置写入口（只提交脏字段；同组一次落盘）----
//
// 位图到 FFI 掩码的换算集中在这里。四个 tab 只声明字段，不再各写一套保存/回退。
bool writeDurations(const SettingsFormValues &values, quint32 mask)
{
    quint32 ffiMask = 0;
    if (mask & SettingsForm::fieldBit(SettingsField::WorkMinutes)) {
        ffiMask |= 0x1u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::BreakMinutes)) {
        ffiMask |= 0x2u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::LongBreakMinutes)) {
        ffiMask |= 0x4u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::SessionsBeforeLongBreak)) {
        ffiMask |= 0x8u;
    }
    return Settings::instance().setDurationsMasked(values.workMinutes, values.breakMinutes,
                                                   values.longBreakMinutes,
                                                   values.sessionsBeforeLongBreak, ffiMask);
}

bool writeCountdown(const SettingsFormValues &values, quint32 mask)
{
    quint32 ffiMask = 0;
    if (mask & SettingsForm::fieldBit(SettingsField::CountdownDays)) {
        ffiMask |= 0x1u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::CountdownHours)) {
        ffiMask |= 0x2u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::CountdownMinutes)) {
        ffiMask |= 0x4u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::CountdownSeconds)) {
        ffiMask |= 0x8u;
    }
    return Settings::instance().setCountdownDefaultsMasked(
        values.countdownDays, values.countdownHours, values.countdownMinutes,
        values.countdownSeconds, ffiMask);
}

bool writeSounds(const SettingsFormValues &values, quint32 mask)
{
    quint32 ffiMask = 0;
    if (mask & SettingsForm::fieldBit(SettingsField::NotificationEnabled)) {
        ffiMask |= 0x1u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::NotificationVolume)) {
        ffiMask |= 0x2u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::NotificationPreset)) {
        ffiMask |= 0x4u;
    }
    return Settings::instance().setSoundsMasked(
        values.notificationEnabled, values.notificationVolume,
        normalizedSoundPresetName(values.notificationPreset), ffiMask);
}

bool writeWhiteNoise(const SettingsFormValues &values, quint32 mask)
{
    quint32 ffiMask = 0;
    if (mask & SettingsForm::fieldBit(SettingsField::WhiteNoiseEnabled)) {
        ffiMask |= 0x1u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::WhiteNoiseStates)) {
        ffiMask |= 0x2u;
    }
    return Settings::instance().setWhiteNoiseMasked(values.whiteNoiseEnabled,
                                                    values.whiteNoiseStates, ffiMask);
}

bool writeWidget(const SettingsFormValues &values, quint32 mask)
{
    quint32 ffiMask = 0;
    if (mask & SettingsForm::fieldBit(SettingsField::WidgetEnabled)) {
        ffiMask |= 0x1u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::WidgetAutoShow)) {
        ffiMask |= 0x2u;
    }
    if (mask & SettingsForm::fieldBit(SettingsField::WidgetTopmost)) {
        ffiMask |= 0x4u;
    }
    return Settings::instance().setWidgetMasked(values.widgetEnabled, values.widgetAutoShow,
                                                values.widgetTopmost, ffiMask);
}

bool writeTheme(const SettingsFormValues &values, quint32)
{
    return Settings::instance().setTheme(values.themeDark);
}

bool writeCloseBehavior(const SettingsFormValues &values, quint32)
{
    return Settings::instance().setCloseBehavior(values.closeBehavior);
}

// ---- 语音听写卡片 ----
/// ModelScope 逐文件下载的默认基地址（镜像为空时用它；票 02 修订）。
const QString kDictationMirrorPlaceholder = QStringLiteral(
    "https://modelscope.cn/models/pengzhendong/sherpa-onnx-sense-voice-zh-en-ja-ko-yue/resolve/master");
/// 本轮 `settings.json` 还没有"镜像"字段（不为它改 Rust 核心），只存在内存里。
/// 用文件级静态而不是页面成员：页面若被重建，用户刚填的地址不该因此被清掉；
/// 重启进程才回默认（提示里照实说明）。
QString g_dictationMirror;

// 设计：交互卡片的基础样式（阴影 + 悬停上浮）来自应用样式的卡片交互样式，
// 与统计页同一套；这里沿用 HoverCardFrame 的阴影模式。
HoverCardFrame *settingsCard()
{
    auto *card = new HoverCardFrame;
    card->setShadowStyle(ThemeColor::CardBackground, kCardRadius, kShadowMargin);
    // 垂直方向不参与拉伸，卡片始终贴合内容高度
    card->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    return card;
}

QVBoxLayout *cardLayout(QFrame *card, int rowGap = kRowGap)
{
    auto *layout = new QVBoxLayout(card);
    // 阴影绘制余量 + 内边距：内容相对卡片本体的留白仍是内边距=22
    layout->setContentsMargins(kShadowMargin + kCardPadding, kShadowMargin + kCardPadding,
                               kShadowMargin + kCardPadding, kShadowMargin + kCardPadding);
    layout->setSpacing(rowGap);
    return layout;
}

// 文字样式：新建（textLabel）与就地改色（状态行下载完成后由灰变绿）共用一份写法。
void applyTextStyle(QLabel *label, int px, const QColor &color, bool medium = false)
{
    label->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;"
                                       " font-size: %2px; font-weight: %3;")
                             .arg(color.name())
                             .arg(px)
                             .arg(medium ? 500 : 400));
}

QLabel *textLabel(const QString &text, int px, const QColor &color, bool medium = false)
{
    auto *label = new QLabel(text);
    applyTextStyle(label, px, color, medium);
    return label;
}

QLabel *cardTitle(const QString &text)
{
    return textLabel(text, 20, Theme::current().textPrimary, true);
}

// 页面大标题：三个页面（统计/目标/设置）统一是字号=26 + 字重=粗体，
// 不能用 textLabel 的 medium（500）——那样会比另两页细一档。与目标页一样用 QFont 加粗，
// 样式表里不写 font-weight，避免 QSS 反过来覆盖字体。
QLabel *pageTitleLabel(const QString &text)
{
    auto *label = new QLabel(text);
    QFont font = label->font();
    font.setPixelSize(26);
    font.setBold(true);
    label->setFont(font);
    label->setAlignment(Qt::AlignCenter);
    label->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;")
                             .arg(Theme::current().textPrimary.name()));
    return label;
}

// 卡片标题：为外边距 0,0,0,24，而卡片内行距通常是 20（小组件卡片 16），
// 差量补在标题自身的下外边距上，标题到首行才是 24。
void addCardTitle(QVBoxLayout *layout, const QString &text, int rowGap)
{
    auto *wrap = new QWidget;
    Theme::setTransparentBackground(wrap);
    auto *wrapLayout = new QVBoxLayout(wrap);
    wrapLayout->setContentsMargins(0, 0, 0, qMax(0, kTitleGap - rowGap));
    wrapLayout->setSpacing(0);
    wrapLayout->addWidget(cardTitle(text));
    layout->addWidget(wrap);
}

// 行左侧文案：标题 15 Medium（TextSecondary）+ 副标题 13（TextTertiary，间隔 5）。
QWidget *rowTitle(const QString &title, const QString &subtitle = QString())
{
    auto *panel = new QWidget;
    Theme::setTransparentBackground(panel);
    panel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(5);
    layout->addWidget(textLabel(title, 15, Theme::current().textSecondary, true));
    if (!subtitle.isEmpty()) {
        layout->addWidget(textLabel(subtitle, 13, Theme::current().textTertiary));
    }
    layout->addStretch();
    return panel;
}

// 「通用」页的分组小标题已删除：每张卡片内部已有标题，卡外不再重复一层说明。

// 设置行：左侧标题块 + 弹性空隙，右侧由调用方追加控件（[* | Auto] 网格）。
QHBoxLayout *settingRow(const QString &title, const QString &subtitle = QString())
{
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    row->addWidget(rowTitle(title, subtitle));
    row->addStretch();
    return row;
}

QLabel *unitLabel(const QString &text)
{
    return textLabel(text, 15, Theme::current().textTertiary);
}

// 数字输入框：17px、居中、圆角 10、底色为页面底色、悬停描边加深、聚焦强调色。
// `fontPx` 只给镜像地址那种长文本用（14px，17px 会把一条 URL 撑得很挤）。
QString numberInputStyleSheet(int fontPx = 17)
{
    return QStringLiteral(
        "QLineEdit { background-color: %1; border: 1px solid %2; border-radius: 10px;"
        " color: %3; font-size: %4px; padding: 0 10px; }"
        "QLineEdit:hover { border-color: %5; }"
        "QLineEdit:focus { border: 2px solid %6; }")
        .arg(Theme::current().background.name(),
             Theme::current().borderColor.name(),
             Theme::current().textPrimary.name(),
             QString::number(fontPx),
             Theme::current().textTertiary.name(),
             Theme::current().accentColor.name());
}

QLineEdit *numberInput(int width = 68)
{
    auto *edit = new QLineEdit;
    edit->setFixedSize(width, 40);
    edit->setAlignment(Qt::AlignCenter);
    edit->setValidator(new QIntValidator(0, 9999, edit));
    edit->setStyleSheet(numberInputStyleSheet());
    return edit;
}

// 存储路径输入框复用数字输入框（宽自动拉伸、文字居中）
QLineEdit *pathInput()
{
    auto *edit = new QLineEdit;
    edit->setFixedHeight(40);
    edit->setAlignment(Qt::AlignCenter);
    edit->setStyleSheet(numberInputStyleSheet());
    edit->setMinimumWidth(240);
    edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return edit;
}

// 镜像地址：同一条输入框外观，但左对齐、字号小一档（一条 URL 不是数字）。
QLineEdit *mirrorInput()
{
    auto *edit = new QLineEdit;
    edit->setFixedHeight(40);
    edit->setStyleSheet(numberInputStyleSheet(14));
    edit->setMinimumWidth(240);
    edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return edit;
}

// 滑杆样式：8 高圆角轨道 + 20 圆形滑块（2.5px 强调色描边、卡片底色填充）。
VolumeSlider *makeVolumeSlider()
{
    auto *slider = new VolumeSlider;
    slider->setRange(0, 100);
    slider->setFixedHeight(26);
    slider->setStyleSheet(QStringLiteral(
        "QSlider::groove:horizontal { height: 8px; background: %1; border-radius: 4px; }"
        "QSlider::sub-page:horizontal { height: 8px; background: %2; border-radius: 4px; }"
        "QSlider::handle:horizontal { width: 20px; height: 20px; margin: -6px 0;"
        " border-radius: 10px; background: %3; border: 2px solid %2; }")
                              .arg(Theme::current().borderColor.name(),
                                   Theme::current().accentColor.name(),
                                   Theme::current().cardBackground.name()));
    return slider;
}

// 提示音按钮：常态 HoverColor 底 + TextPrimary 字；
// 未选中悬停 → BorderColor 底 + TextTertiary 描边；选中 → 强调色底白字；选中悬停 → 强调色悬停色。
QString soundButtonStyle()
{
    const Theme &theme = Theme::current();
    return QStringLiteral(
        "QPushButton { background-color: %1; color: %2; border: 1px solid transparent;"
        " border-radius: 8px; font-size: 14px; font-weight: 500; padding: 10px 14px; }"
        "QPushButton:hover { background-color: %3; border-color: %4; }"
        "QPushButton:checked { background-color: %5; color: white; border-color: transparent; }"
        "QPushButton:checked:hover { background-color: %6; border-color: %6; }")
        .arg(theme.hoverColor.name(), theme.textPrimary.name(), theme.borderColor.name(),
             theme.textTertiary.name(), theme.accentColor.name(), theme.accentColorHover.name());
}

// 封面贴图：静态缓存（页面重建时不必重新解码 10 张 PNG）。
// 返回空 pixmap 表示资源缺失，绘制时退回主题色占位。
const QPixmap &noiseCover(int coverIndex)
{
    static QHash<int, QPixmap> cache;
    auto it = cache.constFind(coverIndex);
    if (it != cache.constEnd()) {
        return *it;
    }
    const QString path = QCoreApplication::applicationDirPath()
        + QStringLiteral("/Resources/audioCover/%1.png").arg(coverIndex);
    QPixmap cover;
    if (QFileInfo::exists(path)) {
        cover = QPixmap(path);
    }
    return *cache.insert(coverIndex, cover);
}

QPushButton *soundStyleButton(const QString &text)
{
    auto *button = new QPushButton(text);
    button->setCursor(Qt::PointingHandCursor);
    button->setCheckable(true);
    button->setStyleSheet(soundButtonStyle());
    return button;
}

// 卡片里的主操作（「下载模型」）：强调色底白字；下载中禁用要看得出来（灰底灰字）。
QString primaryButtonStyleSheet()
{
    const Theme &theme = Theme::current();
    return QStringLiteral("QPushButton { background-color: %1; color: white; border: none;"
                          " border-radius: 10px; font-size: 15px; }"
                          "QPushButton:hover { background-color: %2; }"
                          "QPushButton:disabled { background-color: %3; color: %4; }")
        .arg(theme.accentColor.name(), theme.accentColorHover.name(),
             theme.borderColor.name(), theme.textTertiary.name());
}

// 卡片里的次要操作（「取消」）：卡片底色 + 描边，不与主按钮抢注意力。
QString secondaryButtonStyleSheet()
{
    const Theme &theme = Theme::current();
    return QStringLiteral("QPushButton { background-color: %1; color: %2; border: 1px solid %3;"
                          " border-radius: 10px; font-size: 14px; }"
                          "QPushButton:hover { border-color: %4; }")
        .arg(theme.cardBackground.name(), theme.textSecondary.name(), theme.borderColor.name(),
             theme.textTertiary.name());
}

// 可折叠的一段：平时只占一行（「▸ 标题」），点开才展开内容。
// 模型目录与下载镜像是低频设置，默认收起，卡片其余部分因此只剩模型本身。
QPushButton *disclosureHeader(const QString &title)
{
    auto *button = new QPushButton;
    button->setCheckable(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(26);
    button->setStyleSheet(QStringLiteral(
        "QPushButton { background: transparent; border: none; padding: 0 2px;"
        " text-align: left; color: %1; font-size: 13px; }"
        "QPushButton:hover { color: %2; }")
        .arg(Theme::current().textTertiary.name(), Theme::current().textSecondary.name()));
    button->setText(QStringLiteral("▸ %1").arg(title));
    return button;
}

} // namespace

// ---- VolumeSlider ----

VolumeSlider::VolumeSlider(QWidget *parent)
    : QSlider(Qt::Horizontal, parent)
{
}

void VolumeSlider::wheelEvent(QWheelEvent *event)
{
    // 不调节音量，也不接受事件——让上层（设置页滚动区）接管滚轮
    event->ignore();
}

// ---- SwitchToggle ----

SwitchToggle::SwitchToggle(QWidget *parent)
    : QWidget(parent)
{
    // 本体 48x26，四周各留 2px 供悬停放大 1.05（变换不裁剪）
    setFixedSize(52, 30);
    setCursor(Qt::PointingHandCursor);
}

void SwitchToggle::setChecked(bool checked)
{
    if (m_checked == checked) {
        return;
    }
    m_checked = checked;
    update();
}

void SwitchToggle::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF body = QRectF(rect()).adjusted(2, 2, -2, -2);
    painter.save();
    if (m_hovered) {
        // 悬停触发器：开关外框放大 1.05
        painter.translate(body.center());
        painter.scale(1.05, 1.05);
        painter.translate(-body.center());
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_checked ? Theme::current().accentColor : Theme::current().borderColor);
    painter.drawRoundedRect(body, 13, 13);
    painter.setBrush(Theme::current().cardBackground);
    const QRectF thumb(m_checked ? body.right() - 24 : body.left() + 2, body.top() + 2, 22, 22);
    painter.drawRoundedRect(thumb, 11, 11);
    painter.restore();
}

void SwitchToggle::mousePressEvent(QMouseEvent *event)
{
    QWidget::mousePressEvent(event);
    setChecked(!m_checked);
    emit toggled(m_checked);
}

void SwitchToggle::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);
    m_hovered = true;
    update();
}

void SwitchToggle::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_hovered = false;
    update();
}

// ---- NoiseTile ----

NoiseTile::NoiseTile(const AudioService::NoiseDefinition &definition, int index, QWidget *parent)
    : HoverCardFrame(parent)
    , m_index(index)
    , m_name(definition.name)
{
    // 设计：边框 CardBackground / 圆角 12 / 阴影 0.04-12-2，无悬停位移
    setShadowStyle(ThemeColor::CardBackground, 12, kShadowMargin);
    setLiftOnHover(false);
    setCursor(Qt::PointingHandCursor);
    // 封面高 180，加上四周阴影余量
    setFixedHeight(180 + 2 * kShadowMargin);

    const QColor placeholders[kNoiseCount] = {
        QColor(0x5E, 0xEB, 0xAA), QColor(0x7C, 0xB9, 0xE8), QColor(0xA7, 0x8B, 0xFA),
        QColor(0xF6, 0xC2, 0x6B), QColor(0xF2, 0x8B, 0x94), QColor(0x6B, 0xC9, 0xD6),
        QColor(0x94, 0xB4, 0x7E), QColor(0x3E, 0x6D, 0x9C), QColor(0xB0, 0x8F, 0x6B),
        QColor(0x37, 0x3A, 0x4C)};
    m_placeholder = placeholders[index % kNoiseCount];

    // 封面（缺失时用主题色占位）
    m_cover = noiseCover(definition.coverIndex);

    // 音量滑杆：为 110 宽、叠在右下角（外边距 0,0,14,14）
    m_slider = makeVolumeSlider();
    m_slider->setFixedWidth(110);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(kShadowMargin + 14, kShadowMargin + 14,
                               kShadowMargin + 14, kShadowMargin + 14);
    layout->setSpacing(0);
    layout->addStretch();
    layout->addWidget(m_slider, 0, Qt::AlignRight);
}

void NoiseTile::setNoiseEnabled(bool enabled)
{
    if (m_enabled == enabled) {
        return;
    }
    m_enabled = enabled;
    update();
}

void NoiseTile::paintEvent(QPaintEvent *event)
{
    // 先画阴影与本体（HoverCardFrame），再把封面裁进圆角本体里
    HoverCardFrame::paintEvent(event);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF body = liftedBodyRect();

    QPainterPath clip;
    clip.addRoundedRect(body, 12, 12);

    painter.save();
    painter.setClipPath(clip);
    if (!m_cover.isNull()) {
        // 图片按等比裁切填充
        const QSizeF target = QSizeF(m_cover.size()).scaled(body.size(), Qt::KeepAspectRatioByExpanding);
        const QRectF dest(body.center().x() - target.width() / 2.0,
                          body.center().y() - target.height() / 2.0,
                          target.width(), target.height());
        painter.drawPixmap(dest, m_cover, QRectF(m_cover.rect()));
    } else {
        painter.fillRect(body, m_placeholder);
    }
    painter.restore();

    // 遮罩：未启用且未悬停时盖一层 80% 的卡片底色并显示名称（白噪音遮罩
    // 的不透明度=0.8，进入/离开时切到 0）；名称是遮罩的子元素，会跟着一起淡出。
    const qreal maskOpacity = (m_enabled || m_hovered) ? 0.0 : 0.8;
    if (maskOpacity > 0.001) {
        QColor mask = Theme::current().cardBackground;
        mask.setAlphaF(maskOpacity);
        painter.save();
        painter.setClipPath(clip);
        painter.fillRect(body, mask);
        painter.setPen(Theme::current().textSecondary);
        QFont nameFont = font();
        nameFont.setPixelSize(15);
        nameFont.setWeight(QFont::Medium);
        painter.setFont(nameFont);
        painter.drawText(body.adjusted(14, 0, -14, -14), Qt::AlignLeft | Qt::AlignBottom, m_name);
        painter.restore();
    }
}

void NoiseTile::enterEvent(QEnterEvent *event)
{
    HoverCardFrame::enterEvent(event);
    m_hovered = true;
    update();
}

void NoiseTile::leaveEvent(QEvent *event)
{
    HoverCardFrame::leaveEvent(event);
    m_hovered = false;
    update();
}

void NoiseTile::mousePressEvent(QMouseEvent *event)
{
    HoverCardFrame::mousePressEvent(event);
    emit activated(m_index);
}

// ---- SettingsPage ----

SettingsPage::SettingsPage(const AppContext &context, int initialTab, UpdateService *updates,
                           QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_updates(updates)
{
    // 滑杆的「这一串改完了」：两个分类各一个单次定时器，触发时走与开关/按钮**同一个**
    // 保存函数（写盘时机只有那一处，ADR-0085）。250ms 内又动一下就重新计时。
    m_notificationSaveTimer = new QTimer(this);
    m_notificationSaveTimer->setSingleShot(true);
    m_notificationSaveTimer->setInterval(kSliderCommitDelayMs);
    connect(m_notificationSaveTimer, &QTimer::timeout, this, &SettingsPage::saveNotification);
    m_whiteNoiseSaveTimer = new QTimer(this);
    m_whiteNoiseSaveTimer->setSingleShot(true);
    m_whiteNoiseSaveTimer->setInterval(kSliderCommitDelayMs);
    connect(m_whiteNoiseSaveTimer, &QTimer::timeout, this, &SettingsPage::saveWhiteNoiseStates);

    // 页面关闭 / 退出时上一页可能留下还没提交的滑杆值（`deleteLater()` 还没跑到）。
    // 先把它落盘，再读设置，否则新页显示的是旧值、磁盘随后才被旧页的待写值覆盖。
    Settings::instance().commitPendingWrites();

    // 设置的读与写都走 Settings 模块（读侧按文件指纹惰性重读；写侧是单字段合并写），
    // 本页不再长期持有一个句柄——那种用法会让"别处改过的字段"一直读到加载时的旧值。
    m_currentTab = qBound(0, initialTab, 3);
    buildUi();
    loadFromSettings();
    // 可见时也要跟外部改动：另一个实例 / 早期实现改了 settings.json 时，
    // 只覆盖表单里的**干净字段**；用户正在改的那一格保持原样（SettingsForm）。
    // 此前只在 showEvent 看 revision，页面一直开着就永远看不到外部变化。
    if (m_context.watcher != nullptr) {
        connect(m_context.watcher, &Watcher::dataChangedPaths, this,
                [this](const QVector<QString> &paths) {
                    if (anyPathChanged(paths, {Settings::filePath()})) {
                        loadFromSettings();
                    }
                });
    }
    if (m_updates != nullptr) {
        connect(m_updates, &UpdateService::stateChanged, this, [this]() {
            // 红点任何时候都要对（它属于一级导航）；关于页本体等可见了再画。
            refreshUpdateIndicators();
            if (aboutSectionVisible() && m_aboutStateLabel != nullptr) {
                renderAbout();
            } else {
                m_aboutDirty = true;
            }
        });
    }
    refreshUpdateIndicators();
    // **不在构造期点分类按钮**：`click()` 会把对应子页 setVisible(true)，那一步可能触发
    // 子页里 emoji 的彩色字体回退（实测设置页构造因此 ~285ms）。初始分类等首帧后的
    // 空闲预热 / 首次显示把内容挂上之后再应用（见 ensureContentAttached）。
}

SettingsPage::~SettingsPage()
{
    // 拖到一半就切页 / 退出：把最后一格落盘一次，别丢掉用户刚调的音量。
    // （定时器是 250ms，正常松手就已经提交过；这里只兜"还没停手就走了"那一档。）
    // 表单里的滑杆值还没提交时由 flushPendingSaves() 走同一套 seek 写盘；失败不弹框。
    flushPendingSaves();
    Settings::instance().commitPendingWrites();
    // 内容若一直没挂上（从未显示、预热也没跑到），它没有父级，需要在这里收掉。
    if (!m_contentAttached) {
        delete m_content;
        m_content = nullptr;
    }
}

void SettingsPage::buildUi()
{
    const Theme &theme = Theme::current();

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(20, 0, 20, 0);
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    // 细滚动条（设置页自定义的细滚动条）+ 滚动槽常驻固定：
    // 滚动条出现与否都不改变内容位置
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_scroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, m_scroll));
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_content = new ScrollSurface;
    // 构造期**不挂进任何父级**：一旦成为主窗树的一部分，`grab()` / 样式 polish 仍会碰到
    // 隐藏子树里的 emoji。等首次显示 / 空闲预热由 `ensureContentAttached()` 交给 viewport。
    auto *layout = new QVBoxLayout(m_content);
    // 标题距顶部与统计页对齐（统计页 = 网格外边距 20 + 标题外边距 20；设置页原值 24）
    layout->setContentsMargins(0, 20 + 20, 8, 20);
    layout->setAlignment(Qt::AlignHCenter);
    auto *column = new QWidget;
    // 640 + 两侧阴影余量：卡片本体宽度仍是 640（对应布局最大宽=640）
    column->setMaximumWidth(640 + 2 * kShadowMargin);
    Theme::setTransparentBackground(column);
    auto *col = new QVBoxLayout(column);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    layout->addWidget(column);
    rootLayout->addWidget(m_scroll);

    auto *title = pageTitleLabel(QStringLiteral("工欲善其事，必先利其器"));
    col->addWidget(title);
    col->addSpacing(4);
    auto *subtitle = textLabel(QStringLiteral("调整设置，让工具更适合你"), 13, theme.textTertiary);
    subtitle->setAlignment(Qt::AlignCenter);
    col->addWidget(subtitle);
    // 副标题下方留白与统计页一致（统计页 = 副标题外边距 0,0,0,24；设置页原值 20）
    col->addSpacing(24);

    // 分类导航：4 个 tab 在 440 宽内等分（每格约 110）；窄窗口收到 100%，不换行、不缩图标。
    auto *navWrap = new QWidget;
    Theme::setTransparentBackground(navWrap);
    m_navWrap = navWrap;
    navWrap->setFixedWidth(440);
    navWrap->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto *navRow = new QHBoxLayout(navWrap);
    navRow->setContentsMargins(0, 0, 0, 0);
    navRow->setSpacing(12);
    const QStringList navNames = {QStringLiteral("计时"), QStringLiteral("声音"),
                                  QStringLiteral("通用"), QStringLiteral("关于")};
    for (int i = 0; i < 4; ++i) {
        auto *button = new QPushButton(navNames.at(i));
        button->setObjectName(QStringLiteral("settingsNavButton%1").arg(i));
        button->setFixedHeight(48);
        button->setMinimumWidth(0);
        button->setCursor(Qt::PointingHandCursor);
        button->setCheckable(true);
        connect(button, &QPushButton::clicked, this, [this, i]() {
            // 隐藏全部页 → 显示目标页（用显隐而不是 QStackedWidget，
            // 后者按最大页撑高，会让计时 tab 也留出声音 tab 那么长的空白）
            m_currentTab = i;
            ensureTab(i); // 第一次进这个分类：当场补建并装当前设置
            for (int j = 0; j < 4; ++j) {
                if (m_subPageWidgets[j] != nullptr) {
                    m_subPageWidgets[j]->setVisible(j == i);
                }
                m_navButtons[j]->setChecked(j == i);
                m_navButtons[j]->setStyleSheet(QStringLiteral(
                    "QPushButton { background-color: %1; color: %2; border: none;"
                    " border-radius: 12px; font-size: 16px; font-weight: 600; }")
                                                    .arg(j == i ? Theme::current().accentColor.name()
                                                                : Theme::current().hoverColor.name(),
                                                         j == i ? QStringLiteral("white")
                                                                : Theme::current().textPrimary.name()));
            }
            if (i == 3 && m_updates != nullptr) {
                m_updates->markAboutSeen();
            }
            refreshUpdateIndicators();
            if (i == 3) {
                renderAbout();
            } else {
                flushDeferredRefreshes();
            }
        });
        navRow->addWidget(button, 1);
        m_navButtons[i] = button;
    }
    // 「关于」tab 右上角红点：有新版时亮，打开关于页后清（ADR-0142）。
    m_aboutNavDot = new QLabel(m_navButtons[3]);
    m_aboutNavDot->setObjectName(QStringLiteral("aboutNavDot"));
    m_aboutNavDot->setFixedSize(8, 8);
    m_aboutNavDot->setStyleSheet(QStringLiteral("background-color: #E5484D; border-radius: 4px;"));
    m_aboutNavDot->move(96, 4);
    m_aboutNavDot->hide();
    col->addWidget(navWrap, 0, Qt::AlignHCenter);
    col->addSpacing(28 - kShadowMargin);

    m_subPages = new QWidget;
    Theme::setTransparentBackground(m_subPages);
    m_subPages->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    auto *pagesLayout = new QVBoxLayout(m_subPages);
    pagesLayout->setContentsMargins(0, 0, 0, 0);
    pagesLayout->setSpacing(0);
    // **只建当前分类**：其余三个在第一次点开时由 `ensureTab()` 补建
    //（各分类单独构造：计时 5–6 ms、声音约 19 ms、通用 8 ms、关于 4 ms）。
    // 设置页的首点/预热从“一次建四页 34 ms”降到“一页”，代价是首次进某个分类多付一次构造。
    ensureTab(qBound(0, m_currentTab, 3));
    col->addWidget(m_subPages);
    col->addStretch();
}

QPixmap SettingsPage::grabFull() const
{
    if (m_content == nullptr) {
        return QPixmap();
    }
    QPixmap pixmap(m_content->size());
    pixmap.fill(Theme::current().background);
    QPainter painter(&pixmap);
    m_content->render(&painter);
    return pixmap;
}

QWidget *SettingsPage::buildClockPage()
{
    auto *page = new QWidget;
    Theme::setTransparentBackground(page);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    // 卡片视觉间距 = 外边距 0,0,0,18（扣掉相邻两张卡片各自的阴影余量）
    layout->setSpacing(kCardGap);

    // ⏱️ 番茄钟时间设置
    {
        auto *card = settingsCard();
        auto *cardL = cardLayout(card);
        addCardTitle(cardL, QStringLiteral("🍅 番茄钟时间设置"), kRowGap);
        const auto makeDurationRow = [cardL](const QString &title, const QString &subtitle,
                                             const QString &unit, QLineEdit **slot) {
            auto *row = settingRow(title, subtitle);
            auto *edit = numberInput();
            *slot = edit;
            row->addWidget(edit, 0, Qt::AlignVCenter);
            row->addSpacing(10);
            row->addWidget(unitLabel(unit), 0, Qt::AlignVCenter);
            cardL->addLayout(row);
        };
        makeDurationRow(QStringLiteral("专注时间"), QStringLiteral("每个番茄钟的专注时长"),
                        QStringLiteral("分钟"), &m_workEdit);
        makeDurationRow(QStringLiteral("休息时间"), QStringLiteral("每个番茄钟后的休息时长"),
                        QStringLiteral("分钟"), &m_breakEdit);
        makeDurationRow(QStringLiteral("长休息时间"), QStringLiteral("完成多个番茄钟后的长休息时长"),
                        QStringLiteral("分钟"), &m_longBreakEdit);
        makeDurationRow(QStringLiteral("长休息间隔"), QStringLiteral("完成多少个番茄钟后触发长休息"),
                        QStringLiteral("个"), &m_sessionsEdit);
        for (QLineEdit *edit : {m_workEdit, m_breakEdit, m_longBreakEdit, m_sessionsEdit}) {
            connect(edit, &QLineEdit::editingFinished, this, &SettingsPage::saveDurations);
        }
        layout->addWidget(card);
    }

    // ⏱️ 计时器设置
    {
        auto *card = settingsCard();
        auto *cardL = cardLayout(card);
        addCardTitle(cardL, QStringLiteral("⏱️ 计时器设置"), kRowGap);
        auto *row = settingRow(QStringLiteral("倒计时默认时间"), QStringLiteral("倒计时模式的默认时长"));
        const QStringList units = {QStringLiteral("天"), QStringLiteral("时"), QStringLiteral("分"),
                                   QStringLiteral("秒")};
        for (int i = 0; i < 4; ++i) {
            m_countdownEdits[i] = numberInput(50);
            row->addWidget(m_countdownEdits[i], 0, Qt::AlignVCenter);
            row->addSpacing(10);
            row->addWidget(unitLabel(units.at(i)), 0, Qt::AlignVCenter);
            row->addSpacing(10);
            connect(m_countdownEdits[i], &QLineEdit::editingFinished, this,
                    &SettingsPage::saveCountdownDefaults);
        }
        cardL->addLayout(row);
        layout->addWidget(card);
    }
    return page;
}

SwitchToggle *SettingsPage::makeRowToggle(QBoxLayout *layout, const QString &title,
                                          const QString &subtitle)
{
    auto *row = new QHBoxLayout;
    row->setSpacing(0);
    if (!title.isEmpty()) {
        row->addWidget(rowTitle(title, subtitle));
    }
    row->addStretch();
    auto *toggle = new SwitchToggle;
    row->addWidget(toggle, 0, Qt::AlignVCenter);
    layout->addLayout(row);
    return toggle;
}

QWidget *SettingsPage::buildSoundPage()
{
    auto *page = new QWidget;
    Theme::setTransparentBackground(page);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kCardGap);

    // 🔔 提示音设置（ADR-0019 / ADR-0021：一个开关 + 共用音量 + **三个预设按钮**）
    //
    // 目标状态提示音没有界面：它留在 settings.json 的 `SoundSources` 里由用户手写
    // （失败/搁置/重新开始默认无声，完成默认音效四）。界面对那个字段不读、不写、不显示。
    {
        auto *card = settingsCard();
        auto *cardL = cardLayout(card);
        addCardTitle(cardL, QStringLiteral("🔔 提示音设置"), kRowGap);

        m_notificationToggle = makeRowToggle(cardL, QStringLiteral("启用提示音"),
                                             QStringLiteral("番茄钟、计时与目标状态变更时播放提示音"));
        connect(m_notificationToggle, &SwitchToggle::toggled, this,
                [this](bool) { saveNotification(); });

        // 设计：标题独占一行（外边距 0,0,0,10），按钮行在其下左对齐（每个按钮右侧 10）
        {
            auto *group = new QVBoxLayout;
            group->setSpacing(10);
            group->addWidget(textLabel(QStringLiteral("提示音"), 15,
                                       Theme::current().textSecondary, true));
            auto *buttonRow = new QHBoxLayout;
            buttonRow->setContentsMargins(0, 0, 0, 0);
            buttonRow->setSpacing(10);
            // 候选来自 SettingsText（**不在本页再硬编码一份**）：三条预设，`音效四` 不在其中
            // ——它是完成槽的内置默认音，不是可选项（ADR-0019 第 2 节）。
            const QStringList soundNames = notificationSoundNames();
            m_soundButtons.clear();
            for (int i = 0; i < int(soundNames.size()); ++i) {
                auto *button = soundStyleButton(soundNames.at(i));
                button->setFixedHeight(40);
                button->setMinimumWidth(90);
                connect(button, &QPushButton::clicked, this, [this, i]() {
                    m_form.setText(SettingsField::NotificationPreset,
                                   notificationSoundNames().at(i));
                    for (int j = 0; j < int(m_soundButtons.size()); ++j) {
                        m_soundButtons.at(j)->setChecked(j == i);
                    }
                    saveNotification();
                    // 试听：**不受开关限制**。
                    // 只交槽位，不自己解析——试听与真正播放走同一条"最终会响哪个文件"的判定
                    //（ADR-0024），否则同一份设置下两边会给出不同结果。
                    AudioService::instance().playSoundPreview(SoundSlot::Timer,
                                                              m_notificationVolume->value());
                });
                buttonRow->addWidget(button);
                m_soundButtons.append(button);
            }
            buttonRow->addStretch();
            group->addLayout(buttonRow);
            cardL->addLayout(group);
        }

        // 设计：音量标题 + 滑杆在左列（滑杆外边距 0,10,24,0），百分比在右列底部（外边距 0,0,0,6）
        {
            auto *row = new QHBoxLayout;
            row->setContentsMargins(0, 0, 0, 0);
            row->setSpacing(0);
            auto *left = new QVBoxLayout;
            left->setSpacing(10);
            left->addWidget(textLabel(QStringLiteral("音量"), 15,
                                      Theme::current().textSecondary, true));
            m_notificationVolume = makeVolumeSlider();
            // 对象名：探针按名字驱动一次真实拖动（ADR-0085 的「写了几次」在真控件上也量得到）
            m_notificationVolume->setObjectName(QStringLiteral("notificationVolumeSlider"));
            left->addWidget(m_notificationVolume);
            row->addLayout(left, 1);
            row->addSpacing(24);

            auto *percentBox = new QWidget;
            Theme::setTransparentBackground(percentBox);
            auto *percentLayout = new QVBoxLayout(percentBox);
            percentLayout->setContentsMargins(0, 0, 0, 6);
            percentLayout->setSpacing(0);
            m_notificationVolumeValue = textLabel(QStringLiteral("80%"), 16,
                                                  Theme::current().textTertiary);
            percentLayout->addWidget(m_notificationVolumeValue);
            row->addWidget(percentBox, 0, Qt::AlignBottom);
            cardL->addLayout(row);

            connect(m_notificationVolume, &QSlider::valueChanged, this, [this](int value) {
                m_notificationVolumeValue->setText(QStringLiteral("%1%").arg(value));
                // 正在试听时音量实时生效：**每一格都生效**，
                // 只是落盘推迟到停手后那一次（ADR-0085）。
                AudioService::instance().setNotificationVolume(value);
                m_form.setInt(SettingsField::NotificationVolume, value);
                scheduleNotificationSave();
            });
        }
        layout->addWidget(card);
    }

    // 🌊 白噪声设置
    {
        auto *card = settingsCard();
        auto *cardL = cardLayout(card);
        addCardTitle(cardL, QStringLiteral("🌊 白噪声设置"), kRowGap);

        auto *row = settingRow(QStringLiteral("启用白噪声"), QStringLiteral("专注时播放背景白噪声"));
        // 试听按钮：44x44 圆形 + 交互按钮悬停放大 1.05
        auto *play = new HoverScaleButton;
        play->setFixedSize(44, 44);
        play->setCursor(Qt::PointingHandCursor);
        play->setToolTip(QStringLiteral("试听"));
        play->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: %1; color: %2; border: none;"
            " border-radius: 22px; font-size: 16px; }")
                                .arg(Theme::current().cardBackground.name(),
                                     Theme::current().textSecondary.name()));
        play->setText(QStringLiteral("▶"));
        // HoverScaleButton 自绘文字，颜色取自调色板（QSS 的 color 不参与 CE_PushButton 绘制）
        QPalette playPalette = play->palette();
        playPalette.setColor(QPalette::ButtonText, Theme::current().textSecondary);
        play->setPalette(playPalette);
        m_whiteNoisePlayButton = play;
        connect(play, &QPushButton::clicked, this, [this]() {
            m_whiteNoisePreviewPlaying = !m_whiteNoisePreviewPlaying;
            m_whiteNoisePlayButton->setText(m_whiteNoisePreviewPlaying ? QStringLiteral("■")
                                                                       : QStringLiteral("▶"));
            if (m_whiteNoisePreviewPlaying) {
                AudioService::instance().playWhiteNoise();
            } else {
                AudioService::instance().stopWhiteNoise();
            }
        });
        row->addWidget(play, 0, Qt::AlignVCenter);
        row->addSpacing(14);
        m_whiteNoiseToggle = new SwitchToggle;
        row->addWidget(m_whiteNoiseToggle, 0, Qt::AlignVCenter);
        cardL->addLayout(row);
        connect(m_whiteNoiseToggle, &SwitchToggle::toggled, this,
                [this](bool) { saveWhiteNoiseStates(); });

        // 封面瓦片（两列网格，每块外边距 0,0,10,10）
        const auto &definitions = AudioService::instance().whiteNoises();
        const int count = qMin(kNoiseCount, int(definitions.size()));
        m_noiseEnabled.fill(false, kNoiseCount);
        m_noiseVolumes.fill(50, kNoiseCount);
        auto *grid = new QGridLayout;
        // 瓦片自带阴影绘制余量：负外边距让瓦片本体与卡片内容左右对齐，
        // 瓦片间距保持 2*余量（为 10）
        grid->setContentsMargins(-kShadowMargin, -kShadowMargin, -kShadowMargin, -kShadowMargin);
        grid->setSpacing(0);
        for (int i = 0; i < count; ++i) {
            auto *tile = new NoiseTile(definitions.at(i), i);
            connect(tile, &NoiseTile::activated, this, &SettingsPage::toggleNoiseTile);
            auto *slider = tile->slider();
            slider->setObjectName(QStringLiteral("noiseVolumeSlider%1").arg(i));
            slider->setValue(m_noiseVolumes.value(i, 50));
            connect(slider, &QSlider::valueChanged, this, [this, i](int value) {
                m_noiseVolumes[i] = value;
                AudioService::instance().updateWhiteNoiseState(
                    {AudioService::instance().whiteNoises().at(i).name, m_noiseEnabled.at(i), value});
                // 10 个滑杆共用这一条：只改内存 + AudioService，停手后整份 states 提交一次。
                collectWhiteNoiseStates();
                scheduleWhiteNoiseSave();
            });
            m_noiseTiles.append(tile);
            m_noiseSliders.append(slider);
            grid->addWidget(tile, i / 2, i % 2);
        }
        cardL->addLayout(grid);
        layout->addWidget(card);
    }
    return page;
}

QWidget *SettingsPage::buildGeneralPage()
{
    auto *page = new QWidget;
    Theme::setTransparentBackground(page);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kCardGap);
    m_generalCardOrder.clear();

    // ---- 外观 ----
    {
        auto *card = settingsCard();
        card->setObjectName(QStringLiteral("generalAppearanceCard"));
        auto *cardL = cardLayout(card);
        addCardTitle(cardL, QStringLiteral("🎨 外观设置"), kRowGap);
        auto *row = settingRow(QStringLiteral("主题"), QStringLiteral("选择应用程序的显示主题"));
        const QStringList themeNames = {QStringLiteral("浅色"), QStringLiteral("深色")};
        for (int i = 0; i < 2; ++i) {
            auto *button = soundStyleButton(themeNames.at(i));
            connect(button, &QPushButton::clicked, this, [this, i]() {
                const bool dark = i == 1;
                m_form.setBool(SettingsField::ThemeDark, dark);
                const auto result = commitGroup(
                    SettingsGroup::Appearance,
                    [](const SettingsFormValues &values, quint32) {
                        return Settings::instance().setTheme(values.themeDark);
                    },
                    false);
                if (result == SettingsForm::CommitResult::Saved) {
                    m_themeButtons[0]->setChecked(!dark);
                    m_themeButtons[1]->setChecked(dark);
                    emit themeChangeRequested(dark);
                }
            });
            row->addWidget(button, 0, Qt::AlignVCenter);
            if (i == 0) {
                row->addSpacing(10); // 设计：浅色按钮外边距 0,0,10,0
            }
            m_themeButtons[i] = button;
        }
        cardL->addLayout(row);
        layout->addWidget(card);
        m_generalCardOrder << QStringLiteral("外观设置");
    }

    // ---- 小组件 ----
    {
        auto *card = settingsCard();
        card->setObjectName(QStringLiteral("generalWidgetCard"));
        auto *cardL = cardLayout(card, kWidgetRowGap);
        addCardTitle(cardL, QStringLiteral("🧩 小组件设置"), kWidgetRowGap);
        m_widgetEnabledToggle = makeRowToggle(cardL, QStringLiteral("启用小组件"),
                                              QStringLiteral("关闭后，任何地方都无法使用小组件"));
        m_widgetAutoShowToggle = makeRowToggle(cardL, QStringLiteral("最小化时自动显示小组件"),
                                               QStringLiteral("仅当启用小组件时生效"));
        m_widgetTopmostToggle = makeRowToggle(cardL, QStringLiteral("窗口置顶"),
                                              QStringLiteral("始终显示在其它窗口上方"));
        for (SwitchToggle *toggle :
             {m_widgetEnabledToggle, m_widgetAutoShowToggle, m_widgetTopmostToggle}) {
            connect(toggle, &SwitchToggle::toggled, this, &SettingsPage::saveWidgetOptions);
        }
        layout->addWidget(card);
        m_generalCardOrder << QStringLiteral("小组件设置");
    }

    // ---- 窗口与启动（ADR-0144 / ADR-0145）----
    {
        auto *card = settingsCard();
        card->setObjectName(QStringLiteral("generalWindowCard"));
        auto *cardL = cardLayout(card);
        addCardTitle(cardL, QStringLiteral("🪟 窗口与启动"), kRowGap);

        auto *closeRow = settingRow(QStringLiteral("关闭窗口时"),
                                    QStringLiteral("点标题栏 ✕ 时"));
        m_closeTrayButton = soundStyleButton(QStringLiteral("收进托盘"));
        m_closeTrayButton->setObjectName(QStringLiteral("closeBehaviorTray"));
        m_closeExitButton = soundStyleButton(QStringLiteral("完全退出"));
        m_closeExitButton->setObjectName(QStringLiteral("closeBehaviorExit"));
        closeRow->addWidget(m_closeTrayButton, 0, Qt::AlignVCenter);
        closeRow->addSpacing(10);
        closeRow->addWidget(m_closeExitButton, 0, Qt::AlignVCenter);
        connect(m_closeTrayButton, &QPushButton::clicked, this,
                [this]() { saveCloseBehavior(CloseBehavior::Tray); });
        connect(m_closeExitButton, &QPushButton::clicked, this,
                [this]() { saveCloseBehavior(CloseBehavior::Exit); });
        cardL->addLayout(closeRow);

        m_autostartToggle = makeRowToggle(cardL, QStringLiteral("开机自启"),
                                          QStringLiteral("登录 Windows 后静默到托盘"));
        m_autostartToggle->setObjectName(QStringLiteral("autostartSwitch"));
        connect(m_autostartToggle, &SwitchToggle::toggled, this,
                &SettingsPage::saveAutostart);

        // 正常态（开 / 关）不显示状态行，也不显示开发构建提示；只有异常态才出现一行。
        m_autostartWarningHost = new QVBoxLayout;
        m_autostartWarningHost->setContentsMargins(0, 0, 0, 0);
        m_autostartWarningHost->setSpacing(4);
        cardL->addLayout(m_autostartWarningHost);

        layout->addWidget(card);
        m_generalCardOrder << QStringLiteral("窗口与启动");
    }

    // ---- 数据 ----
    {
        auto *card = settingsCard();
        card->setObjectName(QStringLiteral("generalDataCard"));
        auto *cardL = cardLayout(card);
        addCardTitle(cardL, QStringLiteral("💾 个人数据存储位置"), kRowGap);

        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
        auto *left = new QVBoxLayout;
        left->setSpacing(10); // 设计：路径输入框外边距 0,10,20,0
        left->addWidget(textLabel(QStringLiteral("数据存储路径"), 15,
                                  Theme::current().textSecondary, true));
        m_storagePathEdit = pathInput();
        // 对象名：便于调试/探针按名字定位这个输入框（与 searchEdit 等同一做法）
        m_storagePathEdit->setObjectName(QStringLiteral("storagePathEdit"));
        left->addWidget(m_storagePathEdit);
        row->addLayout(left, 1);
        row->addSpacing(20);

        auto *browse = new QPushButton(QStringLiteral("浏览..."));
        browse->setFixedSize(90, 40);
        browse->setCursor(Qt::PointingHandCursor);
        // 不抢焦点：否则点"浏览"会先让路径输入框失焦、触发一次 editingFinished，
        // 把框里还没改完的半截路径拿去校验（可能先弹一个"目录不存在"）。
        browse->setFocusPolicy(Qt::NoFocus);
        browse->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: %1; color: white; border: none; border-radius: 10px;"
            " font-size: 15px; }"
            "QPushButton:hover { background-color: %2; }")
                                  .arg(Theme::current().accentColor.name(),
                                       Theme::current().accentColorHover.name()));
        connect(browse, &QPushButton::clicked, this, &SettingsPage::browseStoragePath);
        row->addWidget(browse, 0, Qt::AlignBottom);
        cardL->addLayout(row);

        // 手动键入路径：输入过程只记「编辑中」，失焦或回车才提交
        // （自动保存设置读取存储路径输入框）。
        connect(m_storagePathEdit, &QLineEdit::textEdited, this, [this](const QString &text) {
            m_form.setDraftText(SettingsField::DataStoragePath, text.trimmed());
        });
        connect(m_storagePathEdit, &QLineEdit::editingFinished, this, [this]() {
            // 「浏览…」打开时窗口失活也会发 editingFinished：那一刻不提交半截路径。
            if (!m_storageBrowseInProgress) {
                commitStoragePath();
            }
        });
        layout->addWidget(card);
        m_generalCardOrder << QStringLiteral("个人数据存储位置");
    }

    // ---- 语音听写 ----
    layout->addWidget(buildDictationCard());
    m_generalCardOrder << QStringLiteral("语音听写");

    return page;
}

QWidget *SettingsPage::buildAboutPage()
{
    auto *page = new QWidget;
    Theme::setTransparentBackground(page);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kCardGap);

    // 整页只有一张卡片：身份、状态、自动检查与发布页入口都收在里面。
    auto *card = settingsCard();
    card->setObjectName(QStringLiteral("aboutCard"));
    auto *cardL = cardLayout(card, 10);

    // ---- 应用身份 ----
    auto *appName = new QLabel(QStringLiteral("积微"));
    QFont nameFont = appName->font();
    nameFont.setPixelSize(24);
    nameFont.setBold(true);
    appName->setFont(nameFont);
    appName->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;")
                               .arg(Theme::current().textPrimary.name()));
    cardL->addWidget(appName);

    m_aboutVersionLabel = textLabel(QString(), 13, Theme::current().textTertiary);
    m_aboutVersionLabel->setObjectName(QStringLiteral("aboutVersionLabel"));
    m_aboutVersionLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cardL->addWidget(m_aboutVersionLabel);
    cardL->addWidget(
        textLabel(QStringLiteral("番茄钟与目标管理"), 12, Theme::current().textTertiary));
    cardL->addSpacing(8);

    // ---- 状态区：8 个状态共用一块 ----
    m_aboutUpdateBox = new QWidget;
    Theme::setTransparentBackground(m_aboutUpdateBox);
    m_aboutUpdateBox->setObjectName(QStringLiteral("aboutUpdateBox"));
    auto *boxL = new QVBoxLayout(m_aboutUpdateBox);
    boxL->setContentsMargins(0, 0, 0, 0);
    boxL->setSpacing(6);

    m_aboutStateLabel = textLabel(QString(), 20, Theme::current().textPrimary, true);
    m_aboutStateLabel->setObjectName(QStringLiteral("aboutStateLabel"));
    m_aboutStateLabel->setWordWrap(true);
    boxL->addWidget(m_aboutStateLabel);

    m_aboutStateDetail = textLabel(QString(), 13, Theme::current().textTertiary);
    m_aboutStateDetail->setObjectName(QStringLiteral("aboutStateDetail"));
    m_aboutStateDetail->setWordWrap(true);
    boxL->addWidget(m_aboutStateDetail);

    m_aboutNotesSummary = textLabel(QString(), 13, Theme::current().textSecondary);
    m_aboutNotesSummary->setObjectName(QStringLiteral("aboutNotesSummary"));
    m_aboutNotesSummary->setWordWrap(true);
    boxL->addWidget(m_aboutNotesSummary);

    m_aboutNotesFull = new QTextBrowser;
    m_aboutNotesFull->setObjectName(QStringLiteral("aboutNotes"));
    m_aboutNotesFull->setOpenExternalLinks(false);
    m_aboutNotesFull->setFrameShape(QFrame::NoFrame);
    m_aboutNotesFull->setMinimumHeight(80);
    m_aboutNotesFull->setStyleSheet(QStringLiteral(
        "QTextBrowser { background: transparent; color: %1; border: none; font-size: 13px; }")
                                        .arg(Theme::current().textSecondary.name()));
    connect(m_aboutNotesFull, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        QDesktopServices::openUrl(url);
    });
    m_aboutNotesFull->hide();
    boxL->addWidget(m_aboutNotesFull);

    m_aboutNotesToggle = new QPushButton(QStringLiteral("展开全文"));
    m_aboutNotesToggle->setObjectName(QStringLiteral("aboutNotesToggle"));
    m_aboutNotesToggle->setCursor(Qt::PointingHandCursor);
    m_aboutNotesToggle->setFlat(true);
    m_aboutNotesToggle->setStyleSheet(QStringLiteral(
        "QPushButton { color: %1; background: transparent; border: none;"
        " font-size: 13px; text-align: left; padding: 0; }")
                                          .arg(Theme::current().accentColor.name()));
    connect(m_aboutNotesToggle, &QPushButton::clicked, this, [this]() {
        m_aboutNotesExpanded = !m_aboutNotesExpanded;
        renderAbout();
    });
    boxL->addWidget(m_aboutNotesToggle);

    auto *buttonRow = new QHBoxLayout;
    buttonRow->setContentsMargins(0, 8, 0, 0);
    buttonRow->setSpacing(10);

    m_aboutCheckButton = new QPushButton(QStringLiteral("检查更新"));
    m_aboutCheckButton->setObjectName(QStringLiteral("aboutCheckButton"));
    m_aboutCheckButton->setCursor(Qt::PointingHandCursor);
    m_aboutCheckButton->setStyleSheet(secondaryButtonStyleSheet());
    connect(m_aboutCheckButton, &QPushButton::clicked, this, [this]() {
        if (m_updates != nullptr) {
            m_updates->checkNow();
        }
    });
    buttonRow->addWidget(m_aboutCheckButton, 0, Qt::AlignVCenter);

    m_aboutDownloadButton = new QPushButton(QStringLiteral("前往下载"));
    m_aboutDownloadButton->setObjectName(QStringLiteral("aboutDownloadButton"));
    m_aboutDownloadButton->setCursor(Qt::PointingHandCursor);
    m_aboutDownloadButton->setStyleSheet(primaryButtonStyleSheet());
    connect(m_aboutDownloadButton, &QPushButton::clicked, this,
            &SettingsPage::openReleasePage);
    buttonRow->addWidget(m_aboutDownloadButton, 0, Qt::AlignVCenter);

    m_aboutSkipButton = new QPushButton(QStringLiteral("跳过此版本"));
    m_aboutSkipButton->setObjectName(QStringLiteral("aboutSkipButton"));
    m_aboutSkipButton->setCursor(Qt::PointingHandCursor);
    m_aboutSkipButton->setStyleSheet(secondaryButtonStyleSheet());
    connect(m_aboutSkipButton, &QPushButton::clicked, this, [this]() {
        if (m_updates == nullptr) {
            return;
        }
        if (m_updates->status().state == update::UpdateState::Skipped) {
            m_updates->unskip();
        } else {
            m_updates->skipCurrentVersion();
        }
    });
    buttonRow->addWidget(m_aboutSkipButton, 0, Qt::AlignVCenter);
    buttonRow->addStretch();
    boxL->addLayout(buttonRow);

    m_aboutErrorLabel = textLabel(QString(), 12, Theme::color(ThemeColor::StatusOrange));
    m_aboutErrorLabel->setObjectName(QStringLiteral("aboutErrorLabel"));
    m_aboutErrorLabel->setWordWrap(true);
    m_aboutErrorLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_aboutErrorLabel->hide();
    boxL->addWidget(m_aboutErrorLabel);
    cardL->addWidget(m_aboutUpdateBox);

    // ---- 低频设置：自动检查 + 发布页入口 ----
    auto *divider = new QFrame;
    divider->setFrameShape(QFrame::HLine);
    divider->setFixedHeight(1);
    divider->setStyleSheet(QStringLiteral("background-color: %1; border: none;")
                               .arg(Theme::current().borderColor.name()));
    cardL->addWidget(divider);

    auto *autoRow = new QHBoxLayout;
    autoRow->setContentsMargins(0, 2, 0, 0);
    autoRow->setSpacing(12);
    autoRow->addWidget(textLabel(QStringLiteral("自动检查更新"), 14,
                                 Theme::current().textSecondary, true));
    autoRow->addStretch();
    m_aboutAutoToggle = new SwitchToggle;
    m_aboutAutoToggle->setObjectName(QStringLiteral("aboutAutoToggle"));
    m_aboutAutoToggle->setChecked(Settings::instance().current().autoCheckUpdates);
    connect(m_aboutAutoToggle, &SwitchToggle::toggled, this, [this](bool checked) {
        if (!m_aboutSuppressAutoToggle) {
            saveAutoCheck(checked);
        }
    });
    autoRow->addWidget(m_aboutAutoToggle, 0, Qt::AlignVCenter);
    cardL->addLayout(autoRow);

    m_aboutReleaseLink = new QPushButton(QStringLiteral("打开发布页面 ↗"));
    m_aboutReleaseLink->setObjectName(QStringLiteral("aboutReleaseLink"));
    m_aboutReleaseLink->setCursor(Qt::PointingHandCursor);
    m_aboutReleaseLink->setFlat(true);
    m_aboutReleaseLink->setStyleSheet(QStringLiteral(
        "QPushButton { color: %1; background: transparent; border: none;"
        " font-size: 13px; text-align: left; padding: 0; }")
                                          .arg(Theme::current().accentColor.name()));
    connect(m_aboutReleaseLink, &QPushButton::clicked, this,
            &SettingsPage::openReleasePage);
    cardL->addWidget(m_aboutReleaseLink, 0, Qt::AlignLeft);

    layout->addWidget(card);
    layout->addStretch();
    return page;
}

QWidget *SettingsPage::buildDictationCard()
{
    auto *card = settingsCard();
    auto *cardL = cardLayout(card);
    addCardTitle(cardL, QStringLiteral("🎙 语音听写"), kRowGap);

    m_dictationRows.clear();
    // 模型列表：一行一个模型，只留名字、下载状态（✓）与一个动作。
    // 目录与镜像都是低频信息，收到下面那一段折叠区里，卡片平时就只剩这一行。
    const bool showDefaultTag = dictation::models().size() > 1;
    const Theme &theme = Theme::current();
    for (const dictation::ModelSpec &spec : dictation::models()) {
        auto *row = new QWidget;
        Theme::setTransparentBackground(row);
        auto *rowL = new QHBoxLayout(row);
        rowL->setContentsMargins(2, 4, 2, 4);
        rowL->setSpacing(8);

        auto *nameLabel = textLabel(spec.displayName, 15, theme.textPrimary, true);
        // 手动拷模型的人要知道落点目录名（与 OpenChamber 的下载目录名不一定相同）。
        nameLabel->setToolTip(QStringLiteral("模型目录：%1").arg(spec.id));
        rowL->addWidget(nameLabel);
        if (showDefaultTag && spec.isDefault) {
            rowL->addWidget(textLabel(QStringLiteral("默认"), 12, theme.textTertiary));
        }
        rowL->addStretch();

        DictationModelRow entry;
        entry.modelId = spec.id;
        entry.status = textLabel(QString(), 13, theme.textTertiary);
        entry.status->setObjectName(QStringLiteral("dictationModelStatus_") + spec.id);
        rowL->addWidget(entry.status, 0, Qt::AlignVCenter);

        // 目录里有多条时，就绪的那条可以点「使用」切过去；当前那条显示「使用中」。
        entry.use = new QPushButton;
        entry.use->setObjectName(QStringLiteral("dictationUse_") + spec.id);
        entry.use->setFixedHeight(28);
        entry.use->setMinimumWidth(64);
        entry.use->setCursor(Qt::PointingHandCursor);
        entry.use->hide();
        rowL->addWidget(entry.use, 0, Qt::AlignVCenter);

        entry.action = new QPushButton;
        entry.action->setObjectName(QStringLiteral("dictationAction_") + spec.id);
        entry.action->setFixedHeight(32);
        entry.action->setMinimumWidth(76);
        entry.action->setCursor(Qt::PointingHandCursor);
        entry.action->hide();
        rowL->addWidget(entry.action, 0, Qt::AlignVCenter);

        const QString modelId = spec.id;
        connect(entry.use, &QPushButton::clicked, this,
                [this, modelId]() { selectDictationModel(modelId); });
        connect(entry.action, &QPushButton::clicked, this, [this, modelId]() {
            dictation::ModelDownloader *downloader = dictation::Service::downloader();
            // 正在下这一条：这颗按钮就是「取消」；别的模型在下载时它是灰的。
            if (downloader->isRunning() && downloader->spec().id == modelId) {
                downloader->cancel();
                return;
            }
            startDictationDownload(modelId);
        });

        cardL->addWidget(row);
        m_dictationRows.append(entry);
    }

    // 下载进度：只在下载中占位置（隐藏时布局自动收起）。
    m_dictationProgressRow = new QWidget;
    Theme::setTransparentBackground(m_dictationProgressRow);
    auto *progressL = new QHBoxLayout(m_dictationProgressRow);
    progressL->setContentsMargins(0, 0, 0, 0);
    progressL->setSpacing(10);
    m_dictationProgress = new QProgressBar;
    m_dictationProgress->setRange(0, 1000);
    m_dictationProgress->setValue(0);
    m_dictationProgress->setTextVisible(false);
    m_dictationProgress->setFixedHeight(6);
    m_dictationProgress->setStyleSheet(QStringLiteral(
        "QProgressBar { background-color: %1; border: none; border-radius: 3px; }"
        "QProgressBar::chunk { background-color: %2; border-radius: 3px; }")
                                           .arg(Theme::current().borderColor.name(),
                                                Theme::current().accentColor.name()));
    progressL->addWidget(m_dictationProgress, 1);
    m_dictationStageLabel = textLabel(QString(), 13, Theme::current().textTertiary);
    progressL->addWidget(m_dictationStageLabel, 0, Qt::AlignVCenter);
    m_dictationProgressRow->hide();
    cardL->addWidget(m_dictationProgressRow);

    // 失败 / 取消的那句话：就地显示，不弹模态。
    m_dictationMessageLabel = textLabel(QString(), 13, Theme::color(ThemeColor::StatusRed));
    m_dictationMessageLabel->setObjectName(QStringLiteral("dictationMessageLabel"));
    m_dictationMessageLabel->setWordWrap(true);
    m_dictationMessageLabel->hide();
    cardL->addWidget(m_dictationMessageLabel);

    // 低频设置（模型目录 / 下载镜像）收进一段折叠区：平时只占「▸ …」一行。
    auto *advancedHeader = disclosureHeader(QStringLiteral("模型目录与下载镜像"));
    auto *advancedPanel = new QWidget;
    Theme::setTransparentBackground(advancedPanel);
    auto *advancedL = new QVBoxLayout(advancedPanel);
    advancedL->setContentsMargins(2, 0, 0, 0);
    advancedL->setSpacing(8);

    advancedL->addWidget(textLabel(QStringLiteral("模型目录"), 13, theme.textSecondary, true));
    m_dictationRootPathLabel = textLabel(QString(), 12, theme.textTertiary);
    m_dictationRootPathLabel->setObjectName(QStringLiteral("dictationModelsRoot"));
    m_dictationRootPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_dictationRootPathLabel->setWordWrap(true);
    auto *pathRow = new QHBoxLayout;
    pathRow->setContentsMargins(0, 0, 0, 0);
    pathRow->setSpacing(8);
    pathRow->addWidget(m_dictationRootPathLabel, 1);
    auto *openDirButton = new QPushButton(QStringLiteral("打开目录"));
    openDirButton->setObjectName(QStringLiteral("dictationOpenDir"));
    openDirButton->setFixedHeight(28);
    openDirButton->setMinimumWidth(76);
    openDirButton->setCursor(Qt::PointingHandCursor);
    openDirButton->setStyleSheet(secondaryButtonStyleSheet());
    connect(openDirButton, &QPushButton::clicked, this, []() {
        const QString root = dictation::Service::modelPathsForApp().root;
        QDir().mkpath(root);
        QDesktopServices::openUrl(QUrl::fromLocalFile(root));
    });
    pathRow->addWidget(openDirButton, 0, Qt::AlignTop);
    advancedL->addLayout(pathRow);

    advancedL->addSpacing(8);
    advancedL->addWidget(textLabel(QStringLiteral("下载镜像"), 13, theme.textSecondary, true));
    m_dictationMirrorEdit = mirrorInput();
    m_dictationMirrorEdit->setObjectName(QStringLiteral("dictationMirrorEdit"));
    m_dictationMirrorEdit->setPlaceholderText(kDictationMirrorPlaceholder);
    m_dictationMirrorEdit->setText(g_dictationMirror);
    advancedL->addWidget(m_dictationMirrorEdit);
    auto *mirrorHint = textLabel(
        QStringLiteral("留空 = 默认（ModelScope）。镜像只保存在本次运行的内存里"
                       "（settings.json 还没有这个字段），重启后回到默认。"),
        12, theme.textTertiary);
    mirrorHint->setWordWrap(true);
    advancedL->addWidget(mirrorHint);
    advancedPanel->hide();

    auto *advancedWrap = new QWidget;
    Theme::setTransparentBackground(advancedWrap);
    auto *advancedWrapL = new QVBoxLayout(advancedWrap);
    advancedWrapL->setContentsMargins(0, 0, 0, 0);
    advancedWrapL->setSpacing(6);
    advancedWrapL->addWidget(advancedHeader);
    advancedWrapL->addWidget(advancedPanel);
    connect(advancedHeader, &QPushButton::toggled, this,
            [advancedHeader, advancedPanel](bool open) {
                // 展开/收起改的是高度：冻住滚动区重绘、把挂起的布局请求当场算完，
                // 否则第一帧会先按旧高度画一遍（看着就是闪一下）。
                layout_settle::withoutIntermediateFrame(advancedPanel, [&]() {
                    advancedHeader->setText(open ? QStringLiteral("▾ 模型目录与下载镜像")
                                                 : QStringLiteral("▸ 模型目录与下载镜像"));
                    advancedPanel->setVisible(open);
                });
            });
    cardL->addWidget(advancedWrap);

    // 下载器是应用级的（页面重建不会掐断下载），页面只订阅与呈现。
    // 页面或「通用」分类不可见时只记脏：进度/阶段/结果等下一次真的打开再补一次，
    // 不在后台改一棵看不见的控件树（下回来时 `refreshDictationModel()` 会按下载器
    // 当前状态重画，消息也补在那一刻）。
    using Stage = dictation::ModelDownloader::Stage;
    dictation::ModelDownloader *downloader = dictation::Service::downloader();
    connect(downloader, &dictation::ModelDownloader::progress, this,
            [this](qint64 received, qint64 total) {
                if (dictationSectionVisible()) {
                    updateDictationProgress(received, total);
                } else {
                    m_dictationDirty = true;
                }
            });
    connect(downloader, &dictation::ModelDownloader::stageChanged, this, [this](Stage) {
        if (dictationSectionVisible()) {
            refreshDictationModel();
        } else {
            m_dictationDirty = true;
        }
    });
    connect(downloader, &dictation::ModelDownloader::finished, this, [this]() {
        // 引擎已经在 Service 里换成刚装好的模型、窗口也刷新过了；这里只更新本页。
        if (dictationSectionVisible()) {
            refreshDictationModel();
            showDictationMessage(QStringLiteral("模型下载完成，语音听写可以用了。"), false);
        } else {
            m_dictationDirty = true;
            queueDictationMessage(QStringLiteral("模型下载完成，语音听写可以用了。"), false);
        }
    });
    connect(downloader, &dictation::ModelDownloader::failed, this, [this](const QString &message) {
        if (dictationSectionVisible()) {
            refreshDictationModel();
            showDictationMessage(message, true);
        } else {
            m_dictationDirty = true;
            queueDictationMessage(message, true);
        }
    });
    connect(downloader, &dictation::ModelDownloader::cancelled, this, [this]() {
        if (dictationSectionVisible()) {
            refreshDictationModel();
            showDictationMessage(QStringLiteral("已取消下载，已下载的部分没有保留。"), false);
        } else {
            m_dictationDirty = true;
            queueDictationMessage(QStringLiteral("已取消下载，已下载的部分没有保留。"), false);
        }
    });
    connect(m_dictationMirrorEdit, &QLineEdit::textChanged, this,
            [](const QString &text) { g_dictationMirror = text.trimmed(); });

    refreshDictationModel();
    return card;
}

void SettingsPage::refreshDictationModel()
{
    if (m_dictationRows.isEmpty()) {
        return;
    }
    if (!dictationSectionVisible()) {
        // 页面或「通用」分类不可见：不要改一棵看不见的控件树；打开时再按最新状态补。
        m_dictationDirty = true;
        return;
    }

    dictation::ModelDownloader *downloader = dictation::Service::downloader();
    const bool running = downloader->isRunning();
    const QString runningId = running ? downloader->spec().id : QString();
    const QString activeId = dictation::Service::spec().id;

    for (const DictationModelRow &row : m_dictationRows) {
        const dictation::ModelSpec *spec = dictation::modelById(row.modelId);
        if (spec == nullptr) {
            continue;
        }
        const bool thisRunning = running && spec->id == runningId;
        const dictation::ModelState state = dictation::Service::modelState(*spec);

        // 已下载用对勾；其余状态保留一句原因，颜色只提示"能不能用"。
        QString status;
        QColor statusColor = Theme::current().textTertiary;
        switch (state) {
        case dictation::ModelState::Ready:
            status = QStringLiteral("✓ 已下载");
            statusColor = Theme::color(ThemeColor::StatusGreen);
            break;
        case dictation::ModelState::Incomplete:
            status = QStringLiteral("文件不完整");
            statusColor = Theme::color(ThemeColor::StatusOrange);
            break;
        case dictation::ModelState::Corrupt:
            status = QStringLiteral("校验失败");
            statusColor = Theme::color(ThemeColor::StatusRed);
            break;
        case dictation::ModelState::Missing:
        default: {
            const qint64 bytes = dictation::totalBytes(*spec);
            status = QStringLiteral("未下载（约 %1 MB）")
                         .arg((bytes + 1024 * 1024 - 1) / (1024 * 1024));
            break;
        }
        }
        if (thisRunning) {
            status = QStringLiteral("下载中…");
            statusColor = Theme::current().accentColor;
        }
        applyTextStyle(row.status, 13, statusColor);
        row.status->setText(status);

        // 只有“就绪、且不是正在下载的这一条”才谈得上切换；当前模型显示「使用中」。
        const bool active = spec->id == activeId;
        if (m_dictationRows.size() > 1 && state == dictation::ModelState::Ready && !thisRunning) {
            row.use->setText(active ? QStringLiteral("使用中") : QStringLiteral("使用"));
            row.use->setStyleSheet(secondaryButtonStyleSheet());
            row.use->setEnabled(!active);
            row.use->show();
        } else {
            row.use->hide();
        }

        // 就绪后不再露下载按钮（本轮没有升级）；下载中这一行是「取消」，其它行禁用。
        if (thisRunning) {
            row.action->setText(QStringLiteral("取消"));
            row.action->setStyleSheet(secondaryButtonStyleSheet());
            row.action->setEnabled(true);
            row.action->show();
        } else if (state == dictation::ModelState::Ready) {
            row.action->hide();
        } else {
            row.action->setText(state == dictation::ModelState::Missing
                                    ? QStringLiteral("下载")
                                    : QStringLiteral("重新下载"));
            row.action->setStyleSheet(state == dictation::ModelState::Missing
                                          ? primaryButtonStyleSheet()
                                          : secondaryButtonStyleSheet());
            row.action->setEnabled(!running);
            row.action->show();
        }
    }

    m_dictationRootPathLabel->setText(
        QDir::toNativeSeparators(dictation::Service::modelPathsForApp().root));

    m_dictationProgressRow->setVisible(running);
    if (running) {
        updateDictationProgress(downloader->received(), downloader->total());
    }
    // 下载中改镜像不会生效（start() 已经读过地址），别让用户以为改了就有用。
    m_dictationMirrorEdit->setEnabled(!running);
}

void SettingsPage::updateDictationProgress(qint64 received, qint64 total)
{
    if (m_dictationProgress == nullptr) {
        return;
    }
    if (!dictationSectionVisible()) {
        m_dictationDirty = true;
        return;
    }

    using Stage = dictation::ModelDownloader::Stage;
    const Stage stage = dictation::Service::downloader()->stage();
    int value = 0;
    QString text;
    switch (stage) {
    case Stage::Downloading:
        value = total > 0 ? int(qBound<qint64>(0, received, total) * 1000 / total) : 0;
        text = QStringLiteral("下载中 %1%").arg(value / 10);
        break;
    case Stage::Verifying:
        value = 1000; // 文件已经收齐，逐文件算 sha256
        text = QStringLiteral("校验中…");
        break;
    case Stage::Installing:
        value = 1000;
        text = QStringLiteral("安装中…");
        break;
    case Stage::Idle:
        break;
    }
    m_dictationProgress->setValue(value);
    m_dictationStageLabel->setText(text);
}

void SettingsPage::queueDictationMessage(const QString &text, bool error)
{
    m_dictationMessagePending = true;
    m_dictationPendingText = text;
    m_dictationPendingError = error;
}

bool SettingsPage::aboutSectionVisible() const
{
    return isVisible() && m_currentTab == 3 && m_subPageWidgets[3] != nullptr
           && m_subPageWidgets[3]->isVisible();
}

bool SettingsPage::dictationSectionVisible() const
{
    return isVisible() && m_currentTab == 2 && m_subPageWidgets[2] != nullptr
           && m_subPageWidgets[2]->isVisible();
}

void SettingsPage::flushDeferredRefreshes()
{
    if (m_aboutDirty && aboutSectionVisible() && m_aboutStateLabel != nullptr) {
        renderAbout();
    }
    if (m_dictationDirty && dictationSectionVisible()) {
        m_dictationDirty = false;
        refreshDictationModel();
        if (m_dictationMessagePending) {
            m_dictationMessagePending = false;
            showDictationMessage(m_dictationPendingText, m_dictationPendingError);
            m_dictationPendingText.clear();
        }
    }
}

void SettingsPage::startDictationDownload(const QString &modelId)
{
    const dictation::ModelSpec *spec = dictation::modelById(modelId);
    if (spec == nullptr) {
        return;
    }
    showDictationMessage(QString(), false);
    g_dictationMirror = m_dictationMirrorEdit->text().trimmed();
    // 下载中同一行的按钮变「取消」；装好后不会自动切过去，仍由「使用」决定（ADR-0160）。
    dictation::Service::downloader()->start(dictation::Service::modelPathsForApp(*spec), *spec,
                                            g_dictationMirror);
    refreshDictationModel();
}

void SettingsPage::selectDictationModel(const QString &modelId)
{
    const dictation::ModelSpec *spec = dictation::modelById(modelId);
    if (spec == nullptr || spec->kind != dictation::ModelKind::Asr) {
        return;
    }
    if (dictation::Service::modelState(*spec) != dictation::ModelState::Ready) {
        return; // 没下完 / 校验不过的模型不给切
    }
    if (dictation::Service::spec().id == modelId) {
        return;
    }
    if (!Settings::instance().setAsrModelId(modelId)) {
        showDictationMessage(QStringLiteral("没记住这个选择（settings.json 写不进去）。"), true);
        return;
    }
    // 立即换引擎的模型：worker 会卸掉旧 recognizer，下一次听写按新模型懒加载。
    dictation::Service::reloadModel();
    refreshDictationModel();
    showDictationMessage(
        QStringLiteral("已切换到 %1，下次听写生效。").arg(spec->displayName), false);
}

void SettingsPage::showDictationMessage(const QString &text, bool error)
{
    if (m_dictationMessageLabel == nullptr) {
        return;
    }
    if (!dictationSectionVisible()) {
        // 结果/失败消息等下一次打开「通用」时补上（`flushDeferredRefreshes()`）。
        queueDictationMessage(text, error);
        return;
    }
    if (text.isEmpty()) {
        m_dictationMessageLabel->hide();
        m_dictationMessagePending = false;
        return;
    }
    applyTextStyle(m_dictationMessageLabel, 13,
                   error ? Theme::color(ThemeColor::StatusRed)
                         : Theme::current().textSecondary);
    m_dictationMessageLabel->setText(text);
    m_dictationMessageLabel->show();
}

void SettingsPage::ensureTab(int index)
{
    if (index < 0 || index >= 4 || m_subPages == nullptr || m_subPageWidgets[index] != nullptr) {
        return;
    }
    QWidget *page = nullptr;
    switch (index) {
    case 0:
        page = buildClockPage();
        break;
    case 1:
        page = buildSoundPage();
        break;
    case 2:
        page = buildGeneralPage();
        break;
    case 3:
        page = buildAboutPage();
        break;
    default:
        return;
    }
    if (page == nullptr) {
        return;
    }
    m_subPageWidgets[index] = page;
    page->setVisible(false);
    if (auto *layout = qobject_cast<QVBoxLayout *>(m_subPages->layout())) {
        // 按分类下标插入：先建后面的、再补前面的，最终顺序仍是 计时 / 声音 / 通用 / 关于。
        layout->insertWidget(index, page);
    } else {
        page->setParent(m_subPages); // 兜底：至少跟着页面一起析构
    }
    // 构造期由紧随其后的 `loadFromSettings()` 统一装；之后第一次点开分类在这里装当前值。
    loadTabFromSettings(index);
}

void SettingsPage::ensureAllTabs()
{
    for (int i = 0; i < 4; ++i) {
        ensureTab(i);
    }
}

void SettingsPage::loadTabFromSettings(int index)
{
    if (!m_uiReady) {
        return;
    }
    switch (index) {
    case 0:
        syncClockWidgets();
        break;
    case 1:
        syncSoundWidgets();
        break;
    case 2:
        syncGeneralWidgets();
        break;
    case 3:
        syncAboutWidgets();
        break;
    default:
        break;
    }
}

SettingsFormSnapshot SettingsPage::formSnapshot() const
{
    Settings &settings = Settings::instance();
    // `current()` 会按需重建快照；修订号必须在它之后取。
    const AppSettings &current = settings.current();
    SettingsFormSnapshot snapshot;
    snapshot.values.workMinutes = current.workDuration;
    snapshot.values.breakMinutes = current.breakDuration;
    snapshot.values.longBreakMinutes = current.longBreakDuration;
    snapshot.values.sessionsBeforeLongBreak = current.sessionsBeforeLongBreak;
    snapshot.values.countdownDays = current.countdownDefaultDays;
    snapshot.values.countdownHours = current.countdownDefaultHours;
    snapshot.values.countdownMinutes = current.countdownDefaultMinutes;
    snapshot.values.countdownSeconds = current.countdownDefaultSeconds;
    snapshot.values.notificationEnabled = current.notificationSoundEnabled;
    snapshot.values.notificationVolume = current.notificationSoundVolume;
    // 读到老数据的"音效四"时在这里回落成"音效一"，**不回写文件**（ADR-0019 第 6 节）。
    snapshot.values.notificationPreset =
        normalizedSoundPresetName(settings.notificationSoundName());
    snapshot.values.whiteNoiseEnabled = current.whiteNoiseEnabled;
    snapshot.values.whiteNoiseStates = settings.whiteNoiseStatesText();
    snapshot.values.widgetEnabled = current.widgetWindowEnabled;
    snapshot.values.widgetAutoShow = current.autoShowWidgetOnMinimize;
    snapshot.values.widgetTopmost = current.widgetWindowTopmost;
    snapshot.values.themeDark = current.themeIsDark;
    snapshot.values.closeBehavior = current.closeBehavior;
    snapshot.values.autostartEnabled = current.autostartEnabled;
    snapshot.values.dataStoragePath = settings.dataStoragePath();
    snapshot.values.autoCheckUpdates = current.autoCheckUpdates;
    snapshot.revision = settings.revision();
    return snapshot;
}

void SettingsPage::loadFromSettings()
{
    // 从 Settings 模块取当前磁盘上的设置（按文件指纹惰性重读）。
    //
    // 这里只把**快照**交给表单：修订号变了才覆盖干净字段；用户正在改 / 已改但
    // 没保存成功的字段由 SettingsForm 保持原样（此前是整组重写控件，外部改动
    // 在页面可见时根本看不到，页面一保存又按旧值写回）。
    Settings &settings = Settings::instance();
    settings.current(); // 先让读侧按需重建快照，修订号才是这一份的
    const quint64 revision = settings.revision();
    const bool changed = !m_uiReady || revision != m_form.revision();
    if (changed) {
        const SettingsFormSnapshot snapshot = formSnapshot();
        if (!m_uiReady) {
            m_form.reset(snapshot);
        } else {
            m_form.applyRevision(snapshot);
        }
        syncClockWidgets();
        syncSoundWidgets();
        syncGeneralWidgets();
        syncAboutWidgets();
    } else if (m_widgetEnabledToggle != nullptr) {
        // 设置值没变，但这两样不归 settings.json 管：开机自启可能被系统/别的进程改过，
        // 模型文件可能被下载器/用户删掉。每次显示仍看一次盘（只更新它们自己）。
        refreshAutostartState();
        refreshDictationModel();
    }
    m_uiReady = true;
}

void SettingsPage::syncClockWidgets()
{
    if (m_workEdit == nullptr) {
        return; // 计时分类还没建
    }
    const SettingsFormValues &values = m_form.values();
    m_workEdit->setText(QString::number(values.workMinutes));
    m_breakEdit->setText(QString::number(values.breakMinutes));
    m_longBreakEdit->setText(QString::number(values.longBreakMinutes));
    m_sessionsEdit->setText(QString::number(values.sessionsBeforeLongBreak));
    m_countdownEdits[0]->setText(QString::number(values.countdownDays));
    m_countdownEdits[1]->setText(QString::number(values.countdownHours));
    m_countdownEdits[2]->setText(QString::number(values.countdownMinutes));
    m_countdownEdits[3]->setText(QString::number(values.countdownSeconds));
}

void SettingsPage::syncSoundWidgets()
{
    if (m_notificationToggle == nullptr) {
        return; // 声音分类还没建
    }
    const SettingsFormValues &values = m_form.values();
    {
        const QSignalBlocker block(m_notificationToggle);
        m_notificationToggle->setChecked(values.notificationEnabled);
    }

    // 预设按钮的选中态就是"当前用哪个"的唯一表达（不再另起一行文字）。
    {
        const QStringList soundNames = notificationSoundNames();
        const int count = qMin(int(m_soundButtons.size()), int(soundNames.size()));
        for (int i = 0; i < count; ++i) {
            m_soundButtons.at(i)->setChecked(soundNames.at(i) == values.notificationPreset);
        }
    }
    {
        const QSignalBlocker block(m_notificationVolume);
        m_notificationVolume->setValue(values.notificationVolume);
        m_notificationVolumeValue->setText(QStringLiteral("%1%").arg(values.notificationVolume));
    }
    // 失败回退 / 外部改动都要让听感跟上已保存值（拖动时 AudioService 是逐格改的）。
    AudioService::instance().setNotificationVolume(values.notificationVolume);

    {
        const QSignalBlocker block(m_whiteNoiseToggle);
        m_whiteNoiseToggle->setChecked(values.whiteNoiseEnabled);
    }

    // 白噪音状态："名称,启用,音量" —— 解析归 data/SettingsText（与 AudioService 读的时候
    // 同一套口径；此前两处各写一份，默认音量也是各写一份）。
    const QVector<WhiteNoiseState> persisted = parseWhiteNoiseStates(values.whiteNoiseStates);
    {
        const auto &definitions = AudioService::instance().whiteNoises();
        const int count = qMin(kNoiseCount, int(definitions.size()));
        for (int i = 0; i < count; ++i) {
            const WhiteNoiseState state = whiteNoiseStateFor(persisted, definitions.at(i).name);
            m_noiseEnabled[i] = state.enabled;
            m_noiseVolumes[i] = state.volume;
        }
    }
    for (int i = 0; i < m_noiseTiles.size(); ++i) {
        {
            const QSignalBlocker block(m_noiseSliders.at(i));
            m_noiseSliders.at(i)->setValue(m_noiseVolumes.at(i));
        }
        m_noiseTiles.at(i)->setNoiseEnabled(m_noiseEnabled.at(i));
        // 正在播白噪音时也要按已保存值回退（与提示音音量同一条）。
        AudioService::instance().updateWhiteNoiseState(
            {AudioService::instance().whiteNoises().at(i).name, m_noiseEnabled.at(i),
             m_noiseVolumes.at(i)});
    }
}

void SettingsPage::syncGeneralWidgets()
{
    if (m_widgetEnabledToggle == nullptr) {
        return; // 通用分类还没建
    }
    const SettingsFormValues &values = m_form.values();
    m_widgetEnabledToggle->setChecked(values.widgetEnabled);
    m_widgetAutoShowToggle->setChecked(values.widgetAutoShow);
    m_widgetTopmostToggle->setChecked(values.widgetTopmost);

    m_themeButtons[0]->setChecked(!values.themeDark);
    m_themeButtons[1]->setChecked(values.themeDark);

    syncStoragePathEdit();

    // ---- 通用 → 窗口与启动 ----
    m_closeTrayButton->setChecked(values.closeBehavior == CloseBehavior::Tray);
    m_closeExitButton->setChecked(values.closeBehavior == CloseBehavior::Exit);
    {
        const QSignalBlocker block(m_autostartToggle);
        m_autostartToggle->setChecked(values.autostartEnabled);
    }
    refreshAutostartState();

    // 模型可能在设置页关着的时候下载完 / 被删掉：每次打开都重新看盘。
    refreshDictationModel();
}

void SettingsPage::syncStoragePathEdit()
{
    if (m_storagePathEdit == nullptr) {
        return;
    }
    const QString path = m_form.values().dataStoragePath;
    if (m_storagePathEdit->text() != path) {
        m_storagePathEdit->setText(path);
    }
}

void SettingsPage::syncAboutWidgets()
{
    if (m_aboutAutoToggle == nullptr) {
        return; // 关于分类还没建
    }
    m_aboutSuppressAutoToggle = true;
    m_aboutAutoToggle->setChecked(m_form.values().autoCheckUpdates);
    m_aboutSuppressAutoToggle = false;
    m_aboutVersionLabel->setText(QStringLiteral("版本 %1")
                                     .arg(QCoreApplication::applicationVersion()));
    if (aboutSectionVisible()) {
        renderAbout();
    } else {
        m_aboutDirty = true;
    }
}

void SettingsPage::ensureContentAttached()
{
    if (m_contentAttached || m_scroll == nullptr || m_content == nullptr) {
        return;
    }
    m_contentAttached = true;
    m_scroll->setWidget(m_content);
    // 初始分类（构造期只记下，不点按钮）：现在内容已经上屏，点一下只做显隐与配色。
    // 这时 emoji 的字体回退已经由 GlyphWarmup 付过（或本次挂载付过），不再落在启动上。
    if (!m_initialTabApplied && m_currentTab >= 0 && m_currentTab < 4
        && m_navButtons[m_currentTab] != nullptr) {
        m_initialTabApplied = true;
        m_navButtons[m_currentTab]->click();
    }
}

qint64 SettingsPage::prewarm()
{
    // 只做“把内容挂上”，不重读设置（构造期已经 loadFromSettings 过；外部变化由 showEvent
    // 的 loadFromSettings 补）。先挂上，首帧/预热的 emoji 成本已经在 GlyphWarmup 里付过。
    QElapsedTimer timer;
    timer.start();
    ensureContentAttached();
    m_lastPrewarmMicros = timer.nsecsElapsed() / 1000;
    return m_lastPrewarmMicros;
}

void SettingsPage::showEvent(QShowEvent *event)
{
    // 用户点得比空闲预热早：这里兜底挂上并付那一次 emoji 字体回退。
    ensureContentAttached();
    QWidget::showEvent(event);
    QElapsedTimer timer;
    timer.start();
    loadFromSettings();
    m_lastShowLoadMicros = timer.nsecsElapsed() / 1000;
    flushDeferredRefreshes();
}

void SettingsPage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_navWrap == nullptr) {
        return;
    }
    // 440 是 4 个 tab 的舒适宽度；窗口更窄时收到可用宽度（100%），不换行、不缩图标。
    m_navWrap->setFixedWidth(qMin(440, qMax(0, width() - 40)));
    if (m_aboutNavDot != nullptr && m_navButtons[3] != nullptr) {
        m_aboutNavDot->move(qMax(0, m_navButtons[3]->width() - 9), 4);
    }
}

void SettingsPage::toggleNoiseTile(int index)
{
    m_noiseEnabled[index] = !m_noiseEnabled.at(index);
    const auto &definitions = AudioService::instance().whiteNoises();
    AudioService::instance().updateWhiteNoiseState(
        {definitions.at(index).name, m_noiseEnabled.at(index), m_noiseVolumes.at(index)});

    m_noiseTiles.at(index)->setNoiseEnabled(m_noiseEnabled.at(index));
    saveWhiteNoiseStates();
}

SettingsForm::CommitResult SettingsPage::commitGroup(SettingsGroup group,
                                                     const SettingsForm::Writer &writer,
                                                     bool notifySaved, bool reportFailure)
{
    const SettingsForm::CommitResult result = m_form.commit(group, writer);
    if (result == SettingsForm::CommitResult::Failed) {
        // 失败回退**显示**：控件回到上一次已保存值；表单里的脏标记保留（下一次重试
        // 仍知道这一格没落盘），主窗也不会收到 settingsSaved 去应用新值。
        switch (group) {
        case SettingsGroup::Durations:
        case SettingsGroup::Countdown:
            syncClockWidgets();
            break;
        case SettingsGroup::Sounds:
        case SettingsGroup::WhiteNoise:
            syncSoundWidgets();
            break;
        case SettingsGroup::Widget:
        case SettingsGroup::Appearance:
        case SettingsGroup::CloseBehavior:
        case SettingsGroup::Autostart:
        case SettingsGroup::DataPath:
            syncGeneralWidgets();
            break;
        case SettingsGroup::About:
            syncAboutWidgets();
            break;
        case SettingsGroup::Count:
            break;
        }
        if (reportFailure) {
            reportSaveResult(false);
        }
    } else if (result == SettingsForm::CommitResult::Saved && notifySaved) {
        emit settingsSaved();
    }
    return result;
}

void SettingsPage::saveDurations()
{
    const SettingsFormValues &saved = m_form.savedValues();
    // 解析失败时恢复为"当前已保存值"而非硬编码默认值。
    // 只有解析成功的字段会变成脏字段，commit 只写这些。
    const auto parse = [this](QLineEdit *edit, SettingsField field, int savedValue,
                              int max = 9999) {
        bool ok = false;
        const int value = edit->text().toInt(&ok);
        if (!ok || value <= 0 || value > max) {
            m_form.revertField(field);
            edit->setText(QString::number(savedValue));
            return;
        }
        m_form.setInt(field, value);
    };
    parse(m_workEdit, SettingsField::WorkMinutes, saved.workMinutes);
    parse(m_breakEdit, SettingsField::BreakMinutes, saved.breakMinutes);
    parse(m_longBreakEdit, SettingsField::LongBreakMinutes, saved.longBreakMinutes);
    parse(m_sessionsEdit, SettingsField::SessionsBeforeLongBreak,
          saved.sessionsBeforeLongBreak, 999);
    commitGroup(SettingsGroup::Durations, writeDurations, true);
}

void SettingsPage::saveCountdownDefaults()
{
    const SettingsFormValues &saved = m_form.savedValues();
    const auto parse = [this](QLineEdit *edit, SettingsField field, int savedValue, int max) {
        bool ok = false;
        const int value = edit->text().toInt(&ok);
        if (!ok || value < 0 || value > max) {
            m_form.revertField(field);
            edit->setText(QString::number(savedValue));
            return;
        }
        m_form.setInt(field, value);
    };
    parse(m_countdownEdits[0], SettingsField::CountdownDays, saved.countdownDays, 999);
    parse(m_countdownEdits[1], SettingsField::CountdownHours, saved.countdownHours, 23);
    parse(m_countdownEdits[2], SettingsField::CountdownMinutes, saved.countdownMinutes, 59);
    parse(m_countdownEdits[3], SettingsField::CountdownSeconds, saved.countdownSeconds, 59);
    commitGroup(SettingsGroup::Countdown, writeCountdown, true);
}

void SettingsPage::browseStoragePath()
{
    // 「浏览…」是"选择后再提交"：对话框期间输入框失焦不算提交；取消则丢掉这次草稿。
    m_storageBrowseInProgress = true;
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择数据存储文件夹"));
    m_storageBrowseInProgress = false;
    if (dir.isEmpty()) {
        // 取消：输入框里可能还有半截手打路径，回到已保存值（不提交）。
        m_form.revertField(SettingsField::DataStoragePath);
        syncStoragePathEdit();
        return;
    }
    m_storagePathEdit->setText(dir);
    m_form.setDraftText(SettingsField::DataStoragePath, dir);
    m_form.commitDraft(SettingsField::DataStoragePath);
    commitStoragePath();
}

void SettingsPage::commitStoragePath()
{
    const QString path = m_storagePathEdit->text().trimmed();
    if (path.isEmpty()) {
        // 空路径不再静默忽略：明确告诉用户，并把输入框退回已保存值。
        m_form.revertField(SettingsField::DataStoragePath);
        syncStoragePathEdit();
        MessageBoxWindow::information(this, QStringLiteral("存储路径无效"),
                                      QStringLiteral("数据存储路径不能为空。"));
        return;
    }
    if (path == m_form.savedValues().dataStoragePath) {
        // 没有改动：丢掉草稿，不写盘。
        m_form.revertField(SettingsField::DataStoragePath);
        syncStoragePathEdit();
        return;
    }
    if (!validateStoragePath(path)) {
        m_form.revertField(SettingsField::DataStoragePath);
        syncStoragePathEdit();
        return;
    }

    m_form.setDraftText(SettingsField::DataStoragePath, path);
    m_form.commitDraft(SettingsField::DataStoragePath);
    // **先验证、后提交**（ADR-0165）：`applyDataPath` 先问所有窗口能不能离开旧目录，
    // 再写设置，最后才换路径。任何一步失败都不留下“显示新路径但实际没切”的状态。
    const AppContext::DataPathSwitchResult switched = m_context.applyDataPath(path);
    if (switched != AppContext::DataPathSwitchResult::Switched
        && switched != AppContext::DataPathSwitchResult::Unchanged) {
        // 设置文件与上下文都没动：表单回到已保存值（输入框也跟着回退）。
        m_form.revertField(SettingsField::DataStoragePath);
        syncStoragePathEdit();
        if (switched == AppContext::DataPathSwitchResult::SettingsWriteFailed) {
            MessageBoxWindow::information(
                this, QStringLiteral("切换数据目录失败"),
                QStringLiteral("新路径没有写入设置，仍停在原数据目录；"
                               "请检查设置文件是否可写后重试。"));
        }
        // `RejectedByGuard`：拒绝的窗口已经说明了原因（板窗的“旧板没有保存成功”）。
        return;
    }
    // 设置文件已经由 `applyDataPath` 写好；这里只把表单这一格记成已提交，不重复写盘。
    const auto result =
        commitGroup(SettingsGroup::DataPath,
                    [](const SettingsFormValues &, quint32) { return true; }, true);
    if (result == SettingsForm::CommitResult::Failed) {
        syncStoragePathEdit();
    }
}

bool SettingsPage::validateStoragePath(const QString &path)
{
    // 先校验目录：打错路径如果直接落盘并生效，页面会立刻变空（读不到 goals/sessions）。
    const QFileInfo info(path);
    if (info.exists() && !info.isDir()) {
        MessageBoxWindow::information(this, QStringLiteral("存储路径无效"),
                                      QStringLiteral("这个路径是个文件，不是文件夹：\n%1")
                                          .arg(path));
        return false;
    }
    if (!info.exists()) {
        // 目录不存在：问一次要不要创建（不默认创建，免得打错一个字就静默写到新目录里）。
        if (!ConfirmDialog::ask(this, QStringLiteral("目录不存在"),
                                QStringLiteral("这个文件夹还不存在：\n%1\n\n要现在创建它吗？")
                                    .arg(path),
                                QStringLiteral("创建"))) {
            return false;
        }
        if (!QDir().mkpath(path)) {
            MessageBoxWindow::information(this, QStringLiteral("创建失败"),
                                          QStringLiteral("没能创建这个文件夹：\n%1\n\n"
                                                         "请检查路径与权限后重试。")
                                              .arg(path));
            return false;
        }
    }
    // 真写一个临时文件来确认可写：Windows 上 isWritable() 只看只读属性，判断不出 ACL。
    bool writable = false;
    {
        QTemporaryFile probe(info.absoluteFilePath() + QStringLiteral("/jiwei-write-probe-XXXXXX"));
        writable = probe.open();
    }
    if (!writable) {
        MessageBoxWindow::information(this, QStringLiteral("存储路径无效"),
                                      QStringLiteral("这个目录不可写：\n%1").arg(path));
        return false;
    }
    return true;
}

QString SettingsPage::whiteNoiseStatesText() const
{
    // 文本编码归 data/SettingsText（与 AudioService 读的时候同一套口径；
    // 此前"名称,启用,音量"的拼与解在两处各写一份）。
    QVector<WhiteNoiseState> states;
    const auto &definitions = AudioService::instance().whiteNoises();
    const int count = qMin(kNoiseCount, int(definitions.size()));
    states.reserve(count);
    for (int i = 0; i < count; ++i) {
        WhiteNoiseState state;
        state.name = definitions.at(i).name;
        state.enabled = m_noiseEnabled.at(i);
        state.volume = m_noiseVolumes.at(i);
        states.append(state);
    }
    return whiteNoiseStatesToText(states);
}

void SettingsPage::collectWhiteNoiseStates()
{
    if (m_noiseEnabled.isEmpty()) {
        return;
    }
    m_form.setText(SettingsField::WhiteNoiseStates, whiteNoiseStatesText());
}

void SettingsPage::scheduleNotificationSave()
{
    // 拖动中的一格：只改表单里的值（不碰磁盘），然后重启那一个单次定时器。
    // 写盘次数因此与"动了几格"无关，只与"停了几次手"有关。
    m_notificationSaveTimer->start();
}

void SettingsPage::scheduleWhiteNoiseSave()
{
    m_whiteNoiseSaveTimer->start();
}

void SettingsPage::saveNotification()
{
    // **一次写全**：开关 + 音量 + 计时槽预设名里真正改过的那几项。FFI 那个写入口
    // 仍收成一个（ADR-0019）：拆成两次写的话，两次之间的失败会留下"半个保存"。
    //
    // 它**写不到** `SoundSources`（那个参数已经删了，ADR-0021）：用户手写的状态槽提示音
    // 因此不可能被界面的一次保存抹掉。
    m_notificationSaveTimer->stop();
    m_form.setBool(SettingsField::NotificationEnabled, m_notificationToggle->isChecked());
    m_form.setInt(SettingsField::NotificationVolume, m_notificationVolume->value());
    m_form.setText(SettingsField::NotificationPreset,
                   normalizedSoundPresetName(m_form.values().notificationPreset));
    commitGroup(SettingsGroup::Sounds, writeSounds, true);
}

void SettingsPage::saveWhiteNoiseStates()
{
    m_whiteNoiseSaveTimer->stop();
    m_form.setBool(SettingsField::WhiteNoiseEnabled, m_whiteNoiseToggle->isChecked());
    collectWhiteNoiseStates();
    commitGroup(SettingsGroup::WhiteNoise, writeWhiteNoise, true);
}

void SettingsPage::saveWidgetOptions()
{
    m_form.setBool(SettingsField::WidgetEnabled, m_widgetEnabledToggle->isChecked());
    m_form.setBool(SettingsField::WidgetAutoShow, m_widgetAutoShowToggle->isChecked());
    m_form.setBool(SettingsField::WidgetTopmost, m_widgetTopmostToggle->isChecked());
    commitGroup(SettingsGroup::Widget, writeWidget, true);
}

void SettingsPage::saveCloseBehavior(CloseBehavior behavior)
{
    m_form.setCloseBehavior(behavior);
    const auto result = commitGroup(SettingsGroup::CloseBehavior, writeCloseBehavior, true);
    if (result == SettingsForm::CommitResult::Saved) {
        m_closeTrayButton->setChecked(behavior == CloseBehavior::Tray);
        m_closeExitButton->setChecked(behavior == CloseBehavior::Exit);
    }
}

void SettingsPage::saveAutostart(bool enabled)
{
    m_lastAutostartError.clear();
    m_form.setBool(SettingsField::AutostartEnabled, enabled);
    const auto result = commitGroup(
        SettingsGroup::Autostart,
        [this](const SettingsFormValues &values, quint32) {
            lifecycle::Autostart autostart;
            QString error;
            if (values.autostartEnabled) {
                if (!autostart.writeCurrentExe(&error)) {
                    m_lastAutostartError = error;
                    return false;
                }
                if (!Settings::instance().setAutostartEnabled(true)) {
                    // 注册表写成功但设置落盘失败：把注册表退回原状，避免界面/系统两套状态。
                    QString ignored;
                    autostart.remove(&ignored);
                    m_lastAutostartError = QStringLiteral("设置没能保存");
                    return false;
                }
            } else {
                if (!autostart.remove(&error)) {
                    m_lastAutostartError = error;
                    return false;
                }
                if (!Settings::instance().setAutostartEnabled(false)) {
                    QString ignored;
                    autostart.writeCurrentExe(&ignored);
                    m_lastAutostartError = QStringLiteral("设置没能保存");
                    return false;
                }
            }
            return true;
        },
        true, false);
    if (result == SettingsForm::CommitResult::Failed) {
        // 开关已在 commitGroup 里回退到已保存值；这里补一行原因（ADR-0145）。
        setAutostartWarning(QStringLiteral("无法写入开机自启：%1").arg(m_lastAutostartError),
                            QString(), nullptr);
    } else if (result == SettingsForm::CommitResult::Saved) {
        refreshAutostartState();
    }
}

void SettingsPage::saveAutoCheck(bool enabled)
{
    if (m_updates == nullptr) {
        return;
    }
    m_form.setBool(SettingsField::AutoCheckUpdates, enabled);
    commitGroup(
        SettingsGroup::About,
        [this](const SettingsFormValues &values, quint32) {
            return m_updates->setAutoCheck(values.autoCheckUpdates);
        },
        true);
}

void SettingsPage::flushPendingSaves()
{
    // 切页/退出：滑杆的 250ms 定时器可能还没到点。按同一套 writer 落盘一次，
    // 但不弹失败框、不发 settingsSaved（析构路径）。
    if (m_notificationSaveTimer != nullptr && m_notificationSaveTimer->isActive()) {
        m_notificationSaveTimer->stop();
        m_form.setBool(SettingsField::NotificationEnabled, m_notificationToggle->isChecked());
        m_form.setInt(SettingsField::NotificationVolume, m_notificationVolume->value());
        m_form.setText(SettingsField::NotificationPreset,
                       normalizedSoundPresetName(m_form.values().notificationPreset));
        m_form.commit(SettingsGroup::Sounds, writeSounds);
    }
    if (m_whiteNoiseSaveTimer != nullptr && m_whiteNoiseSaveTimer->isActive()) {
        m_whiteNoiseSaveTimer->stop();
        m_form.setBool(SettingsField::WhiteNoiseEnabled, m_whiteNoiseToggle->isChecked());
        collectWhiteNoiseStates();
        m_form.commit(SettingsGroup::WhiteNoise, writeWhiteNoise);
    }
}

void SettingsPage::setAutostartWarning(const QString &text, const QString &actionText,
                                       const std::function<void()> &action)
{
    if (m_autostartWarningRow != nullptr) {
        m_autostartWarningRow->deleteLater();
        m_autostartWarningRow = nullptr;
    }
    if (text.isEmpty() || m_autostartWarningHost == nullptr) {
        return;
    }
    auto *row = new QWidget;
    Theme::setTransparentBackground(row);
    row->setObjectName(QStringLiteral("autostartWarning"));
    auto *rowL = new QHBoxLayout(row);
    rowL->setContentsMargins(0, 2, 0, 0);
    rowL->setSpacing(10);
    auto *label = textLabel(text, 12, Theme::color(ThemeColor::StatusOrange));
    label->setWordWrap(true);
    rowL->addWidget(label, 1);
    if (!actionText.isEmpty() && action) {
        auto *button = new QPushButton(actionText);
        button->setObjectName(QStringLiteral("autostartWarningAction"));
        button->setCursor(Qt::PointingHandCursor);
        button->setStyleSheet(secondaryButtonStyleSheet());
        connect(button, &QPushButton::clicked, this, action);
        rowL->addWidget(button, 0, Qt::AlignVCenter);
    }
    m_autostartWarningHost->addWidget(row);
    m_autostartWarningRow = row;
}

void SettingsPage::refreshAutostartState()
{
    if (m_autostartWarningHost == nullptr) {
        return;
    }
    lifecycle::Autostart autostart;
    const lifecycle::AutostartEntry entry = autostart.read();
    const bool intent = Settings::instance().current().autostartEnabled;
    const lifecycle::AutostartStatus status = lifecycle::reconcileAutostart(
        intent, entry.present,
        lifecycle::autostartCommandMatches(entry.commandLine,
                                            lifecycle::Autostart::currentExePath()),
        lifecycle::decodeStartupApproved(entry.startupApproved))
                                                  .status;
    const auto rewrite = [this]() {
        lifecycle::Autostart store;
        QString error;
        if (!store.writeCurrentExe(&error)) {
            setAutostartWarning(
                QStringLiteral("无法写入开机自启（错误码 %1）").arg(error), QString(), nullptr);
            return;
        }
        if (!Settings::instance().setAutostartEnabled(true)) {
            // 注册表写进去了，但设置没落盘：退回去，别让系统与界面各说一套。
            QString ignored;
            store.remove(&ignored);
            setAutostartWarning(QStringLiteral("开机自启已写入，但设置没能保存"), QString(),
                                nullptr);
            return;
        }
        // 这条修复路径此前丢弃了 setAutostartEnabled 的返回值：注册表修好、设置没写进去
        // 也算成功。现在设置确认落盘后再让表单跟上。
        m_form.applyRevision(formSnapshot());
        {
            const QSignalBlocker block(m_autostartToggle);
            m_autostartToggle->setChecked(true);
        }
        refreshAutostartState();
        emit settingsSaved();
    };
    switch (status) {
    case lifecycle::AutostartStatus::On:
    case lifecycle::AutostartStatus::Off:
        setAutostartWarning(QString(), QString(), nullptr);
        break;
    case lifecycle::AutostartStatus::Missing:
        setAutostartWarning(QStringLiteral("开机自启未生效，可能被系统或安全软件移除"),
                            QStringLiteral("重新启用"), rewrite);
        break;
    case lifecycle::AutostartStatus::Stale:
        setAutostartWarning(QStringLiteral("自启仍指向旧位置"), QStringLiteral("重新启用"),
                            rewrite);
        break;
    case lifecycle::AutostartStatus::Disabled:
        setAutostartWarning(QStringLiteral("已被 Windows 禁用"), QStringLiteral("打开系统设置"),
                            []() {
            QDesktopServices::openUrl(QUrl(lifecycle::startupAppsSettingsUri()));
        });
        break;
    }
}

void SettingsPage::renderAbout()
{
    if (m_aboutStateLabel == nullptr) {
        return;
    }
    update::UpdateStatus status;
    if (m_forcedAboutState.has_value()) {
        status.state = *m_forcedAboutState;
        status.version = QStringLiteral("9.9.9");
        status.publishedAt = QStringLiteral("2026-11-03T10:00:00Z");
        status.notes = QStringLiteral(
            "本次更新：设置页重排为计时 / 声音 / 通用 / 关于；新增关闭窗口两档、开机自启、"
            "单实例与软件更新检查。\n\n更新只检查，不下载、不替换；请前往发布页面自行下载。");
        status.hasResult = status.state != update::UpdateState::Idle;
        if (status.state == update::UpdateState::Failed) {
            status.error = QStringLiteral("网络超时");
        }
    } else if (m_updates != nullptr) {
        status = m_updates->status();
    }

    // 自动检查开关：外部改写 / 服务状态变化时同步（不触发保存）。
    if (m_updates != nullptr && m_aboutAutoToggle != nullptr) {
        m_aboutSuppressAutoToggle = true;
        m_aboutAutoToggle->setChecked(m_updates->autoCheck());
        m_aboutSuppressAutoToggle = false;
    }

    m_aboutCheckButton->setEnabled(true);
    m_aboutCheckButton->setText(QStringLiteral("检查更新"));
    m_aboutCheckButton->setStyleSheet(secondaryButtonStyleSheet());
    m_aboutCheckButton->show();
    m_aboutDownloadButton->hide();
    m_aboutSkipButton->hide();
    m_aboutNotesSummary->hide();
    m_aboutNotesFull->hide();
    m_aboutNotesToggle->hide();
    m_aboutErrorLabel->hide();
    m_aboutStateDetail->hide();

    QString title;
    QString detail;
    switch (status.state) {
    case update::UpdateState::Idle:
        title = QStringLiteral("尚未检查更新");
        detail = QStringLiteral("点击「检查更新」查看是否有新版本");
        break;
    case update::UpdateState::Checking:
        title = QStringLiteral("正在检查…");
        m_aboutCheckButton->setEnabled(false);
        m_aboutCheckButton->setText(QStringLiteral("正在检查…"));
        break;
    case update::UpdateState::UpToDate:
        title = QStringLiteral("已是最新版本");
        detail = QStringLiteral("最新版本 %1").arg(QCoreApplication::applicationVersion());
        m_aboutCheckButton->setText(QStringLiteral("再次检查"));
        m_aboutCheckButton->setStyleSheet(secondaryButtonStyleSheet());
        break;
    case update::UpdateState::UpdateAvailable:
        title = QStringLiteral("发现新版本 %1").arg(status.version);
        if (!status.publishedAt.isEmpty()) {
            detail = QStringLiteral("发布于 %1").arg(status.publishedAt);
        }
        m_aboutDownloadButton->show();
        m_aboutSkipButton->setText(QStringLiteral("跳过此版本"));
        m_aboutSkipButton->show();
        m_aboutCheckButton->hide();
        break;
    case update::UpdateState::Skipped:
        title = QStringLiteral("已跳过 %1").arg(status.version);
        detail = QStringLiteral("出现更高版本时会重新提示");
        m_aboutSkipButton->setText(QStringLiteral("不再跳过"));
        m_aboutSkipButton->show();
        m_aboutCheckButton->setText(QStringLiteral("检查更新"));
        m_aboutCheckButton->setStyleSheet(secondaryButtonStyleSheet());
        break;
    case update::UpdateState::Revoked:
        title = QStringLiteral("最新发布已撤回");
        detail = QStringLiteral("%1 不再建议使用").arg(status.version);
        m_aboutCheckButton->setText(QStringLiteral("检查更新"));
        m_aboutCheckButton->setStyleSheet(secondaryButtonStyleSheet());
        break;
    case update::UpdateState::NoRelease:
        // 404 只说明发布页还没有版本，对用户而言就是"没有更新"：与已最新同一套文案。
        title = QStringLiteral("已是最新版本");
        detail = QStringLiteral("最新版本 %1").arg(QCoreApplication::applicationVersion());
        m_aboutCheckButton->setText(QStringLiteral("再次检查"));
        m_aboutCheckButton->setStyleSheet(secondaryButtonStyleSheet());
        break;
    case update::UpdateState::Failed:
        title = QStringLiteral("检查失败");
        detail = status.error;
        m_aboutCheckButton->setText(QStringLiteral("重试"));
        break;
    }
    if (!status.failureNote.isEmpty()) {
        detail = detail.isEmpty() ? status.failureNote
                                  : QStringLiteral("%1 · %2").arg(detail, status.failureNote);
    }
    m_aboutStateLabel->setText(title);
    m_aboutStateDetail->setText(detail);
    m_aboutStateDetail->setVisible(!detail.isEmpty());

    // 发布说明：摘要（首段 / 前 200 字，取较短者）+ 展开全文。
    const QString notes = status.notes.trimmed();
    if (!notes.isEmpty()
        && (status.state == update::UpdateState::UpdateAvailable
            || status.state == update::UpdateState::Skipped)) {
        const int paragraphEnd = notes.indexOf(QStringLiteral("\n\n"));
        QString summary = paragraphEnd > 0 ? notes.left(paragraphEnd) : notes;
        if (summary.size() > 200) {
            summary = summary.left(200) + QStringLiteral("…");
        }
        m_aboutNotesSummary->setText(summary);
        m_aboutNotesSummary->show();
        const bool canExpand = notes.size() > summary.size();
        m_aboutNotesToggle->setVisible(canExpand);
        if (canExpand) {
            m_aboutNotesToggle->setText(m_aboutNotesExpanded ? QStringLiteral("收起")
                                                             : QStringLiteral("展开全文"));
            if (m_aboutNotesExpanded) {
                // 不加载远程图片：把 Markdown 图片语法去掉再渲染。
                QString markdown = notes;
                static const QRegularExpression imagePattern(
                    QStringLiteral("!\\[[^\\]]*\\]\\([^)]*\\)"));
                markdown.remove(imagePattern);
                m_aboutNotesFull->setMarkdown(markdown);
                m_aboutNotesFull->show();
                m_aboutNotesSummary->hide();
            }
        }
    }
    m_aboutNotesExpanded = m_aboutNotesExpanded && m_aboutNotesFull->isVisible();

    // 用户已经在「关于」页时结果才回来：视为已看过，红点不要留到切走之后。
    if (!m_forcedAboutState.has_value() && m_currentTab == 3 && m_updates != nullptr
        && status.state == update::UpdateState::UpdateAvailable && m_updates->hasRedDot()) {
        m_updates->markAboutSeen();
    }
    m_aboutDirty = false;
}

void SettingsPage::openReleasePage()
{
    if (m_updates == nullptr) {
        return;
    }
    if (!m_updates->openReleasePage()) {
        m_aboutErrorLabel->setText(
            QStringLiteral("无法打开浏览器，请手动访问 %1").arg(m_updates->releasePageUrl()));
        m_aboutErrorLabel->show();
    }
}

void SettingsPage::refreshUpdateIndicators()
{
    if (m_aboutNavDot == nullptr) {
        return;
    }
    const bool show = m_updates != nullptr && m_updates->hasRedDot() && m_currentTab != 3;
    m_aboutNavDot->setVisible(show);
}

QStringList SettingsPage::debugNavReport()
{
    // 探针要四个分类的几何与「通用」卡片顺序：把还没建的全建出来（用户路径仍是按需建）。
    ensureAllTabs();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QStringList lines;
    lines << QStringLiteral("tabCount=4");
    for (int i = 0; i < 4; ++i) {
        const QPushButton *button = m_navButtons[i];
        if (button == nullptr) {
            lines << QStringLiteral("tab%1=null").arg(i);
            continue;
        }
        const QRect geometry = button->geometry();
        lines << QStringLiteral("tab%1.text=%2").arg(i).arg(button->text());
        lines << QStringLiteral("tab%1.geometry=%2,%3,%4,%5")
                     .arg(i)
                     .arg(geometry.x())
                     .arg(geometry.y())
                     .arg(geometry.width())
                     .arg(geometry.height());
    }
    if (m_navButtons[0] != nullptr) {
        lines << QStringLiteral("navWidth=%1").arg(m_navButtons[0]->parentWidget()->width());
    }
    lines << QStringLiteral("currentTab=%1").arg(m_currentTab);
    lines << QStringLiteral("aboutDotVisible=%1")
                 .arg(m_aboutNavDot != nullptr && m_aboutNavDot->isVisible() ? 1 : 0);
    lines << QStringLiteral("autostartWarningExists=%1").arg(m_autostartWarningRow != nullptr ? 1 : 0);
    lines << QStringLiteral("closeBehavior=%1")
                 .arg(closeBehaviorToString(Settings::instance().current().closeBehavior));
    lines << QStringLiteral("autostartSwitch=%1")
                 .arg(m_autostartToggle != nullptr && m_autostartToggle->isChecked() ? 1 : 0);
    lines << QStringLiteral("generalCardOrder=%1").arg(m_generalCardOrder.join(QLatin1Char('|')));
    return lines;
}

void SettingsPage::debugAboutState(const QString &state)
{
    if (state.isEmpty() || state == QStringLiteral("clear")) {
        m_forcedAboutState.reset();
    } else {
        const auto parse = [](const QString &name) -> std::optional<update::UpdateState> {
            if (name == QStringLiteral("idle")) {
                return update::UpdateState::Idle;
            }
            if (name == QStringLiteral("checking")) {
                return update::UpdateState::Checking;
            }
            if (name == QStringLiteral("latest")) {
                return update::UpdateState::UpToDate;
            }
            if (name == QStringLiteral("available")) {
                return update::UpdateState::UpdateAvailable;
            }
            if (name == QStringLiteral("skipped")) {
                return update::UpdateState::Skipped;
            }
            if (name == QStringLiteral("revoked")) {
                return update::UpdateState::Revoked;
            }
            if (name == QStringLiteral("norelease")) {
                return update::UpdateState::NoRelease;
            }
            if (name == QStringLiteral("failed")) {
                return update::UpdateState::Failed;
            }
            return std::nullopt;
        };
        m_forcedAboutState = parse(state);
    }
    if (m_navButtons[3] != nullptr) {
        m_navButtons[3]->click();
    }
    renderAbout();
}

void SettingsPage::debugDictationCard(const QString &reportPath, const QString &imagePath)
{
    // 走真实的导航按钮（与用户点「其它」同一条路），再让刚显出来的子页完成一次布局。
    if (m_navButtons[2] != nullptr) {
        m_navButtons[2]->click();
    }
    refreshDictationModel();
    // 刚显出来的子页要经过一轮布局才有最终高度；否则离屏 grab 只截到标题 + 导航。
    QEventLoop layoutLoop;
    QTimer::singleShot(300, &layoutLoop, &QEventLoop::quit);
    layoutLoop.exec();
    if (!imagePath.isEmpty()) {
        grabFull().save(imagePath);
    }

    QStringList lines;
    const dictation::ModelSpec &activeSpec = dictation::Service::spec();
    lines << QStringLiteral("modelState=%1")
                 .arg(dictation::modelStateName(dictation::Service::modelState()));
    lines << QStringLiteral("models=%1").arg(m_dictationRows.size());
    for (int i = 0; i < m_dictationRows.size(); ++i) {
        const DictationModelRow &row = m_dictationRows.at(i);
        const dictation::ModelSpec *spec = dictation::modelById(row.modelId);
        if (spec == nullptr) {
            continue;
        }
        lines << QStringLiteral("model%1=%2 state=%3 status=%4 action=%5"
                                " actionEnabled=%6 actionVisible=%7")
                     .arg(i)
                     .arg(row.modelId)
                     .arg(dictation::modelStateName(dictation::Service::modelState(*spec)))
                     .arg(row.status->text())
                     .arg(row.action->text())
                     .arg(row.action->isEnabled() ? 1 : 0)
                     .arg(row.action->isVisible() ? 1 : 0);
        if (row.modelId != activeSpec.id) {
            continue;
        }
        // 兼容旧报告字段：status/path/action 仍指当前默认模型那一行。
        lines << QStringLiteral("status=%1").arg(row.status->text());
        // 界面现在只展示 models 根目录；具体模型目录另给一行 modelPath。
        lines << QStringLiteral("path=%1")
                     .arg(m_dictationRootPathLabel->text());
        lines << QStringLiteral("modelPath=%1")
                     .arg(dictation::Service::modelPathsForApp().dir);
        lines << QStringLiteral("action=%1 actionEnabled=%2 actionVisible=%3")
                     .arg(row.action->text())
                     .arg(row.action->isEnabled() ? 1 : 0)
                     .arg(row.action->isVisible() ? 1 : 0);
        lines << QStringLiteral("cancelVisible=%1")
                     .arg(row.action->isVisible()
                                  && row.action->text() == QStringLiteral("取消")
                              ? 1
                              : 0);
    }
    lines << QStringLiteral("progressVisible=%1")
                 .arg(m_dictationProgressRow->isVisible() ? 1 : 0);
    lines << QStringLiteral("progress=%1").arg(m_dictationProgress->value());
    lines << QStringLiteral("stage=%1").arg(m_dictationStageLabel->text());
    lines << QStringLiteral("mirror=%1").arg(m_dictationMirrorEdit->text());
    lines << QStringLiteral("mirrorPlaceholder=%1").arg(m_dictationMirrorEdit->placeholderText());
    lines << QStringLiteral("message=%1")
                 .arg(m_dictationMessageLabel->isVisible() ? m_dictationMessageLabel->text()
                                                           : QString());
    // 版式事实（截图脚本核对用）：设置页自身与内容区的大小，以及当前分类。
    lines << QStringLiteral("page=%1x%2 visible=%3 tab=%4")
                 .arg(width())
                 .arg(height())
                 .arg(isVisible() ? 1 : 0)
                 .arg(m_currentTab);
    lines << QStringLiteral("content=%1x%2 attached=%3")
                 .arg(m_content != nullptr ? m_content->width() : 0)
                 .arg(m_content != nullptr ? m_content->height() : 0)
                 .arg(m_contentAttached ? 1 : 0);

    QFile out(reportPath);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.write("\n");
    }
}

void SettingsPage::reportSaveResult(bool ok)
{
    if (ok) {
        return;
    }
    // 此前这些自动保存的返回值全被丢弃：界面上显示了新值、实际没落盘，用户不会知道。
    // 现在统一报一次失败（错误详情来自核心，经 core/CoreError.h 取；正文读共用那一份写法）。
    const QString reason = coreerror::last();
    MessageBoxWindow::information(this, QStringLiteral("设置没能保存"),
                                  saveFailureText(QStringLiteral("设置没能保存"), reason));
}

} // namespace jiwei
