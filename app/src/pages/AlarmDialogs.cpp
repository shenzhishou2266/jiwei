#include "pages/AlarmDialogs.h"

#include "controls/ConfirmDialog.h"
#include "controls/MenuPanel.h"
#include "controls/TimeWheelPicker.h"
#include "data/Alarms.h"
#include "data/SettingsText.h"
#include "theme/Theme.h"

#include <QAction>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>

namespace jiwei
{
namespace
{

QLabel *dialogTitle(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    QFont font = label->font();
    font.setPixelSize(14);
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    label->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                             .arg(Theme::color(ThemeColor::TextPrimary).name()));
    return label;
}

QLabel *note(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    QFont font = label->font();
    font.setPixelSize(11);
    label->setFont(font);
    label->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                             .arg(Theme::color(ThemeColor::MutedText).name()));
    return label;
}

QPushButton *flatButton(const QString &text, QWidget *parent)
{
    auto *button = new QPushButton(text, parent);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(32);
    button->setMinimumWidth(64);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background: %1; border: 1px solid %2; border-radius: 8px;"
                       " padding: 0 14px; color: %3; font-size: 12px; }"
                       "QPushButton:hover { background: %4; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::HoverColor).name()));
    return button;
}

QPushButton *primaryButton(const QString &text, QWidget *parent)
{
    auto *button = new QPushButton(text, parent);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(32);
    button->setMinimumWidth(76);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background: %1; color: white; border: 0;"
                       " border-radius: 8px; padding: 0 16px; font-size: 12px; }"
                       "QPushButton:hover { background: %2; }"
                       "QPushButton:disabled { background: %3; color: %4; }")
            .arg(Theme::color(ThemeColor::AccentColor).name(),
                 Theme::color(ThemeColor::AccentColorHover).name(),
                 Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::MutedText).name()));
    return button;
}

QPushButton *dangerButton(const QString &text, QWidget *parent)
{
    auto *button = new QPushButton(text, parent);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(32);
    button->setStyleSheet(
        QStringLiteral("QPushButton { border: 0; background: transparent; color: %1;"
                       " padding: 0 4px; font-size: 11px; }"
                       "QPushButton:disabled { color: %2; }")
            .arg(Theme::color(ThemeColor::StatusRed).name(),
                 Theme::color(ThemeColor::MutedText).name()));
    return button;
}

void applyDialogBackground(QDialog *dialog)
{
    dialog->setStyleSheet(QStringLiteral("QDialog { background: %1; }")
                              .arg(Theme::color(ThemeColor::CardBackground).name()));
    Theme::registerThemeWindow(dialog);
}

/// Enter / 小键盘 Enter 都等价于点保存（QDialog 的默认按钮在自绘控件里不一定收得到）。
void installEnterShortcut(QDialog *dialog, QPushButton *save)
{
    for (const Qt::Key key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto *shortcut = new QShortcut(QKeySequence(key), dialog);
        QObject::connect(shortcut, &QShortcut::activated, save, &QPushButton::click);
    }
}

/// 属性组里一行：左侧 44px 小标题，右侧给调用方填控件。
QHBoxLayout *groupRow(QVBoxLayout *layout, QWidget *parent, const QString &labelText)
{
    auto *row = new QWidget(parent);
    row->setFixedHeight(44);
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(14, 0, 14, 0);
    h->setSpacing(10);
    auto *label = new QLabel(labelText, row);
    label->setObjectName(QStringLiteral("alarmGroupLabel"));
    QFont font = label->font();
    font.setPixelSize(11);
    label->setFont(font);
    label->setFixedWidth(44);
    label->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                             .arg(Theme::color(ThemeColor::MutedText).name()));
    h->addWidget(label);
    layout->addWidget(row);
    return h;
}

/// 属性组里两行之间的 1px 分隔线，左右各缩进 14。
void addInsetLine(QVBoxLayout *layout, QWidget *parent)
{
    auto *host = new QWidget(parent);
    auto *h = new QHBoxLayout(host);
    h->setContentsMargins(14, 0, 14, 0);
    h->setSpacing(0);
    auto *line = new QFrame(host);
    line->setFixedHeight(1);
    line->setStyleSheet(QStringLiteral("background: %1;")
                            .arg(Theme::color(ThemeColor::BorderColor).name()));
    h->addWidget(line);
    layout->addWidget(host);
}

} // namespace

AlarmEditDialog::AlarmEditDialog(const Alarm *existing, QWidget *parent)
    : QDialog(parent)
    , m_editing(existing != nullptr)
    , m_sound(existing != nullptr ? existing->sound : defaultNotificationSoundName())
{
    if (m_sound.isEmpty()) {
        m_sound = defaultNotificationSoundName();
    }
    setWindowTitle(m_editing ? QStringLiteral("编辑闹钟") : QStringLiteral("新增闹钟"));
    setModal(true);
    setFixedWidth(420);
    applyDialogBackground(this);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(22, 20, 22, 18);
    root->setSpacing(0);
    root->addWidget(dialogTitle(m_editing ? QStringLiteral("编辑闹钟")
                                          : QStringLiteral("新增闹钟"),
                                this));

    m_picker = new TimeWheelPicker(this);
    const QString initialTime = existing != nullptr && existing->timeValid
                                    ? existing->time
                                    : alarmDefaultTime();
    m_picker->setTime(initialTime.left(2).toInt(), initialTime.mid(3, 2).toInt());
    root->addSpacing(2);
    root->addWidget(m_picker, 0, Qt::AlignHCenter);

    auto *hint = new QLabel(this);
    hint->setObjectName(QStringLiteral("alarmTimeHint"));
    hint->setAlignment(Qt::AlignCenter);
    QFont hintFont = hint->font();
    hintFont.setPixelSize(11);
    hint->setFont(hintFont);
    hint->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                            .arg(Theme::color(ThemeColor::MutedText).name()));
    const auto updateHint = [this, hint] {
        hint->setText(QStringLiteral("每天 · %1 响铃").arg(time()));
    };
    m_picker->onChanged = updateHint;
    updateHint();
    root->addSpacing(1);
    root->addWidget(hint);
    root->addSpacing(14);

    auto *group = new QFrame(this);
    group->setObjectName(QStringLiteral("alarmGroup"));
    group->setAttribute(Qt::WA_StyledBackground, true);
    group->setStyleSheet(
        QStringLiteral("QFrame#alarmGroup { background: %1; border-radius: 12px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name()));
    auto *g = new QVBoxLayout(group);
    g->setContentsMargins(0, 0, 0, 0);
    g->setSpacing(0);
    root->addWidget(group);

    QHBoxLayout *labelRow = groupRow(g, group, QStringLiteral("标签"));
    m_label = new QLineEdit(existing != nullptr ? existing->label : QString(), group);
    m_label->setObjectName(QStringLiteral("alarmLabelInput"));
    m_label->setPlaceholderText(QStringLiteral("未命名闹钟"));
    m_label->setMaxLength(kMaxAlarmLabelChars);
    m_label->setAlignment(Qt::AlignRight);
    m_label->setFixedHeight(30);
    m_label->setStyleSheet(
        QStringLiteral("QLineEdit { background: transparent; border: 0; padding: 0;"
                       " color: %1; font-size: 12px; }"
                       "QLineEdit:focus { background: transparent; border: 0; }")
            .arg(Theme::color(ThemeColor::TextPrimary).name()));
    labelRow->addWidget(m_label, 1);

    addInsetLine(g, group);

    QHBoxLayout *soundRow = groupRow(g, group, QStringLiteral("提示音"));
    m_soundButton = new QPushButton(QStringLiteral("%1  ›").arg(m_sound), group);
    m_soundButton->setObjectName(QStringLiteral("alarmSoundValue"));
    m_soundButton->setCursor(Qt::PointingHandCursor);
    m_soundButton->setToolTip(QStringLiteral("试听在设置里；这里只决定用哪个"));
    m_soundButton->setStyleSheet(
        QStringLiteral("QPushButton { border: 0; background: transparent; color: %1;"
                       " font-size: 12px; padding: 0; text-align: right; }"
                       "QPushButton:hover { color: %2; }")
            .arg(Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::AccentColor).name()));
    connect(m_soundButton, &QPushButton::clicked, this, &AlarmEditDialog::chooseSound);
    soundRow->addStretch(1);
    soundRow->addWidget(m_soundButton);

    addInsetLine(g, group);

    QHBoxLayout *enabledRow = groupRow(g, group, QStringLiteral("启用"));
    m_enabled = new MiniSwitch(group);
    m_enabled->setChecked(existing != nullptr ? existing->enabled : true);
    enabledRow->addStretch(1);
    enabledRow->addWidget(m_enabled);

    root->addSpacing(16);
    auto *foot = new QHBoxLayout;
    foot->setSpacing(8);
    foot->addStretch(1);
    auto *cancel = flatButton(QStringLiteral("取消"), this);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    auto *save = primaryButton(QStringLiteral("保存"), this);
    save->setDefault(true);
    connect(save, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_label, &QLineEdit::returnPressed, save, &QPushButton::click);
    installEnterShortcut(this, save);
    foot->addWidget(cancel);
    foot->addWidget(save);
    root->addLayout(foot);

    layout()->setSizeConstraint(QLayout::SetDefaultConstraint);
    adjustSize();
    setFixedWidth(420);
    setMinimumHeight(layout()->minimumSize().height());
    m_picker->focusHour();
}

QString AlarmEditDialog::time() const
{
    return QStringLiteral("%1:%2")
        .arg(m_picker->hour(), 2, 10, QLatin1Char('0'))
        .arg(m_picker->minute(), 2, 10, QLatin1Char('0'));
}

QString AlarmEditDialog::label() const
{
    return m_label->text().trimmed();
}

QString AlarmEditDialog::sound() const
{
    return m_sound;
}

bool AlarmEditDialog::enabled() const
{
    return m_enabled != nullptr && m_enabled->isChecked();
}

void AlarmEditDialog::chooseSound()
{
    MenuPanel menu(this, 12);
    const QStringList names = notificationSoundNames();
    for (const QString &name : names) {
        QAction *action = menu.addAction((name == m_sound ? QStringLiteral("✓  ")
                                                          : QStringLiteral("    "))
                                         + name);
        action->setData(name);
    }
    if (QAction *picked = menu.exec(m_soundButton->mapToGlobal(
            QPoint(0, m_soundButton->height() + 4)))) {
        m_sound = picked->data().toString();
        m_soundButton->setText(QStringLiteral("%1  ›").arg(m_sound));
    }
}

void AlarmEditDialog::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

PageSettingsDialog::PageSettingsDialog(const QString &pageName, int alarmCount, bool canDelete,
                                       bool editing, QWidget *parent)
    : QDialog(parent)
    , m_pageName(pageName)
    , m_alarmCount(alarmCount)
    , m_editing(editing)
{
    setWindowTitle(m_editing ? QStringLiteral("页设置") : QStringLiteral("新增闹钟页"));
    setModal(true);
    setFixedWidth(380);
    applyDialogBackground(this);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(22, 20, 22, 18);
    root->setSpacing(0);
    root->addWidget(dialogTitle(m_editing ? QStringLiteral("页设置")
                                          : QStringLiteral("新增闹钟页"),
                                this));
    root->addSpacing(16);

    auto *group = new QFrame(this);
    group->setObjectName(QStringLiteral("alarmGroup"));
    group->setAttribute(Qt::WA_StyledBackground, true);
    group->setStyleSheet(
        QStringLiteral("QFrame#alarmGroup { background: %1; border-radius: 12px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name()));
    auto *g = new QVBoxLayout(group);
    g->setContentsMargins(0, 0, 0, 0);
    g->setSpacing(0);
    root->addWidget(group);

    QHBoxLayout *nameRow = groupRow(g, group, QStringLiteral("页名"));
    // 新增页：默认名只作为 placeholder，不写进输入框——用户不用先删一遍。
    m_name = new QLineEdit(m_editing ? pageName : QString(), group);
    m_name->setObjectName(QStringLiteral("alarmPageNameInput"));
    m_name->setPlaceholderText(m_editing ? QStringLiteral("例如：日常") : pageName);
    m_name->setMaxLength(kMaxPageNameChars);
    m_name->setAlignment(Qt::AlignRight);
    m_name->setFixedHeight(30);
    m_name->setStyleSheet(
        QStringLiteral("QLineEdit { background: transparent; border: 0; padding: 0;"
                       " color: %1; font-size: 12px; }"
                       "QLineEdit:focus { background: transparent; border: 0; }")
            .arg(Theme::color(ThemeColor::TextPrimary).name()));
    nameRow->addWidget(m_name, 1);

    const QString explanationText =
        m_editing
            ? (canDelete
                   ? QStringLiteral("%1 条闹钟 · 删除页会一起删掉页内的闹钟").arg(m_alarmCount)
                   : QStringLiteral("%1 条闹钟 · 这是最后一页，不能删除").arg(m_alarmCount))
            : QStringLiteral("页总开关默认打开；页内暂时没有闹钟");
    m_explanation = note(explanationText, this);
    m_explanation->setObjectName(QStringLiteral("alarmPageExplanation"));
    root->addSpacing(10);
    root->addWidget(m_explanation);

    root->addSpacing(16);
    auto *foot = new QHBoxLayout;
    foot->setSpacing(8);
    if (m_editing) {
        auto *del = dangerButton(QStringLiteral("删除此页"), this);
        del->setEnabled(canDelete);
        del->setToolTip(canDelete ? QString() : QStringLiteral("最后一页不能删除"));
        connect(del, &QPushButton::clicked, this, &PageSettingsDialog::confirmDelete);
        foot->addWidget(del);
    }
    foot->addStretch(1);
    auto *cancel = flatButton(QStringLiteral("取消"), this);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    m_save = primaryButton(QStringLiteral("保存"), this);
    m_save->setDefault(true);
    connect(m_name, &QLineEdit::returnPressed, m_save, &QPushButton::click);
    connect(m_save, &QPushButton::clicked, this, &QDialog::accept);
    installEnterShortcut(this, m_save);
    foot->addWidget(cancel);
    foot->addWidget(m_save);
    root->addLayout(foot);

    layout()->setSizeConstraint(QLayout::SetDefaultConstraint);
    adjustSize();
    setFixedWidth(380);
    setMinimumHeight(layout()->minimumSize().height());
    m_name->setFocus();
    // 打开时 QLineEdit 会整段选中；等对话框真正上屏后再收掉，避免「休闲」是一块反白。
    QTimer::singleShot(0, m_name, [this] {
        m_name->deselect();
        m_name->setCursorPosition(m_name->text().size());
    });
}

QString PageSettingsDialog::pageName() const
{
    const QString text = m_name->text().trimmed();
    if (text.isEmpty() && !m_editing) {
        return m_name->placeholderText().trimmed();
    }
    return text;
}

void PageSettingsDialog::setExplanation(const QString &text)
{
    if (m_explanation == nullptr) {
        return;
    }
    m_explanation->setText(text);
    m_explanation->setStyleSheet(
        QStringLiteral("color: %1; background: transparent;")
            .arg(Theme::color(ThemeColor::StatusRed).name()));
    m_name->setFocus();
    m_name->selectAll();
    adjustSize();
    setFixedWidth(380);
}

void PageSettingsDialog::confirmDelete()
{
    // **用构造时从仓库拿到的原页名**，不是输入框里改过的名字：改名后点删除，
    // 提示的必须是真正要被删掉的那一页。
    const QString name = m_pageName;
    if (!ConfirmDialog::askDestructive(this, QStringLiteral("删除页"),
                                       alarmPageDeletePrompt(name, m_alarmCount),
                                       QStringLiteral("删除"), 200)) {
        return;
    }
    m_deleted = true;
    accept();
}

void PageSettingsDialog::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_save != nullptr && m_save->isEnabled()) {
            accept();
        }
        return;
    }
    QDialog::keyPressEvent(event);
}

} // namespace jiwei
