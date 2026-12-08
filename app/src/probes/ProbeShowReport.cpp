#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowReport(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    QWidget *&shown = state.shown;
        if (args.at(showArg + 1) == QStringLiteral("report")) {
            shown = new jiwei::ReportWindow(*context->reportReader);
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
