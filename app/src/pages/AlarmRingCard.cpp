#include "pages/AlarmRingCard.h"

#include "pages/AlarmLabel.h"
#include "theme/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace jiwei
{
namespace
{

void clearLayout(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->hide();
            delete widget;
        }
        delete item;
    }
}

} // namespace

AlarmRingCard::AlarmRingCard(QWidget *parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("alarmRingCard"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(
        QStringLiteral("QFrame#alarmRingCard { background: %1; border: 1px solid %2;"
                       " border-radius: 10px; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::AccentColor).name()));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    // 点卡片空白不关闭：卡片本身没有点击处理，只有「关闭」按钮。
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 11, 14, 10);
    layout->setSpacing(6);

    auto *header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(8);
    m_title = makeAlarmLabel(QString(), 14, Theme::color(ThemeColor::TextPrimary), this);
    m_title->setObjectName(QStringLiteral("alarmRingTitle"));
    QFont titleFont = m_title->font();
    titleFont.setWeight(QFont::DemiBold);
    m_title->setFont(titleFont);
    header->addWidget(m_title, 1);

    auto *close = new QPushButton(QStringLiteral("关闭"), this);
    close->setObjectName(QStringLiteral("alarmRingClose"));
    close->setCursor(Qt::PointingHandCursor);
    close->setFixedHeight(26);
    close->setStyleSheet(
        QStringLiteral("QPushButton { background: %1; color: white; border: 0;"
                       " border-radius: 7px; padding: 3px 12px; }"
                       "QPushButton:hover { background: %2; }")
            .arg(Theme::color(ThemeColor::AccentColor).name(),
                 Theme::color(ThemeColor::AccentColorHover).name()));
    connect(close, &QPushButton::clicked, this, &AlarmRingCard::closeRequested);
    header->addWidget(close, 0, Qt::AlignTop);
    layout->addLayout(header);

    m_itemsLayout = new QVBoxLayout;
    m_itemsLayout->setContentsMargins(0, 0, 0, 0);
    m_itemsLayout->setSpacing(3);
    layout->addLayout(m_itemsLayout);

    m_soundOff = makeAlarmLabel(QStringLiteral("提示音已关闭，只会高亮"), 11,
                                Theme::color(ThemeColor::MutedText), this);
    m_soundOff->setObjectName(QStringLiteral("alarmRingSoundOff"));
    m_soundOff->hide();
    layout->addWidget(m_soundOff);

    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("alarmRingProgress"));
    m_progress->setTextVisible(false);
    m_progress->setRange(0, 1000);
    m_progress->setFixedHeight(3);
    m_progress->setStyleSheet(
        QStringLiteral("QProgressBar { background: %1; border: 0; border-radius: 1px; }"
                       "QProgressBar::chunk { background: %2; border-radius: 1px; }")
            .arg(Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::AccentColor).name()));
    layout->addWidget(m_progress);

    m_progressTimer = new QTimer(this);
    // 16ms ≈ 60fps：100ms（10fps）下 3px 进度条每跳约 7px，肉眼能看出台阶。
    // 这张卡只在响铃可见的 10 秒内跑，可见性检查仍在 timeout 里，隐藏就停。
    m_progressTimer->setInterval(16);
    connect(m_progressTimer, &QTimer::timeout, this, [this]() {
        // 页面切走 / 窗口隐藏时不要每秒醒 10 次做无人看的进度（与 ADR-0077 同一条口径）；
        // 回来时 AlarmPage::showEvent → refresh() → applyState() 会重算并重新起表。
        if (!isVisible()) {
            m_progressTimer->stop();
            return;
        }
        updateProgress();
    });

    hide();
}

void AlarmRingCard::setClock(Clock clock)
{
    m_clock = std::move(clock);
    if (m_ring.isRinging()) {
        updateProgress();
    }
}

void AlarmRingCard::setRing(const AlarmRing &ring, const AlarmRingView &view)
{
    m_ring = ring;
    m_view = view;
    applyState();
}

void AlarmRingCard::refresh()
{
    applyState();
}

void AlarmRingCard::applyState()
{
    if (!m_ring.isRinging()) {
        if (m_progressTimer != nullptr) {
            m_progressTimer->stop();
        }
        hide();
        return;
    }

    applyView();
    show();
    updateProgress();
    if (m_progressTimer != nullptr && !m_progressTimer->isActive()) {
        m_progressTimer->start();
    }
}

void AlarmRingCard::applyView()
{
    m_title->setText(m_view.title);

    clearLayout(m_itemsLayout);
    for (const QString &item : m_view.items) {
        auto *row = makeAlarmLabel(item, 13, Theme::color(ThemeColor::TextPrimary), this);
        row->setObjectName(QStringLiteral("alarmRingItem"));
        m_itemsLayout->addWidget(row);
    }
    m_soundOff->setVisible(m_view.soundOffVisible);
}

void AlarmRingCard::updateProgress()
{
    if (m_progress == nullptr || !m_ring.isRinging()) {
        return;
    }
    const QDateTime now = m_clock ? m_clock() : QDateTime::currentDateTime();
    m_progress->setValue(ringProgressPermille(m_ring, now));
}

} // namespace jiwei
