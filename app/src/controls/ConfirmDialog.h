// 确认 / 提示对话框：全应用统一的一套（380 宽、内容驱动高度）。
//
// 版式：
//   - 标题 14px DemiBold TextPrimary，左对齐；正文 12px TextSecondary，水平居中，
//     可换行，内容宽 336；标题与正文之间 12px
//   - 正文下 20px 直接到按钮行（不画分隔线，和编辑页 / 页设置一致）
//   - 按钮 32 高、圆角 8、12px，右下对齐：
//       取消     CardBackground + BorderColor 描边
//       普通确认 AccentColor 白字（写回 / 创建目录 / 模板选择）
//       删除确认 StatusRed 白字（删除 / 清空 / 移除，走 askDestructive）
//       提示框   AccentColor 白字（单按钮）
//   - 标题栏走系统边框；Qt 默认居中于父窗
//
// 单行文字输入框（TextInputDialog）也复用同一套标题 / 正文 / 分隔线 / 按钮语言。
#pragma once

#include <QDialog>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTextStream>
#include <QVBoxLayout>

#include "theme/Theme.h"

namespace jiwei
{
namespace dialog_parts
{

/// 调试用：把对话框离屏截图，并把窗口尺寸、标题、正文与各按钮的几何写进文本。
inline void debugDumpDialog(QWidget *dialog, const QString &pngFile, const QString &textFile)
{
    dialog->grab().save(pngFile);
    QFile out(textFile);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    stream << "dialog=" << dialog->width() << "x" << dialog->height() << "\n";
    const auto report = [&](const char *name, QWidget *widget) {
        if (widget == nullptr) {
            return;
        }
        const QPoint pos = widget->mapTo(dialog, QPoint(0, 0));
        stream << name << "=" << pos.x() << "," << pos.y() << " " << widget->width() << "x"
               << widget->height() << "\n";
    };
    report("title", dialog->findChild<QLabel *>(QStringLiteral("dialogTitle")));
    report("message", dialog->findChild<QLabel *>(QStringLiteral("dialogMessage")));
    int index = 0;
    for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
        const QPoint pos = button->mapTo(dialog, QPoint(0, 0));
        stream << "button" << index++ << "=" << button->text() << " " << pos.x() << "," << pos.y()
               << " " << button->width() << "x" << button->height() << "\n";
    }
    stream.flush();
    out.close();
}

/// 共用骨架：22/20/22/18 外边距 + 标题 + 正文 + 分隔线 + 右下按钮行。
inline QHBoxLayout *buildMessageBody(QDialog *dialog, const QString &title, const QString &message)
{
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(22, 20, 22, 18);
    layout->setSpacing(0);

    auto *titleLabel = new QLabel(title, dialog);
    titleLabel->setObjectName(QStringLiteral("dialogTitle"));
    titleLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    QFont titleFont = titleLabel->font();
    titleFont.setPixelSize(14);
    titleFont.setWeight(QFont::DemiBold);
    titleLabel->setFont(titleFont);
    titleLabel->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                  .arg(Theme::color(ThemeColor::TextPrimary).name()));
    layout->addWidget(titleLabel);

    auto *messageLabel = new QLabel(message, dialog);
    messageLabel->setObjectName(QStringLiteral("dialogMessage"));
    messageLabel->setWordWrap(true);
    messageLabel->setAlignment(Qt::AlignCenter);
    messageLabel->setFixedWidth(336);
    QFont messageFont = messageLabel->font();
    messageFont.setPixelSize(12);
    messageLabel->setFont(messageFont);
    messageLabel->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                    .arg(Theme::color(ThemeColor::TextSecondary).name()));
    layout->addSpacing(12);
    layout->addWidget(messageLabel);
    layout->addSpacing(20);

    auto *buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(8);
    buttons->addStretch();
    layout->addLayout(buttons);
    return buttons;
}

/// 取消 / 次要动作：Card 底 + Border 描边、32 高、12px。
inline QPushButton *makeFlatButton(QDialog *dialog, const QString &text)
{
    auto *button = new QPushButton(text, dialog);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(32);
    button->setMinimumWidth(64);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; border:1px solid %2; border-radius:8px;"
                       " padding:0 14px; color:%3; font-size:12px; }"
                       "QPushButton:hover { background:%4; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::HoverColor).name()));
    return button;
}

/// 主按钮：普通操作用 Accent，删除 / 清空 / 移除用 StatusRed。
inline QPushButton *makePrimaryButton(QDialog *dialog, const QString &text, bool destructive)
{
    const QColor background = destructive ? Theme::color(ThemeColor::StatusRed)
                                          : Theme::color(ThemeColor::AccentColor);
    const QColor hover = destructive ? Theme::color(ThemeColor::DeepRed)
                                     : Theme::color(ThemeColor::AccentColorHover);
    auto *button = new QPushButton(text, dialog);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(32);
    button->setMinimumWidth(76);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:white; border:0; border-radius:8px;"
                       " padding:0 16px; font-size:12px; }"
                       "QPushButton:hover { background:%2; }"
                       "QPushButton:disabled { background:%3; color:%4; }")
            .arg(background.name(), hover.name(),
                 Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::MutedText).name()));
    return button;
}

/// 固定 380 宽、高度按内容收（正文已固定 336 宽，换行高度可算）。
inline void finishDialog(QDialog *dialog)
{
    dialog->layout()->setSizeConstraint(QLayout::SetDefaultConstraint);
    dialog->adjustSize();
    dialog->setFixedWidth(380);
    dialog->setFixedHeight(dialog->layout()->sizeHint().height());
}

} // namespace dialog_parts

/// 删除 / 操作确认对话框。
class ConfirmDialog : public QDialog
{
    Q_OBJECT

public:
    /// `height` 只为兼容既有调用点保留；新版高度由内容决定。
    ConfirmDialog(const QString &title, const QString &message, const QString &confirmText,
                  QWidget *parent, int height = 200,
                  const QString &cancelText = QStringLiteral("取消"), bool destructive = false)
        : QDialog(parent)
    {
        setWindowTitle(title);
        setFixedWidth(380);
        setStyleSheet(QStringLiteral("QDialog { background:%1; }")
                          .arg(Theme::color(ThemeColor::CardBackground).name()));
        Theme::registerThemeWindow(this);
        Q_UNUSED(height);

        QHBoxLayout *buttons = dialog_parts::buildMessageBody(this, title, message);

        auto *cancelButton = dialog_parts::makeFlatButton(this, cancelText);
        connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
        buttons->addWidget(cancelButton);

        auto *confirmButton = dialog_parts::makePrimaryButton(this, confirmText, destructive);
        confirmButton->setDefault(true);
        connect(confirmButton, &QPushButton::clicked, this, &QDialog::accept);
        buttons->addWidget(confirmButton);

        dialog_parts::finishDialog(this);
    }

    /// 普通确认（写回 / 创建目录 / 模板选择）：确认按钮 AccentColor。
    static bool ask(QWidget *parent, const QString &title, const QString &message,
                    const QString &confirmText = QStringLiteral("确认"), int height = 200,
                    const QString &cancelText = QStringLiteral("取消"))
    {
        ConfirmDialog dialog(title, message, confirmText, parent, height, cancelText, false);
        return dialog.exec() == QDialog::Accepted;
    }

    /// 删除 / 清空 / 移除：确认按钮 StatusRed。
    static bool askDestructive(QWidget *parent, const QString &title, const QString &message,
                               const QString &confirmText = QStringLiteral("删除"),
                               int height = 200,
                               const QString &cancelText = QStringLiteral("取消"))
    {
        ConfirmDialog dialog(title, message, confirmText, parent, height, cancelText, true);
        return dialog.exec() == QDialog::Accepted;
    }

    /// 调试（--debug-dialog confirm）：离屏截图 + 关键控件几何写到文本。
    void debugDump(const QString &pngFile, const QString &textFile)
    {
        dialog_parts::debugDumpDialog(this, pngFile, textFile);
    }

protected:
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
    {
        // 暗色主题下新窗口上屏第一帧的白闪（见 Theme::eraseWindowBackgroundWithTheme）
        if (type == QByteArrayLiteral("windows_generic_MSG")
            && eraseWindowBackgroundWithTheme(message, result)) {
            return true;
        }
        return QDialog::nativeEvent(type, message, result);
    }
};

/// 通用消息提示窗：单按钮，确认按钮 AccentColor。
class MessageBoxWindow : public QDialog
{
    Q_OBJECT

public:
    /// `height` 只为兼容既有调用点保留；新版高度由内容决定。
    MessageBoxWindow(const QString &title, const QString &message,
                     const QString &buttonText = QStringLiteral("确定"), QWidget *parent = nullptr,
                     int height = 240)
        : QDialog(parent)
    {
        setWindowTitle(title);
        setFixedWidth(380);
        setStyleSheet(QStringLiteral("QDialog { background:%1; }")
                          .arg(Theme::color(ThemeColor::CardBackground).name()));
        Theme::registerThemeWindow(this);
        Q_UNUSED(height);

        QHBoxLayout *buttons = dialog_parts::buildMessageBody(this, title, message);

        auto *confirmButton = dialog_parts::makePrimaryButton(this, buttonText, false);
        confirmButton->setDefault(true);
        connect(confirmButton, &QPushButton::clicked, this, &QDialog::accept);
        buttons->addWidget(confirmButton);

        dialog_parts::finishDialog(this);
    }

    /// 模态显示；返回是否点了确定。
    bool showMessage()
    {
        return exec() == QDialog::Accepted;
    }

    /// 调试（--debug-dialog message）：离屏截图 + 关键控件几何写到文本。
    void debugDump(const QString &pngFile, const QString &textFile)
    {
        dialog_parts::debugDumpDialog(this, pngFile, textFile);
    }

    /// 便捷入口：ConfirmDialog::information(parent, "提示", "图片已复制到剪贴板")。
    static bool information(QWidget *parent, const QString &title, const QString &message,
                            const QString &buttonText = QStringLiteral("确定"), int height = 240)
    {
        MessageBoxWindow window(title, message, buttonText, parent, height);
        return window.showMessage();
    }

protected:
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
    {
        if (type == QByteArrayLiteral("windows_generic_MSG")
            && eraseWindowBackgroundWithTheme(message, result)) {
            return true;
        }
        return QDialog::nativeEvent(type, message, result);
    }
};

} // namespace jiwei
