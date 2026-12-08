#include "dictation/ModelVerify.h"

#include "dictation/ModelStore.h"

#include <QFileInfo>

namespace jiwei
{
namespace dictation
{

bool VerifyResult::ok() const
{
    if (cancelled) {
        return false;
    }
    for (const VerifyFileResult &file : files) {
        if (!file.ok) {
            return false;
        }
    }
    return true;
}

QString VerifyResult::firstError() const
{
    for (const VerifyFileResult &file : files) {
        if (!file.ok) {
            return file.error;
        }
    }
    return QString();
}

VerifyResult verifyFiles(const QVector<VerifyTarget> &targets, const std::atomic_bool *cancel)
{
    VerifyResult result;
    result.files.reserve(targets.size());

    for (const VerifyTarget &target : targets) {
        if (cancel != nullptr && cancel->load()) {
            result.cancelled = true;
            return result;
        }

        VerifyFileResult file;
        file.name = target.name;
        file.path = target.path;

        const QFileInfo info(target.path);
        if (!info.isFile()) {
            file.error = QStringLiteral("模型文件缺失：%1").arg(target.name);
            result.files.append(file);
            continue;
        }
        if (target.expectedBytes > 0 && info.size() != target.expectedBytes) {
            file.error = QStringLiteral("模型文件不完整：%1（%2 / %3 字节）")
                             .arg(target.name)
                             .arg(info.size())
                             .arg(target.expectedBytes);
            result.files.append(file);
            continue;
        }
        if (!target.expectedSha256.isEmpty()) {
            QString hashError;
            const QString actual = sha256OfFile(target.path, &hashError, cancel);
            if (cancel != nullptr && cancel->load()) {
                result.cancelled = true;
                return result;
            }
            if (actual.isEmpty()) {
                file.error = hashError.isEmpty()
                                 ? QStringLiteral("模型文件读不出来：%1").arg(target.name)
                                 : hashError;
                result.files.append(file);
                continue;
            }
            if (actual.compare(target.expectedSha256, Qt::CaseInsensitive) != 0) {
                file.error = QStringLiteral("模型文件校验失败：%1").arg(target.name);
                result.files.append(file);
                continue;
            }
        }

        file.ok = true;
        result.files.append(file);
    }

    return result;
}

} // namespace dictation
} // namespace jiwei
