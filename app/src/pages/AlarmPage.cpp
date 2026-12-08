#include "AlarmPage.h"

#include "appcontext.h"
#include "controls/ConfirmDialog.h"
#include "controls/HoverEffects.h"
#include "controls/LayoutSettle.h"
#include "controls/MiniSwitch.h"
#include "controls/SaveFailureText.h"
#include "controls/ScrollSurface.h"
#include "data/AlarmRepository.h"
#include "pages/AlarmDialogs.h"
#include "pages/AlarmLabel.h"
#include "pages/AlarmRingCard.h"
#include "theme/Theme.h"

#include <QAbstractButton>
#include <QEnterEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>
#include <optional>
#include <utility>

namespace jiwei
{
namespace
{

/// 从布局摘下后延迟删除：重建页签常常就发生在某个页签的 `clicked` 槽里，
/// 当场 delete 会把正在发信号的那个按钮一起销毁。
///
/// 顺序固定为 hide → 脱离父级 → deleteLater（与时间线行池同一条口径）：
/// 已隐藏的游离控件不会作为顶层小窗闪出来，也不会被 `findChild` 当成现役控件。
void retireWidgetLater(QWidget *widget)
{
    if (widget == nullptr) {
        return;
    }
    widget->hide();
    widget->setParent(nullptr);
    widget->deleteLater();
}

void clearLayoutLater(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            retireWidgetLater(widget);
        }
        delete item;
    }
}

/// 语义 tone → 主题色。module 只说 Normal / Muted / Error，映射留在控件这一侧，
/// 换主题仍走既有的 QSS retint（ADR-0137）。
QColor toneColor(AlarmTone tone)
{
    switch (tone) {
    case AlarmTone::Error:
        return Theme::color(ThemeColor::StatusRed);
    case AlarmTone::Muted:
        return Theme::color(ThemeColor::MutedText);
    case AlarmTone::Normal:
        break;
    }
    return Theme::color(ThemeColor::TextPrimary);
}

/// 行尾悬停动作：只在鼠标进入行时露出，图标而不是「编辑 / 删除」两个字。
class RowActionButton : public QAbstractButton
{
public:
    enum Kind { Edit, Delete };

    RowActionButton(Kind kind, QWidget *parent = nullptr) : QAbstractButton(parent), m_kind(kind)
    {
        setFixedSize(24, 24);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setToolTip(kind == Edit ? QStringLiteral("编辑") : QStringLiteral("删除"));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (underMouse()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(Theme::color(ThemeColor::HoverColor));
            painter.drawRoundedRect(rect(), 6, 6);
        }
        const bool danger = m_kind == Delete && underMouse();
        painter.setPen(QPen(danger ? Theme::color(ThemeColor::StatusRed)
                                   : Theme::color(ThemeColor::MutedText),
                            1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.translate((width() - 16) / 2.0, (height() - 16) / 2.0);
        painter.scale(16.0 / 24.0, 16.0 / 24.0);
        if (m_kind == Edit) {
            QPainterPath pencil;
            pencil.moveTo(4, 16);
            pencil.lineTo(4, 20);
            pencil.lineTo(8, 20);
            pencil.lineTo(19, 9);
            pencil.lineTo(15, 5);
            pencil.closeSubpath();
            painter.drawPath(pencil);
            painter.drawLine(QPointF(13, 7), QPointF(17, 11));
        } else {
            painter.drawLine(QPointF(4, 6), QPointF(20, 6));
            painter.drawLine(QPointF(9, 4), QPointF(15, 4));
            painter.drawRoundedRect(QRectF(6, 6, 12, 14), 1.5, 1.5);
            painter.drawLine(QPointF(10, 10), QPointF(10, 17));
            painter.drawLine(QPointF(14, 10), QPointF(14, 17));
        }
    }

    void enterEvent(QEnterEvent *event) override
    {
        update();
        QAbstractButton::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        update();
        QAbstractButton::leaveEvent(event);
    }

private:
    Kind m_kind;
};

/// 整行可点（编辑），悬停时才露出「编辑 / 删除」。动作按钮自己消费点击，不会穿透。
///
/// 行控件按闹钟 id 复用：保存 / 切页 / 开关都只更新这一行，不再销毁重建整张列表
/// （重建会让列表闪一下，也会把悬停态和滚动位置一起丢掉）。
class AlarmRowWidget : public QWidget
{
public:
    explicit AlarmRowWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("alarmRow"));
        setAttribute(Qt::WA_StyledBackground, true);
        setAttribute(Qt::WA_Hover, true);
        setFixedHeight(62);
        setCursor(Qt::PointingHandCursor);
        setStyleSheet(
            QStringLiteral("QWidget#alarmRow { background: transparent; }"
                           "QWidget#alarmRow:hover { background: %1; }")
                .arg(Theme::color(ThemeColor::HoverColor).name()));

        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(16, 0, 14, 0);
        layout->setSpacing(10);

        auto *main = new QWidget(this);
        main->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        auto *v = new QVBoxLayout(main);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(3);
        m_time = new QLabel(QStringLiteral("--:--"), main);
        m_time->setObjectName(QStringLiteral("alarmRowTime"));
        m_time->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        QFont timeFont = m_time->font();
        timeFont.setPixelSize(27);
        timeFont.setWeight(QFont::DemiBold);
        m_time->setFont(timeFont);
        m_time->setStyleSheet(
            QStringLiteral("color: %1; background: transparent;")
                .arg(Theme::color(ThemeColor::TextPrimary).name()));
        m_label = makeAlarmLabel(QString(), 11, Theme::color(ThemeColor::MutedText), main);
        m_label->setObjectName(QStringLiteral("alarmRowLabel"));
        m_sub = makeAlarmLabel(QString(), 10, Theme::color(ThemeColor::StatusRed), main);
        m_sub->setObjectName(QStringLiteral("alarmRowSub"));
        m_sub->hide();
        auto *labelRow = new QHBoxLayout;
        labelRow->setContentsMargins(0, 0, 0, 0);
        labelRow->setSpacing(6);
        labelRow->addWidget(m_label);
        labelRow->addWidget(m_sub);
        labelRow->addStretch(1);
        v->addStretch(1);
        v->addWidget(m_time);
        v->addLayout(labelRow);
        v->addStretch(1);
        layout->addWidget(main, 1);

        auto *actions = new QWidget(this);
        actions->setFixedWidth(52);
        actions->setStyleSheet(QStringLiteral("background: transparent;"));
        auto *actionLayout = new QHBoxLayout(actions);
        actionLayout->setContentsMargins(0, 0, 0, 0);
        actionLayout->setSpacing(4);
        m_edit = new RowActionButton(RowActionButton::Edit, actions);
        m_edit->setObjectName(QStringLiteral("alarmRowEdit"));
        m_remove = new RowActionButton(RowActionButton::Delete, actions);
        m_remove->setObjectName(QStringLiteral("alarmRowDelete"));
        m_edit->hide();
        m_remove->hide();
        actionLayout->addWidget(m_edit);
        actionLayout->addWidget(m_remove);
        m_actions = actions;
        layout->addWidget(actions, 0, Qt::AlignVCenter);

        m_toggle = new MiniSwitch(this);
        m_toggle->setObjectName(QStringLiteral("alarmRowEnabled"));
        layout->addWidget(m_toggle, 0, Qt::AlignVCenter);

        connect(m_edit, &QAbstractButton::clicked, this, [this]() {
            if (editRequested) {
                editRequested(m_alarm);
            }
        });
        connect(m_remove, &QAbstractButton::clicked, this, [this]() {
            if (deleteRequested) {
                deleteRequested(m_alarm);
            }
        });
        // 一个开关只接一次：行复用后只换 m_alarm，不重复连接。
        connect(m_toggle, &QAbstractButton::toggled, this, [this](bool checked) {
            if (enabledChanged) {
                enabledChanged(m_alarm, checked);
            }
        });
    }

    void updateAlarm(const Alarm &alarm, const AlarmRowView &view)
    {
        // 大多数行在“新增 / 删除一条”时完全没变：直接跳过，别去重设样式表、
        // 别让每一行都重绘（闹钟多的时候整列表看起来就会闪）。
        // 比较的是派生值本身：漏一个字段，那一行就会停在旧内容上。
        m_alarm = alarm;
        if (m_row == view) {
            return;
        }
        m_row = view;

        m_time->setText(view.timeText);
        m_time->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                  .arg(toneColor(view.timeTone).name()));

        m_label->setText(view.labelText);
        // 标签在 A 版里退成次要信息：时间才是主角；有效行的 subText 是音效，
        // 已移到编辑页，这里只在「时间无效」时露出红字。
        m_label->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                   .arg(Theme::color(ThemeColor::MutedText).name()));

        m_sub->setText(view.subText);
        m_sub->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                 .arg(toneColor(view.subTone).name()));
        m_sub->setVisible(view.subTone == AlarmTone::Error);

        {
            // 用快照值回填，不能反过来触发一次写事务。
            const QSignalBlocker blocker(m_toggle);
            m_toggle->setChecked(view.switchChecked);
        }
        m_toggle->setEnabled(view.switchEnabled);
        m_toggle->setProperty("lookDisabled", !view.switchEnabled);
        m_toggle->setToolTip(view.switchTooltip);
        m_toggle->update();
    }

    std::function<void(const Alarm &)> editRequested;
    std::function<void(const Alarm &)> deleteRequested;
    std::function<void(const Alarm &, bool)> enabledChanged;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QWidget::paintEvent(event);
        QPainter painter(this);
        painter.setPen(QPen(Theme::color(ThemeColor::BorderColor), 1));
        painter.drawLine(16, height() - 1, width() - 16, height() - 1);
    }

    void enterEvent(QEnterEvent *event) override
    {
        QWidget::enterEvent(event);
        m_edit->setVisible(true);
        m_remove->setVisible(true);
    }

    void leaveEvent(QEvent *event) override
    {
        QWidget::leaveEvent(event);
        m_edit->setVisible(false);
        m_remove->setVisible(false);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint())
            && editRequested) {
            editRequested(m_alarm);
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    Alarm m_alarm;
    AlarmRowView m_row;
    QWidget *m_actions = nullptr;
    QLabel *m_time = nullptr;
    QLabel *m_label = nullptr;
    QLabel *m_sub = nullptr;
    MiniSwitch *m_toggle = nullptr;
    RowActionButton *m_edit = nullptr;
    RowActionButton *m_remove = nullptr;
};

} // namespace

AlarmPageWidget::AlarmPageWidget(const AppContext &context, QWidget *parent)
    : QWidget(parent)
    , m_repository(context.alarms)
{
    setObjectName(QStringLiteral("alarmPage"));
    setFocusPolicy(Qt::StrongFocus);

    // 顶部留出 52px：三点式模式控件常驻首页内容右上角，页签行从它下面开始。
    m_root = new QVBoxLayout(this);
    m_root->setContentsMargins(18, 52, 20, 0);
    m_root->setSpacing(0);

    // 内容列固定 680 宽、居中：列表不再横跨整个窗口。窗口最小 800 时，
    // 800 - 60(rail) - 18 - 20 = 702，680 仍放得下。
    auto *column = new QWidget(this);
    column->setObjectName(QStringLiteral("alarmColumn"));
    column->setFixedWidth(680);
    column->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    auto *columnLayout = new QVBoxLayout(column);
    columnLayout->setContentsMargins(0, 0, 0, 0);
    columnLayout->setSpacing(10);
    m_root->addWidget(column, 1, Qt::AlignHCenter);

    // ---- 页头：闹钟 / 当前页 · 条数 ----
    auto *header = new QWidget(column);
    auto *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(6);
    m_pageTitle = makeAlarmLabel(QStringLiteral("闹钟"), 24,
                                 Theme::color(ThemeColor::TextPrimary), header);
    m_pageTitle->setObjectName(QStringLiteral("alarmPageTitle"));
    QFont titleFont = m_pageTitle->font();
    titleFont.setWeight(QFont::DemiBold);
    m_pageTitle->setFont(titleFont);
    m_pageSub = makeAlarmLabel(QString(), 12, Theme::color(ThemeColor::MutedText), header);
    m_pageSub->setObjectName(QStringLiteral("alarmPageSub"));
    headerLayout->addWidget(m_pageTitle);
    headerLayout->addWidget(m_pageSub);
    columnLayout->addWidget(header);

    // ---- 坏文件横幅（不阻塞页面）----
    m_banner = new QFrame(this);
    m_banner->setObjectName(QStringLiteral("alarmBanner"));
    m_banner->setAttribute(Qt::WA_StyledBackground, true);
    m_banner->setStyleSheet(
        QStringLiteral("QFrame#alarmBanner { background: %1; border: 1px solid %2;"
                       " border-radius: 8px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    auto *bannerLayout = new QHBoxLayout(m_banner);
    bannerLayout->setContentsMargins(12, 9, 10, 9);
    bannerLayout->setSpacing(10);
    m_bannerReason = makeAlarmLabel(QString(), 11, Theme::color(ThemeColor::TextSecondary), m_banner);
    m_bannerReason->setObjectName(QStringLiteral("alarmBannerReason"));
    m_bannerReason->setWordWrap(true);
    bannerLayout->addWidget(m_bannerReason, 1);
    auto *dismiss = new QPushButton(QStringLiteral("知道了"), m_banner);
    dismiss->setObjectName(QStringLiteral("alarmBannerDismiss"));
    dismiss->setCursor(Qt::PointingHandCursor);
    dismiss->setFixedHeight(24);
    dismiss->setStyleSheet(
        QStringLiteral("QPushButton { border: 0; background: transparent; color: %1;"
                       " padding: 2px 8px; }")
            .arg(Theme::color(ThemeColor::AccentColor).name()));
    connect(dismiss, &QPushButton::clicked, this, [this]() {
        m_dismissedError = m_snapshot.loadError;
        m_banner->hide();
    });
    bannerLayout->addWidget(dismiss, 0, Qt::AlignTop);
    m_banner->hide();
    columnLayout->addWidget(m_banner);

    // ---- 页签行 ----
    m_tabsRow = new QWidget(this);
    m_tabsRow->setObjectName(QStringLiteral("alarmTabsRow"));
    auto *tabsLayout = new QHBoxLayout(m_tabsRow);
    tabsLayout->setContentsMargins(0, 0, 0, 0);
    tabsLayout->setSpacing(8);

    auto *tabsScroll = new QScrollArea(m_tabsRow);
    tabsScroll->setObjectName(QStringLiteral("alarmTabsScroll"));
    tabsScroll->setWidgetResizable(true);
    tabsScroll->setFrameShape(QFrame::NoFrame);
    tabsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    tabsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tabsScroll->setFixedHeight(35);
    Theme::setTransparentBackground(tabsScroll);
    Theme::setTransparentBackground(tabsScroll->viewport());

    auto *tabsInner = new QWidget;
    // QScrollArea::setWidget() 会给内容控件打开 autoFillBackground；不标透明的话，
    // 运行中切到暗色后这段（页签右侧的空白）会停在浅色主题的窗口底色上，成了一条白带。
    Theme::setTransparentBackground(tabsInner);
    auto *tabsInnerLayout = new QHBoxLayout(tabsInner);
    tabsInnerLayout->setContentsMargins(0, 0, 0, 0);
    tabsInnerLayout->setSpacing(0);

    auto *tabBar = new QFrame;
    tabBar->setObjectName(QStringLiteral("alarmTabBar"));
    tabBar->setAttribute(Qt::WA_StyledBackground, true);
    tabBar->setStyleSheet(
        QStringLiteral("QFrame#alarmTabBar { background: %1; border-radius: 9px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name()));
    m_tabBarLayout = new QHBoxLayout(tabBar);
    m_tabBarLayout->setContentsMargins(3, 3, 3, 3);
    m_tabBarLayout->setSpacing(3);
    tabsInnerLayout->addWidget(tabBar);
    tabsInnerLayout->addStretch(1);
    tabsScroll->setWidget(tabsInner);
    tabsLayout->addWidget(tabsScroll, 1);

    const QString pageSwitchTip = QStringLiteral("只响选中页；其他页的闹钟不响、不补响");
    auto *enabledLabel = makeAlarmLabel(QStringLiteral("此页启用"), 12,
                                   Theme::color(ThemeColor::MutedText), m_tabsRow);
    enabledLabel->setObjectName(QStringLiteral("alarmPageEnabledLabel"));
    enabledLabel->setToolTip(pageSwitchTip);

    auto *pageSwitch = new MiniSwitch(m_tabsRow);
    pageSwitch->setObjectName(QStringLiteral("alarmPageEnabledSwitch"));
    pageSwitch->setToolTip(pageSwitchTip);
    connect(pageSwitch, &QAbstractButton::toggled, this,
            [this](bool checked) { setPageEnabledFromUi(checked); });
    m_pageEnabledSwitch = pageSwitch;

    m_more = new QToolButton(m_tabsRow);
    m_more->setObjectName(QStringLiteral("alarmPageMore"));
    m_more->setText(QStringLiteral("⋯"));
    m_more->setFixedSize(28, 28);
    m_more->setCursor(Qt::PointingHandCursor);
    m_more->setToolTip(QStringLiteral("页设置"));
    QFont moreFont = m_more->font();
    moreFont.setPixelSize(18);
    moreFont.setWeight(QFont::DemiBold);
    m_more->setFont(moreFont);
    m_more->setStyleSheet(
        QStringLiteral("QToolButton { border: 0; background: %1; color: %2;"
                       " border-radius: 7px; }"
                       "QToolButton:hover { background: %3; color: %4; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::HoverColor).name(),
                 Theme::color(ThemeColor::TextPrimary).name()));
    connect(m_more, &QToolButton::clicked, this, &AlarmPageWidget::openPageSettings);
    // 页设置放「此页启用」标签左边：⋯ | 此页启用 [开关]
    tabsLayout->addWidget(m_more);
    tabsLayout->addWidget(enabledLabel);
    tabsLayout->addWidget(pageSwitch);

    columnLayout->addWidget(m_tabsRow);

    // ---- 页总开关关闭时的说明 ----
    m_offHint = new QFrame(this);
    m_offHint->setObjectName(QStringLiteral("alarmOffHint"));
    m_offHint->setAttribute(Qt::WA_StyledBackground, true);
    m_offHint->setStyleSheet(
        QStringLiteral("QFrame#alarmOffHint { background: %1; border-radius: 8px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name()));
    auto *offLayout = new QHBoxLayout(m_offHint);
    offLayout->setContentsMargins(12, 8, 12, 8);
    offLayout->setSpacing(10);
    m_offHintLabel = makeAlarmLabel(QString(), 11, Theme::color(ThemeColor::MutedText), m_offHint);
    m_offHintLabel->setObjectName(QStringLiteral("alarmOffHintLabel"));
    offLayout->addWidget(m_offHintLabel, 1);
    auto *reopen = new QPushButton(QStringLiteral("重新打开"), m_offHint);
    reopen->setObjectName(QStringLiteral("alarmOffHintReopen"));
    reopen->setCursor(Qt::PointingHandCursor);
    reopen->setStyleSheet(
        QStringLiteral("QPushButton { border: 0; background: transparent; color: %1;"
                       " padding: 2px 6px; }")
            .arg(Theme::color(ThemeColor::AccentColor).name()));
    connect(reopen, &QPushButton::clicked, this, [this]() { setPageEnabledFromUi(true); });
    offLayout->addWidget(reopen);
    m_offHint->hide();
    columnLayout->addWidget(m_offHint);

    // ---- 响铃卡（页签下方；只在闹钟模式页可见）----
    m_ringCard = new AlarmRingCard(this);
    connect(m_ringCard, &AlarmRingCard::closeRequested, this,
            &AlarmPageWidget::ringingCloseRequested);
    columnLayout->addWidget(m_ringCard);

    // ---- 列表 / 空页 ----
    m_contentScroll = new QScrollArea(this);
    m_contentScroll->setObjectName(QStringLiteral("alarmContentScroll"));
    m_contentScroll->setWidgetResizable(true);
    m_contentScroll->setFrameShape(QFrame::NoFrame);
    m_contentScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // 细滚动条 + 常驻槽位：滚动条出现/消失不再改变内容宽度（那一下也会像闪一下），
    // 观感与目标页 / 统计页 / 设置页一致。
    m_contentScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_contentScroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, m_contentScroll));
    Theme::setTransparentBackground(m_contentScroll);
    Theme::setTransparentBackground(m_contentScroll->viewport());

    m_content = new ScrollSurface;
    m_content->setObjectName(QStringLiteral("alarmContent"));
    m_contentLayout = new QVBoxLayout(m_content);
    m_contentLayout->setContentsMargins(0, 0, 0, 12);
    m_contentLayout->setSpacing(0);
    m_contentScroll->setWidget(m_content);
    columnLayout->addWidget(m_contentScroll, 1);

    // 空页卡与列表卡常驻：每次保存只更新行 / 文案，不拆了重建（否则列表会闪）。
    m_emptyCard = buildEmptyCard();
    m_listCard = buildListCard();
    m_contentLayout->addWidget(m_emptyCard);
    m_contentLayout->addWidget(m_listCard);
    m_contentLayout->addStretch(1);

    if (m_repository != nullptr) {
        connect(m_repository, &AlarmRepository::changed, this, [this]() {
            if (m_gate.onDataChanged(isVisible())) {
                render();
            }
        });
    }
}

void AlarmPageWidget::setRinging(const AlarmRing &ring)
{
    if (m_ringCard == nullptr) {
        return;
    }
    const AlarmPageView view = computeAlarmPageView({m_snapshot, m_dismissedError, ring});
    m_ringCard->setRing(ring, view.ring);
    if (ring.isRinging()) {
        // 卡片出现 / 更新后让布局立刻落地（页面不可见时 Qt 会推迟）。
        m_root->activate();
    }
}

void AlarmPageWidget::setClock(Clock clock)
{
    if (m_ringCard != nullptr) {
        m_ringCard->setClock(std::move(clock));
    }
}

QString AlarmPageWidget::selectedPageId() const
{
    return m_repository != nullptr ? m_repository->selectedPageId() : QString();
}

void AlarmPageWidget::reload()
{
    m_gate.markDirty();
    if (isVisible()) {
        render();
    }
}

void AlarmPageWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_gate.shouldRefreshOnShow()) {
        // showEvent 里页面还没真正可见：这一趟绝不能冻重绘 / 抽 LayoutRequest，
        // 否则布局激活被跳过、请求又不再补发，滚动内容会停在旧尺寸。
        m_inShowEvent = true;
        render();
        m_inShowEvent = false;
    }
    // 10 秒内切走再回来：卡片按当前 deadline 重新算剩余；超过 10 秒控制器已发 Idle，
    // 这里不会再把它画出来。
    if (m_ringCard != nullptr && m_ringCard->isRinging()) {
        m_ringCard->refresh();
    }
}

const AlarmPage *AlarmPageWidget::currentPage() const
{
    return m_snapshot.page(m_view.content.currentPageId);
}

void AlarmPageWidget::render()
{
    m_snapshot = m_repository != nullptr ? m_repository->snapshot() : AlarmsSnapshot{};
    // 只有选中页生效；页签点击与新增页都先落盘，再按核心的 selected 算显示值。
    // 响铃卡自己持显示状态（ADR-0140），这里不需要把当前 ring 塞进页面 view。
    m_view = computeAlarmPageView({m_snapshot, m_dismissedError, AlarmRing{}});
    m_gate.markClean();
    updateBanner();
    rebuildTabs();
    // 页面已经可见时，增删行会让内容高度变化、布局要跨几轮事件循环才落地；中间那几帧
    // 会被单独画出来（列表看着闪一下）。冻住滚动视口、把 LayoutRequest 当场收干净，
    // 放开时只画最终一帧。**showEvent 里不这么做**（原因见 showEvent 那段）。
    if (!m_inShowEvent && isVisible()) {
        layout_settle::withoutIntermediateFrame(m_content, [this]() { rebuildContent(); });
    } else {
        rebuildContent();
    }
}

void AlarmPageWidget::updateBanner()
{
    if (!m_view.content.bannerVisible) {
        m_banner->hide();
        return;
    }
    m_bannerReason->setText(m_view.content.bannerText);
    m_banner->show();
}

void AlarmPageWidget::updatePageEnabledSwitch()
{
    if (m_pageEnabledSwitch == nullptr) {
        return;
    }
    const QSignalBlocker blocker(m_pageEnabledSwitch);
    m_pageEnabledSwitch->setChecked(m_view.tabs.pageSwitchChecked);
    m_pageEnabledSwitch->setEnabled(m_view.tabs.pageSwitchEnabled);
}

void AlarmPageWidget::rebuildTabs()
{
    // 页签只在页集合 / 页名 / 启用态 / 选中页真的变了时才重建；闹钟的增删改不在其中。
    if (m_view.tabs != m_shownTabs) {
        m_shownTabs = m_view.tabs;
        rebuildTabButtons();
    }
    updatePageEnabledSwitch();
}

void AlarmPageWidget::rebuildTabButtons()
{
    clearLayoutLater(m_tabBarLayout);

    for (const AlarmTabView &tabView : m_view.tabs.items) {
        auto *tab = new QPushButton(tabView.text, m_tabsRow);
        tab->setObjectName(QStringLiteral("alarmPageTab"));
        tab->setCheckable(true);
        tab->setChecked(tabView.checked);
        tab->setCursor(Qt::PointingHandCursor);
        QFont tabFont = chipLabelFont(tab->font());
        tabFont.setPixelSize(13);
        tab->setFont(tabFont);
        tab->setStyleSheet(
            QStringLiteral("QPushButton { border: 0; background: transparent; color: %1;"
                           " padding: 6px 12px; border-radius: 7px; }"
                           "QPushButton:hover { background: %2; color: %3; }"
                           "QPushButton:checked { background: %3; color: %4; }")
                .arg(Theme::color(ThemeColor::MutedText).name(),
                     Theme::color(ThemeColor::HoverColor).name(),
                     Theme::color(ThemeColor::TextPrimary).name(),
                     Theme::color(ThemeColor::Background).name()));
        connect(tab, &QPushButton::clicked, this,
                [this, id = tabView.pageId]() { selectPageInCore(id); });
        m_tabBarLayout->addWidget(tab);
    }

    auto *addPage = new QPushButton(QStringLiteral("+"), m_tabsRow);
    addPage->setObjectName(QStringLiteral("alarmPageAdd"));
    addPage->setFixedSize(28, 28);
    addPage->setCursor(Qt::PointingHandCursor);
    addPage->setEnabled(m_view.tabs.addPageEnabled);
    addPage->setToolTip(m_view.tabs.addPageTooltip);
    QFont addFont = addPage->font();
    addFont.setPixelSize(17);
    addPage->setFont(addFont);
    addPage->setStyleSheet(
        QStringLiteral("QPushButton { border: 0; background: transparent; color: %1;"
                       " border-radius: 7px; }"
                       "QPushButton:hover { background: %2; color: %3; }"
                       "QPushButton:disabled { color: %4; background: transparent; }")
            .arg(Theme::color(ThemeColor::MutedText).name(),
                 Theme::color(ThemeColor::HoverColor).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    connect(addPage, &QPushButton::clicked, this, &AlarmPageWidget::openAddPage);
    m_tabBarLayout->addWidget(addPage);
}

QFrame *AlarmPageWidget::buildEmptyCard()
{
    auto *card = new QFrame(m_content);
    card->setObjectName(QStringLiteral("alarmEmptyCard"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setStyleSheet(
        QStringLiteral("QFrame#alarmEmptyCard { background: %1; border: 1px solid %2;"
                       " border-radius: 14px; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);

    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(20, 46, 20, 50);
    layout->setSpacing(6);

    m_emptyTitle = makeAlarmLabel(QStringLiteral("这一页还没有闹钟"), 15,
                             Theme::color(ThemeColor::TextPrimary), card);
    m_emptyTitle->setObjectName(QStringLiteral("alarmEmptyTitle"));
    m_emptyTitle->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_emptyTitle);

    m_emptyAdd = new QPushButton(QStringLiteral("添加第一个闹钟"), card);
    m_emptyAdd->setObjectName(QStringLiteral("alarmEmptyAdd"));
    m_emptyAdd->setFixedWidth(124);
    m_emptyAdd->setFixedHeight(32);
    m_emptyAdd->setCursor(Qt::PointingHandCursor);
    m_emptyAdd->setToolTip(QStringLiteral("添加闹钟"));
    m_emptyAdd->setStyleSheet(
        QStringLiteral("QPushButton { background: %1; color: white; border: 0;"
                       " border-radius: 8px; padding: 0 14px; font-size: 12px; }"
                       "QPushButton:hover { background: %2; }"
                       "QPushButton:disabled { background: %3; color: %4; }")
            .arg(Theme::color(ThemeColor::AccentColor).name(),
                 Theme::color(ThemeColor::AccentColorHover).name(),
                 Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::MutedText).name()));
    connect(m_emptyAdd, &QPushButton::clicked, this, &AlarmPageWidget::openAddAlarm);
    layout->addSpacing(6);
    layout->addWidget(m_emptyAdd, 0, Qt::AlignHCenter);

    return card;
}

QFrame *AlarmPageWidget::buildListCard()
{
    auto *card = new QFrame(m_content);
    card->setObjectName(QStringLiteral("alarmListCard"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setStyleSheet(
        QStringLiteral("QFrame#alarmListCard { background: %1; border: 1px solid %2;"
                       " border-radius: 14px; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    m_listLayout = new QVBoxLayout(card);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(0);

    m_addRow = new QPushButton(QStringLiteral("＋ 添加闹钟"), card);
    m_addRow->setObjectName(QStringLiteral("alarmAddRow"));
    m_addRow->setCursor(Qt::PointingHandCursor);
    m_addRow->setFixedHeight(36);
    m_addRow->setStyleSheet(
        QStringLiteral("QPushButton { border: 0; background: transparent; color: %1;"
                       " text-align: left; padding: 0 16px; font-size: 11px; }"
                       "QPushButton:hover { background: %2; color: %3; }"
                       "QPushButton:disabled { color: %4; background: transparent; }")
            .arg(Theme::color(ThemeColor::MutedText).name(),
                 Theme::color(ThemeColor::HoverColor).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    connect(m_addRow, &QPushButton::clicked, this, &AlarmPageWidget::openAddAlarm);
    m_listLayout->addWidget(m_addRow);
    return card;
}

QWidget *AlarmPageWidget::buildAlarmRow()
{
    auto *row = new AlarmRowWidget(m_listCard);
    row->editRequested = [this](const Alarm &alarm) { openAlarmEditor(alarm); };
    row->deleteRequested = [this](const Alarm &alarm) { deleteAlarm(alarm); };
    row->enabledChanged = [this](const Alarm &alarm, bool enabled) {
        setAlarmEnabledFromUi(alarm, enabled);
    };
    return row;
}

void AlarmPageWidget::updateListRows(const AlarmPage *page)
{
    // 顺序由核心 `alarms_batch` 给（HH:mm / 文本 / id），`m_view.rows` 照抄；页面只
    // 把同一份顺序绑到行控件。同一个 id 的行跨轮复用：只 updateAlarm，不销毁重建——
    // 列表因此不会闪，悬停态、焦点和滚动位置也不会在每次保存后重置。
    QSet<QString> alive;
    int index = 0;
    const int count = qMin(page->alarms.size(), m_view.rows.size());
    Q_ASSERT(page->alarms.size() == m_view.rows.size());
    for (int alarmIndex = 0; alarmIndex < count; ++alarmIndex) {
        const Alarm &alarm = page->alarms.at(alarmIndex);
        const AlarmRowView &rowView = m_view.rows.at(alarmIndex);
        Q_ASSERT(rowView.alarmId == alarm.id);

        auto *row = static_cast<AlarmRowWidget *>(m_rowPool.value(alarm.id, nullptr));
        if (row == nullptr) {
            row = static_cast<AlarmRowWidget *>(buildAlarmRow());
            m_rowPool.insert(alarm.id, row);
        }
        row->updateAlarm(alarm, rowView);
        // 只搬位置不对的行：全部 insertWidget 一遍会让每一行都重排/重绘，
        // 闹钟多的时候新增或删除一条就像整张列表闪了一下。
        if (m_listLayout->indexOf(row) != index) {
            m_listLayout->removeWidget(row);
            m_listLayout->insertWidget(index, row);
        }
        ++index;
        alive.insert(alarm.id);
    }
    retireMissingRows(alive);
    // 「＋ 添加闹钟」始终留在最后：行都插在 0..N-1 位上，它自然被推到末尾。
}

void AlarmPageWidget::retireMissingRows(const QSet<QString> &alive)
{
    for (auto it = m_rowPool.begin(); it != m_rowPool.end();) {
        if (alive.contains(it.key())) {
            ++it;
            continue;
        }
        QWidget *row = it.value();
        // 删除常常是在这一行自己的按钮 / 开关的槽里发生的：先把行藏掉、再从布局里
        // 摘下来，最后 deleteLater，绝不能当场 delete 掉信号的发送者。
        m_listLayout->removeWidget(row);
        retireWidgetLater(row);
        it = m_rowPool.erase(it);
    }
}

void AlarmPageWidget::rebuildContent()
{
    const AlarmPage *page = currentPage();

    if (m_pageSub != nullptr) {
        const int count = page != nullptr ? page->alarms.size() : 0;
        m_pageSub->setText(QStringLiteral("%1 · %2 个闹钟")
                               .arg(page != nullptr ? page->name : QString())
                               .arg(count));
    }

    if (m_offHint != nullptr) {
        m_offHint->setVisible(m_view.content.offHintVisible);
        if (m_view.content.offHintVisible) {
            m_offHintLabel->setText(m_view.content.offHintText);
        }
    }

    QScrollBar *bar = m_contentScroll->verticalScrollBar();
    const QString pageId = m_view.content.currentPageId;
    const bool pageChanged = pageId != m_shownPageId;
    m_shownPageId = pageId;

    m_emptyCard->setVisible(m_view.content.empty);
    m_listCard->setVisible(!m_view.content.empty);

    if (m_view.content.empty) {
        retireMissingRows(QSet<QString>{});
    } else {
        // 同一页里新增 / 删除一条会改变列表高度。如果滚动条在底部，Qt 会在下一帧
        // 才把新行露出来，中间那一帧就是用户看到的「闪一下」。只在**同一页且可见**
        // 时冻住视口、把布局算完、按原锚点落一次滚动位置；换页 / 隐藏时走原路径
        // （`settleNow` 在页面还没可见时会把布局请求抽掉，不能碰）。
        QWidget *host = layout_settle::repaintHost(m_listCard);
        if (!pageChanged && isVisible() && host != nullptr && host->updatesEnabled()) {
            host->setUpdatesEnabled(false);
            const bool wasAtBottom = bar->value() >= bar->maximum() - 1;
            const int oldValue = bar->value();
            updateListRows(page);
            layout_settle::settleNow(m_listCard);
            bar->setValue(wasAtBottom ? bar->maximum() : qMin(oldValue, bar->maximum()));
            host->setUpdatesEnabled(true);
        } else {
            updateListRows(page);
        }
    }

    m_addRow->setEnabled(m_view.content.addAlarmEnabled);
    m_addRow->setToolTip(m_view.content.addAlarmTooltip);

    // 换页回到顶部。同一页、可见时的增删已在上面的分支里算完布局并保持滚动锚点；
    // 页面不可见时不要 `settleNow`：showEvent 里布局激活会被跳过，
    // 抽掉的 LayoutRequest 不会再补发，滚动内容就停在旧尺寸。
    if (pageChanged) {
        bar->setValue(0);
    }
}

void AlarmPageWidget::selectPageInCore(const QString &pageId)
{
    if (m_repository == nullptr) {
        return;
    }
    if (pageId == m_snapshot.selectedPageId) {
        render();
        return;
    }
    AlarmWriteRequest request;
    request.action = AlarmWriteRequest::Action::SetSelectedPage;
    request.pageId = pageId;
    AlarmEditFlow(editPorts()).mutate(request, QStringLiteral("这次修改没能保存"), true);
}

AlarmEditPorts AlarmPageWidget::editPorts()
{
    AlarmEditPorts ports;
    ports.write = [this](const AlarmWriteRequest &request) { return writeAlarm(request); };
    ports.showFailure = [this](const QString &title, const AlarmMutationResult &result,
                               bool rollback) {
        showMutationError(title, result);
        if (rollback) {
            render();
        }
    };
    return ports;
}

AlarmMutationResult AlarmPageWidget::writeAlarm(const AlarmWriteRequest &request)
{
    if (m_repository == nullptr) {
        AlarmMutationResult result;
        result.kind = AlarmErrorKind::SaveFailed;
        result.error = QStringLiteral("闹钟数据未就绪");
        return result;
    }
    switch (request.action) {
    case AlarmWriteRequest::Action::AddPage:
        return m_repository->addPage(request.name);
    case AlarmWriteRequest::Action::RenamePage:
        return m_repository->renamePage(request.pageId, request.name);
    case AlarmWriteRequest::Action::DeletePage:
        return m_repository->deletePage(request.pageId);
    case AlarmWriteRequest::Action::AddAlarm:
        return m_repository->addAlarm(request.pageId, request.time, request.label,
                                      request.sound, request.enabled);
    case AlarmWriteRequest::Action::UpdateAlarm:
        return m_repository->updateAlarm(request.alarmId, request.time, request.label,
                                         request.sound, request.enabled);
    case AlarmWriteRequest::Action::DeleteAlarm:
        return m_repository->deleteAlarm(request.alarmId);
    case AlarmWriteRequest::Action::SetSelectedPage:
        return m_repository->setSelectedPage(request.pageId);
    case AlarmWriteRequest::Action::SetPageEnabled:
        return m_repository->setPageEnabled(request.pageId, request.enabled);
    case AlarmWriteRequest::Action::SetAlarmEnabled:
        return m_repository->setAlarmEnabled(request.alarmId, request.enabled);
    }
    AlarmMutationResult result;
    result.kind = AlarmErrorKind::SaveFailed;
    result.error = QStringLiteral("未知的闹钟写操作");
    return result;
}

void AlarmPageWidget::openAddPage()
{
    if (m_repository == nullptr) {
        return;
    }
    PageSettingsDialog dialog(defaultNewPageName(m_snapshot), 0, false, false, this);
    AlarmEditPorts ports = editPorts();
    ports.nextPageDraft = [&dialog]() -> std::optional<AlarmPageDraft> {
        if (dialog.exec() != QDialog::Accepted) {
            return std::nullopt;
        }
        AlarmPageDraft draft;
        draft.name = dialog.pageName();
        draft.deleted = dialog.deleted();
        return draft;
    };
    ports.showPageExplanation = [&dialog](const QString &text) { dialog.setExplanation(text); };
    AlarmEditFlow(std::move(ports)).addPage();
}

void AlarmPageWidget::openPageSettings()
{
    const AlarmPage *page = currentPage();
    if (page == nullptr || m_repository == nullptr) {
        return;
    }
    const QString pageId = page->id;
    const QString originalName = page->name;
    PageSettingsDialog dialog(originalName, page->alarms.size(), m_snapshot.pages.size() > 1, true,
                              this);
    AlarmEditPorts ports = editPorts();
    ports.nextPageDraft = [&dialog]() -> std::optional<AlarmPageDraft> {
        if (dialog.exec() != QDialog::Accepted) {
            return std::nullopt;
        }
        AlarmPageDraft draft;
        draft.name = dialog.pageName();
        draft.deleted = dialog.deleted();
        return draft;
    };
    ports.showPageExplanation = [&dialog](const QString &text) { dialog.setExplanation(text); };
    AlarmEditFlow(std::move(ports)).editPage(pageId, originalName);
}

void AlarmPageWidget::openAddAlarm()
{
    const AlarmPage *page = currentPage();
    if (page == nullptr || m_repository == nullptr) {
        return;
    }
    AlarmEditDialog dialog(nullptr, this);
    AlarmEditPorts ports = editPorts();
    ports.nextAlarmDraft = [&dialog]() -> std::optional<AlarmDraft> {
        if (dialog.exec() != QDialog::Accepted) {
            return std::nullopt;
        }
        AlarmDraft draft;
        draft.time = dialog.time();
        draft.label = dialog.label();
        draft.sound = dialog.sound();
        draft.enabled = dialog.enabled();
        return draft;
    };
    AlarmEditFlow(std::move(ports)).addAlarm(page->id);
}

void AlarmPageWidget::openAlarmEditor(const Alarm &alarm)
{
    if (m_repository == nullptr) {
        return;
    }
    AlarmEditDialog dialog(&alarm, this);
    AlarmEditPorts ports = editPorts();
    ports.nextAlarmDraft = [&dialog]() -> std::optional<AlarmDraft> {
        if (dialog.exec() != QDialog::Accepted) {
            return std::nullopt;
        }
        AlarmDraft draft;
        draft.time = dialog.time();
        draft.label = dialog.label();
        draft.sound = dialog.sound();
        draft.enabled = dialog.enabled();
        return draft;
    };
    AlarmEditFlow(std::move(ports)).editAlarm(alarm.id);
}

void AlarmPageWidget::deleteAlarm(const Alarm &alarm)
{
    if (m_repository == nullptr) {
        return;
    }
    if (!ConfirmDialog::askDestructive(this, QStringLiteral("删除闹钟"),
                                       QStringLiteral("删除闹钟「%1」？删除后不能撤销。")
                                           .arg(alarmDisplayLabel(alarm)),
                                       QStringLiteral("删除"), 200)) {
        return;
    }
    AlarmWriteRequest request;
    request.action = AlarmWriteRequest::Action::DeleteAlarm;
    request.alarmId = alarm.id;
    AlarmEditFlow(editPorts()).mutate(request, QStringLiteral("这次修改没能保存"), true);
}

void AlarmPageWidget::setPageEnabledFromUi(bool enabled)
{
    const AlarmPage *page = currentPage();
    if (page == nullptr || m_repository == nullptr) {
        return;
    }
    if (page->enabled == enabled) {
        return;
    }
    AlarmWriteRequest request;
    request.action = AlarmWriteRequest::Action::SetPageEnabled;
    request.pageId = page->id;
    request.enabled = enabled;
    AlarmEditFlow(editPorts()).mutate(request, QStringLiteral("这次修改没能保存"), true);
}

void AlarmPageWidget::setAlarmEnabledFromUi(const Alarm &alarm, bool enabled)
{
    if (m_repository == nullptr || alarm.enabled == enabled) {
        return;
    }
    AlarmWriteRequest request;
    request.action = AlarmWriteRequest::Action::SetAlarmEnabled;
    request.alarmId = alarm.id;
    request.enabled = enabled;
    AlarmEditFlow(editPorts()).mutate(request, QStringLiteral("这次修改没能保存"), true);
}

void AlarmPageWidget::showMutationError(const QString &what, const AlarmMutationResult &result)
{
    MessageBoxWindow::information(this, QStringLiteral("保存失败"),
                                  saveFailureText(what, result.error));
}

} // namespace jiwei
