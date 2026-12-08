// 应用图标：exe 图标（app.rc 的 `1 ICON resources/icon/jiwei.ico`）的全部帧。
// 启动（QApplication::setWindowIcon）与探针（--diagnose 核对）共用。
#pragma once

#include <QIcon>

namespace jiwei
{

QIcon appWindowIcon();

} // namespace jiwei
