// 窗口与截图组的按窗口入口：一行一个窗口类型（由 ProbeShow.cpp 按 --show <target> 分发）。
#pragma once

class QWidget;

namespace jiwei
{
namespace probes
{

struct RunContext;

struct ShowState
{
    QWidget *shown = nullptr;
};

int runShowDetail(RunContext &ctx, int showArg, ShowState &state);
int runShowAddGoal(RunContext &ctx, int showArg, ShowState &state);
int runShowTimeline(RunContext &ctx, int showArg, ShowState &state);
int runShowBoard(RunContext &ctx, int showArg, ShowState &state);
int runShowQuick(RunContext &ctx, int showArg, ShowState &state);
int runShowVideo(RunContext &ctx, int showArg, ShowState &state);
int runShowReport(RunContext &ctx, int showArg, ShowState &state);
int runShowViewer(RunContext &ctx, int showArg, ShowState &state);
int runShowWidget(RunContext &ctx, int showArg, ShowState &state);

} // namespace probes
} // namespace jiwei