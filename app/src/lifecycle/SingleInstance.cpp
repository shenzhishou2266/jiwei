#include "lifecycle/SingleInstance.h"

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QVariant>

#include <string>

namespace jiwei::lifecycle
{

namespace
{
SingleInstance *g_current = nullptr;

void attachSocket(QLocalSocket *socket, SingleInstance *instance)
{
    QObject::connect(socket, &QLocalSocket::readyRead, instance, [socket, instance]() {
        QByteArray buffer = socket->property("jiweiBuffer").toByteArray();
        buffer.append(socket->readAll());
        int newline = buffer.indexOf('\n');
        while (newline >= 0) {
            const QByteArray payload = buffer.left(newline);
            buffer.remove(0, newline + 1);
            if (!payload.isEmpty()) {
                emit instance->activationReceived(payload);
            }
            socket->write("ok\n");
            socket->flush();
            newline = buffer.indexOf('\n');
        }
        socket->setProperty("jiweiBuffer", buffer);
    });
    QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
}
} // namespace

SingleInstance::SingleInstance(QString lockName, QObject *parent)
    : QObject(parent)
    , m_lockName(std::move(lockName))
    , m_server(new QLocalServer(this))
{
    // QLocalServer 在 Windows 上按「命名管道的多个实例」实现，单独 listen **不构成互斥**
    // （实测两个进程都能 listen 成功）。真正的锁用命名互斥量；QLocalServer 只负责传消息。
    const std::wstring mutexName = L"Local\\" + m_lockName.toStdWString();
    m_mutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    connect(m_server, &QLocalServer::newConnection, this, &SingleInstance::onNewConnection);
}

SingleInstance::~SingleInstance()
{
    if (g_current == this) {
        g_current = nullptr;
    }
    if (m_server != nullptr && m_server->isListening()) {
        m_server->close();
    }
    if (m_mutex != nullptr) {
        ReleaseMutex(static_cast<HANDLE>(m_mutex));
        CloseHandle(static_cast<HANDLE>(m_mutex));
        m_mutex = nullptr;
    }
}

SingleInstance::AcquireResult SingleInstance::acquire()
{
    if (m_mutex == nullptr) {
        return AcquireResult::Failed;
    }
    const DWORD wait = WaitForSingleObject(static_cast<HANDLE>(m_mutex), 0);
    if (wait == WAIT_TIMEOUT) {
        return AcquireResult::Secondary;
    }
    // WAIT_OBJECT_0 / WAIT_ABANDONED（上一个进程崩溃）：都成为主实例。
    if (!m_server->listen(m_lockName)) {
        // 管道残留（上一进程被强杀）：清掉再试一次。
        QLocalServer::removeServer(m_lockName);
        if (!m_server->listen(m_lockName)) {
            return AcquireResult::Failed;
        }
    }
    return AcquireResult::Primary;
}

bool SingleInstance::sendActivation(const QByteArray &payload, int timeoutMs)
{
    return sendToExisting(m_lockName, payload, timeoutMs);
}

bool SingleInstance::sendToExisting(const QString &lockName, const QByteArray &payload,
                                    int timeoutMs, QString *error)
{
    QLocalSocket socket;
    socket.connectToServer(lockName);
    if (!socket.waitForConnected(timeoutMs)) {
        if (error != nullptr) {
            *error = socket.errorString();
        }
        return false;
    }
    QByteArray message = payload;
    if (!message.endsWith('\n')) {
        message.append('\n');
    }
    socket.write(message);
    if (!socket.waitForBytesWritten(timeoutMs)) {
        if (error != nullptr) {
            *error = socket.errorString();
        }
        return false;
    }
    if (!socket.waitForReadyRead(timeoutMs)) {
        if (error != nullptr) {
            *error = socket.errorString();
        }
        return false;
    }
    const QByteArray ack = socket.readAll().trimmed();
    socket.disconnectFromServer();
    return ack.startsWith("ok");
}

QList<QByteArray> SingleInstance::takePending()
{
    const QList<QByteArray> pending = m_pending;
    m_pending.clear();
    return pending;
}

SingleInstance *SingleInstance::current()
{
    return g_current;
}

void SingleInstance::setCurrent(SingleInstance *instance)
{
    g_current = instance;
}

void SingleInstance::onNewConnection()
{
    while (m_server->hasPendingConnections()) {
        QLocalSocket *socket = m_server->nextPendingConnection();
        if (socket == nullptr) {
            continue;
        }
        socket->setProperty("jiweiBuffer", QByteArray());
        attachSocket(socket, this);
    }
}

} // namespace jiwei::lifecycle
