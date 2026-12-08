// 单行文字输入对话框（确认框的兄弟）：给"重命名区域 / 设置区域大小"这类
// 原生 QInputDialog 换一套与分析板一致的外观。
//
// 版式沿用 ConfirmDialog（见 controls/ConfirmDialog.h）：380 宽、内容驱动高度、
// 标题 + 说明 + 36px 输入框 + 1px 分隔线 + 右下 32px 按钮。
#pragma once

#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "controls/ConfirmDialog.h"
#include "theme/Theme.h"

namespace jiwei
{

class TextInputDialog : public QDialog
{
public:
    TextInputDialog(const QString &title, const QString &prompt, const QString &initial,
                    const QString &confirmText, QWidget *parent)
        : QDialog(parent)
    {
        setWindowTitle(title);
        setFixedWidth(380);
        setStyleSheet(QStringLiteral("QDialog { background:%1; }")
                          .arg(Theme::color(ThemeColor::CardBackground).name()));
        Theme::registerThemeWindow(this);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(22, 20, 22, 18);
        layout->setSpacing(0);

        auto *titleLabel = new QLabel(title, this);
        titleLabel->setObjectName(QStringLiteral("dialogTitle"));
        QFont titleFont = titleLabel->font();
        titleFont.setPixelSize(14);
        titleFont.setWeight(QFont::DemiBold);
        titleLabel->setFont(titleFont);
        titleLabel->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                      .arg(Theme::color(ThemeColor::TextPrimary).name()));
        layout->addWidget(titleLabel);

        auto *promptLabel = new QLabel(prompt, this);
        promptLabel->setObjectName(QStringLiteral("dialogMessage"));
        promptLabel->setWordWrap(true);
        promptLabel->setFixedWidth(336);
        QFont promptFont = promptLabel->font();
        promptFont.setPixelSize(12);
        promptLabel->setFont(promptFont);
        promptLabel->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                       .arg(Theme::color(ThemeColor::TextSecondary).name()));
        layout->addSpacing(12);
        layout->addWidget(promptLabel);
        layout->addSpacing(12);

        m_edit = new QLineEdit(this);
        m_edit->setText(initial);
        m_edit->setFixedHeight(36);
        m_edit->setStyleSheet(
            QStringLiteral("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 10px;"
                           " selection-background-color:%4; }"
                           "QLineEdit:focus { border-color:%4; }")
                .arg(Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextPrimary).name(),
                     Theme::color(ThemeColor::BorderColor).name(),
                     Theme::color(ThemeColor::AccentColor).name()));
        QFont editFont = m_edit->font();
        editFont.setPixelSize(14);
        m_edit->setFont(editFont);
        layout->addWidget(m_edit);

        layout->addSpacing(20);

        auto *buttons = new QHBoxLayout;
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(8);
        buttons->addStretch(1);

        auto *cancel = dialog_parts::makeFlatButton(this, QStringLiteral("取消"));
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        buttons->addWidget(cancel);

        auto *confirm = dialog_parts::makePrimaryButton(this, confirmText, false);
        confirm->setDefault(true);
        connect(confirm, &QPushButton::clicked, this, [this]() {
            if (!m_edit->text().trimmed().isEmpty()) {
                accept();
            }
        });
        connect(m_edit, &QLineEdit::returnPressed, confirm, &QPushButton::click);
        connect(m_edit, &QLineEdit::textChanged, confirm, [confirm](const QString &text) {
            confirm->setEnabled(!text.trimmed().isEmpty());
        });
        confirm->setEnabled(!initial.trimmed().isEmpty());
        buttons->addWidget(confirm);
        layout->addLayout(buttons);

        dialog_parts::finishDialog(this);
        m_edit->selectAll();
        m_edit->setFocus();
    }

    QString text() const { return m_edit->text().trimmed(); }

    /// 弹窗并写回 `value`；取消或留空返回 false。
    static bool ask(QWidget *parent, const QString &title, const QString &prompt,
                    QString *value, const QString &confirmText = QStringLiteral("确定"))
    {
        if (value == nullptr) {
            return false;
        }
        TextInputDialog dialog(title, prompt, *value, confirmText, parent);
        if (dialog.exec() != QDialog::Accepted) {
            return false;
        }
        *value = dialog.text();
        return !value->isEmpty();
    }

protected:
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
    {
        // 暗色主题下新窗口上屏第一帧的白闪（与 ConfirmDialog 同一处修复）。
        if (type == QByteArrayLiteral("windows_generic_MSG")
            && eraseWindowBackgroundWithTheme(message, result)) {
            return true;
        }
        return QDialog::nativeEvent(type, message, result);
    }

private:
    QLineEdit *m_edit = nullptr;
};

} // namespace jiwei
