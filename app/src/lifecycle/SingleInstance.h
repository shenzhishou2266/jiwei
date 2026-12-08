// 单实例的命名管道宿主（ADR-0146）：QLocalServer / QLocalSocket。
//
// 作用域是同一个 `settings.json` 路径（锁名由 `SingleInstanceArgs` 算）。第一个进程
// listen；第二个进程 connect 并把激活消息交过去，然后退出。崩溃 / 强杀后命名管道随进程消失。
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QLocalServer;
class QLocalSocket;

namespace jiwei::lifecycle
{

class SingleInstance : public QObject
{
    Q_OBJECT

public:
    enum class AcquireResult
    {
        Primary,
        Secondary,
        Failed,
    };

    explicit SingleInstance(QString lockName, QObject *parent = nullptr);
    ~SingleInstance() override;

    /// 先 listen；失败时 connect 一次（已有实例），连不上再清残留监听并重试一次。
    AcquireResult acquire();

    /// 作为第二个进程把消息交给已有实例，等 ack 最多 timeoutMs。
    bool sendActivation(const QByteArray &payload, int timeoutMs = 1500);

    /// 不建对象的一次性交棒（e2e / 探针用）。
    static bool sendToExisting(const QString &lockName, const QByteArray &payload,
                               int timeoutMs = 1500, QString *error = nullptr);

    /// 主实例在窗口建好之前收到的消息先排队，建好后取走。
    QList<QByteArray> takePending();

    /// 进程内当前主实例（探针 host 用）。
    static SingleInstance *current();
    static void setCurrent(SingleInstance *instance);

signals:
    void activationReceived(const QByteArray &payload);

private:
    void onNewConnection();

    QString m_lockName;
    QLocalServer *m_server = nullptr;
    void *m_mutex = nullptr;
    QList<QByteArray> m_pending;
};

} // namespace jiwei::lifecycle
