#include "window_frame.h"

#include <QWidget>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace jiwei
{

void applyFrameSize(QWidget *window, int frameWidth, int frameHeight)
{
    if (window == nullptr) {
        return;
    }
    const int border = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
    const int caption = GetSystemMetrics(SM_CYCAPTION);
    // 下界只为兜住"系统度量取回来是怪值"这种极端情形，正常路径不会碰到
    const int clientWidth = qMax(320, frameWidth - 2 * border);
    const int clientHeight = qMax(240, frameHeight - caption - 2 * border);
    window->resize(clientWidth, clientHeight);
}

} // namespace jiwei
