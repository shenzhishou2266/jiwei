#include "data/BoardStore.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

#include <cstring>
#include <utility>

namespace jiwei
{

namespace
{

// 板文件由 QJsonDocument::toJson(Indented) 写出：根字段是 4 个空格缩进。
// 只比较 UpdatedAt 的**数值 token**，其余字节必须逐字相同；格式不符就返回 false
// （宁可多写一次，也不要把内容变化误判成 no-op）。
bool sameBytesExceptUpdatedAt(const QByteArray &existing, const QByteArray &fresh)
{
    if (existing == fresh) {
        return true;
    }
    static const QByteArray marker("\n    \"UpdatedAt\": ");
    const qsizetype existingKey = existing.indexOf(marker);
    const qsizetype freshKey = fresh.indexOf(marker);
    if (existingKey < 0 || freshKey < 0) {
        return false;
    }
    const qsizetype existingValue = existingKey + marker.size();
    const qsizetype freshValue = freshKey + marker.size();
    const auto numberEnd = [](const QByteArray &bytes, qsizetype start) {
        qsizetype end = start;
        while (end < bytes.size()) {
            const char c = bytes.at(end);
            if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e'
                || c == 'E') {
                ++end;
            } else {
                break;
            }
        }
        return end;
    };
    const qsizetype existingEnd = numberEnd(existing, existingValue);
    const qsizetype freshEnd = numberEnd(fresh, freshValue);
    if (existingEnd == existingValue || freshEnd == freshValue) {
        return false;
    }
    if (existingValue != freshValue) {
        return false;
    }
    const qsizetype existingSuffix = existing.size() - existingEnd;
    const qsizetype freshSuffix = fresh.size() - freshEnd;
    if (existingSuffix != freshSuffix) {
        return false;
    }
    if (std::memcmp(existing.constData(), fresh.constData(), size_t(existingValue)) != 0) {
        return false;
    }
    return std::memcmp(existing.constData() + existingEnd, fresh.constData() + freshEnd,
                       size_t(existingSuffix))
        == 0;
}

} // namespace

BoardStore::BoardStore(QString dataPath)
    : m_dataPath(std::move(dataPath))
{
}

QString BoardStore::directory() const
{
    if (m_dataPath.isEmpty()) {
        return QString();
    }
    return QDir(m_dataPath).filePath(QStringLiteral("boards"));
}

QString BoardStore::filePath(const QString &goalId) const
{
    if (m_dataPath.isEmpty() || !isSafeGoalId(goalId)) {
        return QString();
    }
    return QDir(directory()).filePath(goalId + QStringLiteral(".json"));
}

bool BoardStore::isSafeGoalId(const QString &goalId)
{
    if (goalId.isEmpty() || goalId == QLatin1String(".") || goalId == QLatin1String("..")) {
        return false;
    }
    if (goalId.contains(QLatin1String(".."))) {
        return false;
    }
    for (const QChar character : goalId) {
        if (character.isLetterOrNumber() || character == QLatin1Char('_')
            || character == QLatin1Char('-') || character == QLatin1Char('.')) {
            continue;
        }
        return false;
    }
    return true;
}

BoardLoadResult BoardStore::load(const QString &goalId) const
{
    BoardLoadResult result;
    result.document.goalId = goalId;
    if (m_dataPath.isEmpty()) {
        result.ok = false;
        result.error = QStringLiteral("数据目录为空，读不了分析板");
        return result;
    }
    if (!isSafeGoalId(goalId)) {
        result.ok = false;
        result.error = QStringLiteral("目标 id 不能用作板文件名: %1").arg(goalId);
        return result;
    }

    const QString path = filePath(goalId);
    if (!QFile::exists(path)) {
        return result; // 第一次打开：空白板，不是错误
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.ok = false;
        result.error = QStringLiteral("读取分析板失败: %1").arg(file.errorString());
        return result;
    }
    QJsonParseError parseError;
    const QJsonDocument json = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        result.ok = false;
        result.error = QStringLiteral("解析分析板失败: %1").arg(parseError.errorString());
        return result;
    }
    if (!json.isObject()) {
        result.ok = false;
        result.error = QStringLiteral("分析板文件不是一个对象");
        return result;
    }

    QString modelError;
    BoardDocument document = BoardDocument::fromJson(json.object(), &modelError);
    if (!modelError.isEmpty()) {
        result.ok = false;
        result.error = modelError;
        return result;
    }
    if (!document.goalId.isEmpty() && document.goalId != goalId) {
        result.ok = false;
        result.error = QStringLiteral("板文件的 GoalId（%1）与目标（%2）不一致")
                           .arg(document.goalId, goalId);
        return result;
    }
    document.goalId = goalId;
    result.found = true;
    result.document = document;
    return result;
}

bool BoardStore::save(BoardDocument &document, QString *error) const
{
    m_lastSaveStats = BoardSaveStats{};
    struct SaveTimer
    {
        QElapsedTimer timer;
        BoardSaveStats *stats = nullptr;
        SaveTimer(BoardSaveStats *target)
            : stats(target)
        {
            timer.start();
        }
        ~SaveTimer() { stats->totalMicros = timer.nsecsElapsed() / 1000; }
    } saveTimer(&m_lastSaveStats);

    if (m_dataPath.isEmpty()) {
        if (error != nullptr) *error = QStringLiteral("数据目录为空，存不了分析板");
        return false;
    }
    if (!isSafeGoalId(document.goalId)) {
        if (error != nullptr) {
            *error = QStringLiteral("目标 id 不能用作板文件名: %1").arg(document.goalId);
        }
        return false;
    }

    const QString directoryPath = directory();
    if (!QDir().mkpath(directoryPath)) {
        if (error != nullptr) *error = QStringLiteral("创建分析板目录失败: %1").arg(directoryPath);
        return false;
    }

    const QString path = filePath(document.goalId);
    const auto serialize = [this, &document]() {
        QElapsedTimer timer;
        timer.start();
        const QByteArray bytes = QJsonDocument(document.toJson()).toJson(QJsonDocument::Indented);
        m_lastSaveStats.serializeMicros += timer.nsecsElapsed() / 1000;
        ++m_lastSaveStats.serializations;
        return bytes;
    };

    // 候选 14：先把 updatedAt 推到现在，再只序列化一次；no-op 比较与写盘共用这份
    // 字节。比较时忽略 UpdatedAt 的数值（其余字节逐字相同）——否则“内容没变、
    // 只是时钟走过一秒”会被当成变化，既白写也把 .bak 滚掉。
    const qint64 previousUpdatedAt = document.updatedAt;
    document.updatedAt = QDateTime::currentSecsSinceEpoch();
    const QByteArray currentBytes = serialize();
    m_lastSaveStats.bytes = currentBytes.size();
    QFile current(path);
    if (current.open(QIODevice::ReadOnly)) {
        const QByteArray existing = current.readAll();
        current.close();
        if (sameBytesExceptUpdatedAt(existing, currentBytes)) {
            document.updatedAt = previousUpdatedAt;
            ++m_lastSaveStats.noops;
            if (error != nullptr) error->clear();
            return true;
        }
    }

    // 上一版留一份 .bak：写坏了还能人工救回来。备份失败不阻止本次保存。
    if (QFile::exists(path)) {
        const QString backup = path + QStringLiteral(".bak");
        QFile::remove(backup);
        QFile::copy(path, backup);
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr) *error = QStringLiteral("打开分析板文件失败: %1").arg(file.errorString());
        return false;
    }
    if (file.write(currentBytes) < 0) {
        if (error != nullptr) *error = QStringLiteral("写分析板失败: %1").arg(file.errorString());
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error != nullptr) *error = QStringLiteral("保存分析板失败: %1").arg(file.errorString());
        return false;
    }
    ++m_lastSaveStats.writes;
    if (error != nullptr) error->clear();
    return true;
}

bool BoardStore::remove(const QString &goalId, QString *error) const
{
    if (m_dataPath.isEmpty()) {
        if (error != nullptr) *error = QStringLiteral("数据目录为空，删不了分析板");
        return false;
    }
    if (!isSafeGoalId(goalId)) {
        if (error != nullptr) {
            *error = QStringLiteral("目标 id 不能用作板文件名: %1").arg(goalId);
        }
        return false;
    }
    const QString path = filePath(goalId);
    const QString backup = path + QStringLiteral(".bak");
    for (const QString &target : {path, backup}) {
        if (QFile::exists(target) && !QFile::remove(target)) {
            if (error != nullptr) *error = QStringLiteral("删除分析板失败: %1").arg(target);
            return false;
        }
    }
    if (error != nullptr) error->clear();
    return true;
}

} // namespace jiwei
