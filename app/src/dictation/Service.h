// 应用级听写服务（票 06）：一个进程一份引擎，窗口只拿指针。
//
// 模型位置由 `ModelStore` 解析（exe 同级 `models/`，不可写回落 `%LOCALAPPDATA%`）；
// 真后端是 sherpa-onnx（构建时找到预编译库才编进来）。模型不在时引擎状态是 Missing，
// 界面把听写按钮灰掉，按 02 的"缺模型"处理。
//
// 这里还放着两件"全应用一份"的东西：
//   - `notifier()`：模型重新装载后广播一声，已经开着的窗口据此把听写按钮刷新过来；
//   - `downloader()`：模型下载器。它和引擎一样是应用级的：页面被重建 / 销毁时，
//     几百 MB 到 1 GB 的下载不该跟着页面一起被掐掉。
#pragma once

#include "dictation/Engine.h"
#include "dictation/ModelStore.h"

#include <QObject>

namespace jiwei
{
namespace dictation
{

class ModelDownloader;

/// 模型状态广播口（进程内一份）。
///
/// 没有把 `Service` 本身做成 QObject 单例：窗口只用它的几个静态函数，多一个实例语义
/// （谁拥有、何时析构）反而更难说清；这里只把"要广播"这一件事单独拿出来。
class ServiceNotifier : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    /// 广播一次（由 `Service::reloadModel()` 调用）。
    void notifyModelChanged() { emit modelChanged(); }

signals:
    /// 模型已经重新装载（下载完成 / 手动重试成功）：窗口据此刷新听写按钮。
    void modelChanged();
};

class Service
{
public:
    /// 应用级单实例（第一次调用时创建；必须在 QCoreApplication 之后）。
    static DictationEngine *engine();

    /// 当前模型状态（每次问都重新看盘：下载完成后不必重启）。
    static ModelState modelState();
    /// 目录里任意一条模型的状态（设置页的模型列表按 `models()` 逐条问）。
    static ModelState modelState(const ModelSpec &spec);

    /// 本机的模型落点（exe 同级 models/，不可写回落 LOCALAPPDATA）。
    static ModelPaths modelPathsForApp();
    /// 目录里任意一条模型的落点。
    static ModelPaths modelPathsForApp(const ModelSpec &spec);

    static const ModelSpec &spec();

    /// 模型文件变了：把最新路径与状态交给引擎，并广播 `modelChanged`。
    ///
    /// 引擎已经装载着旧模型时不重建 worker——同一模型的路径不会变，重新下载只可能发生在
    /// 从未装载成功（缺/坏）的那一档，那时 worker 还没建。
    static void reloadModel();

    /// 订阅模型变化（`ServiceNotifier::modelChanged`）。故意不析构，理由同 `engine()`。
    static ServiceNotifier *notifier();

    /// 应用级下载器。故意不析构，理由同 `engine()`。
    static ModelDownloader *downloader();
};

} // namespace dictation
} // namespace jiwei
