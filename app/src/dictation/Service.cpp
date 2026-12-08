#include "dictation/Service.h"

#include "data/Settings.h"
#include "dictation/ModelCatalog.h"
#include "dictation/ModelDownloader.h"

#ifdef JIWEI_HAVE_SHERPA
#include "dictation/SherpaRecognizer.h"
#endif

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <memory>

namespace jiwei
{
namespace dictation
{

namespace
{

/// 模型根目录：只算一次。exe 同级可写就用便携落点，装在 Program Files 时回落用户目录。
QString modelsRootForApp()
{
    static const QString root = []() {
        const QString exeDir = QCoreApplication::applicationDirPath();
        const QString exeModels = QDir(exeDir).filePath(QStringLiteral("models"));
        // 能建/能写就用便携落点；装在 Program Files 时回落用户目录。
        const bool exeWritable = QDir().mkpath(exeModels) && QFileInfo(exeModels).isWritable();
        const QString localAppData =
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        return modelsRoot(exeDir, localAppData, exeWritable);
    }();
    return root;
}

} // namespace

ModelPaths Service::modelPathsForApp()
{
    return modelPathsForApp(spec());
}

ModelPaths Service::modelPathsForApp(const ModelSpec &spec)
{
    // 模型根不随 spec 变；具体模型的路径按传入的 spec 拼。
    return modelPaths(modelsRootForApp(), spec);
}

ModelState Service::modelState()
{
    return modelState(spec());
}

ModelState Service::modelState(const ModelSpec &spec)
{
    return inspect(modelPathsForApp(spec), spec, false, nullptr);
}

const ModelSpec &Service::spec()
{
    // 用户在设置页选过就按 id 找；找不到（旧 id / 模型已删）退回目录默认项。
    // 选择本身只是 settings.json 里的一个字符串，目录仍由 ModelCatalog 回答。
    const QString selected = Settings::instance().asrModelId();
    if (!selected.isEmpty()) {
        if (const ModelSpec *spec = modelById(selected);
            spec != nullptr && spec->kind == ModelKind::Asr) {
            return *spec;
        }
    }
    return defaultAsrModel();
}

DictationEngine *Service::engine()
{
    // 故意**不析构**：函数局部静态的 QObject 会在 QCoreApplication 之后才拆，QThread 那时
    // 已经不该再被碰。进程退出时由系统回收；会话/采集是窗口级的，早就收干净了。
    static DictationEngine *instance = nullptr;
    if (instance == nullptr) {
        RecognizerFactory factory;
#ifdef JIWEI_HAVE_SHERPA
        factory = [](const ModelSpec &spec) -> std::unique_ptr<Recognizer> {
            if (spec.runtime == ModelRuntime::SherpaOnnx) {
                return std::make_unique<SherpaRecognizer>();
            }
            return nullptr; // 新运行时在这里加一支；目录/下载/界面不用动
        };
#endif
        instance = new DictationEngine(factory);
        instance->setModel(modelPathsForApp(), spec(), modelState());
        // 驻留策略（ADR-0093）：最后一次识别后 90 秒；最后一个听写窗口关掉时立刻卸
        // （窗口的 retain/release 在引擎里）。按下听写按钮就先预取，重载与说话重叠。
        instance->setIdleTimeout(DictationEngine::kDefaultIdleTimeoutMs);
    }
    return instance;
}

void Service::reloadModel()
{
    engine()->setModel(modelPathsForApp(), spec(), modelState());
    notifier()->notifyModelChanged();
}

ServiceNotifier *Service::notifier()
{
    // 与 engine() 同一条理由：不交给窗口/页面做 owner，进程退出时由系统回收。
    static ServiceNotifier *instance = new ServiceNotifier;
    return instance;
}

ModelDownloader *Service::downloader()
{
    // 应用级而不是页面级：设置页被重建 / 销毁时，下载中的模型不该被一起取消。
    static ModelDownloader *instance = []() {
        auto *downloader = new ModelDownloader;
        // 装好就立刻交给引擎、广播给窗口——不依赖"设置页还开着"（页面只是订阅者）。
        QObject::connect(downloader, &ModelDownloader::finished, downloader,
                         []() { reloadModel(); });
        return downloader;
    }();
    return instance;
}

} // namespace dictation
} // namespace jiwei
