#include "lifecycle/ClosePolicy.h"

namespace jiwei::lifecycle
{

bool shouldCreateTray(CloseBehavior behavior, bool autostartSession)
{
    return behavior == CloseBehavior::Tray || autostartSession;
}

CloseAction closeAction(CloseBehavior behavior)
{
    return behavior == CloseBehavior::Exit ? CloseAction::ExitProcess : CloseAction::HideToTray;
}

bool shouldShowTrayHint(CloseBehavior behavior, bool trayHintShown, bool probeInvocation)
{
    return behavior == CloseBehavior::Tray && !trayHintShown && !probeInvocation;
}

} // namespace jiwei::lifecycle
