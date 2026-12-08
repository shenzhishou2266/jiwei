// `AppContext` 的析构与播放模型的停机：媒体缓存/播放模型要完整类型（`windows/MediaCaches.h`
// 带 QtGui、`windows/MediaPlayback.h` 带 QObject），而 `appcontext.h` 也被不链 QtGui 的数据层
// 源文件包含（`jiwei_goal_repository`）。头文件只留前置声明与指针，真正的 delete 放在这里——
// 数据层因此不必为"配置上下文"拖进一个 GUI。
//
// `AppContext::load()` 单独放在 `appcontext_load.cpp`：它引用 Watcher/Settings/StatsRepository，
// 只链 `jiwei_goal_repository` 的测试（GoalRowsBatchTest）不该因为"用一下 AppContext 析构"
// 就把整条启动装配链路拖进链接。需要 load 的测试本来就链了 `jiwei_data`。
#include "appcontext.h"

#include "windows/MediaCaches.h"
#include "windows/MediaPlayback.h"

namespace jiwei
{

AppContext::~AppContext()
{
    // 先停播放器（清 source、摘画面出口），再拆缓存：播放器不得持有缓存指针（决定票 07），
    // 但后端的宿主控件可能指着缓存解出来的东西，先停更稳。
    delete playback;
    playback = nullptr;
    // 闹钟仓库订阅了 watcher 的信号：先删仓库，再拆监视器，避免悬空订阅。
    delete alarms;
    alarms = nullptr;
    delete watcher;
    delete mediaCaches;
    // 报表读接缝订阅了 stats 的 changed：先删 adapter，再删仓库。
    delete reportReader;
    reportReader = nullptr;
    delete stats;
    delete goals;
}

void AppContext::stopPlayback() const
{
    if (playback != nullptr) {
        playback->stop();
    }
}

} // namespace jiwei
