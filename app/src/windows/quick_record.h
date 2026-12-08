// 计时页/番茄钟页的 Enter 快速记录入口：计时器页 / 番茄钟页的
// PreviewKeyDown —— 页面内任意位置按 Enter 打开快速记录窗（写入当前目标或全局目标）。
#pragma once

#include <QEvent>
#include <QKeyEvent>
#include <QObject>
#include <QWidget>

#include "appcontext.h"
#include "windows/QuickTimelineInputWindow.h"

#include <functional>

namespace jiwei
{

class QuickRecordFilter : public QObject
{
public:
    QuickRecordFilter(const AppContext &context, std::function<QString()> goalIdProvider,
                      QObject *parent)
        : QObject(parent)
        , m_context(context)
        , m_provider(std::move(goalIdProvider))
    {
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::KeyPress) {
            auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
                // 无目标 → 全局目标（当前目标 ?? 全局目标）
                const QString goalId =
                    m_provider().isEmpty() ? QStringLiteral("global-goal") : m_provider();
                auto *window = new QuickTimelineInputWindow(m_context, goalId);
                window->setAttribute(Qt::WA_DeleteOnClose);
                window->show();
                window->raise();
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    const AppContext &m_context;
    std::function<QString()> m_provider;
};

// 安装到页面及其全部子控件（新建子控件不覆盖，页面控件均在构造期创建）。
inline void installQuickRecordHandler(QWidget *page, const AppContext &context,
                                      std::function<QString()> goalIdProvider)
{
    auto *filter = new QuickRecordFilter(context, std::move(goalIdProvider), page);
    page->installEventFilter(filter);
    const QList<QObject *> children = page->findChildren<QObject *>();
    for (QObject *child : children) {
        if (qobject_cast<QWidget *>(child) != nullptr) {
            child->installEventFilter(filter);
        }
    }
}

} // namespace jiwei
