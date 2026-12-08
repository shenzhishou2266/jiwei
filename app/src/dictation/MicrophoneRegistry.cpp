#include "dictation/MicrophoneRegistry.h"

namespace jiwei
{
namespace microphone
{

Registry &Registry::instance()
{
    static Registry registry;
    return registry;
}

Registry::Registry(QObject *parent)
    : QObject(parent)
{
}

bool Registry::claim(const void *owner, OwnerKind kind)
{
    if (owner == nullptr) {
        return false;
    }
    if (m_owner != nullptr && m_owner != owner) {
        return false;
    }
    const bool changed = (m_owner != owner) || (m_kind != kind);
    m_owner = owner;
    m_kind = kind;
    if (changed) {
        emit ownerChanged();
    }
    return true;
}

void Registry::release(const void *owner)
{
    if (owner == nullptr || m_owner != owner) {
        return;
    }
    m_owner = nullptr;
    m_kind = OwnerKind::None;
    emit ownerChanged();
}

} // namespace microphone
} // namespace jiwei
