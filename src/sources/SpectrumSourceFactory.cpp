#include "sources/SpectrumSourceFactory.h"

#include "core/FrameDumpReader.h"
#include "sources/DmaSpectrumSource.h"
#include "sources/ReplaySpectrumSource.h"
#include "sources/SimulatedSpectrumSource.h"

namespace rtsa {

bool parseSpectrumSourceKind(const QString& token,
                             SpectrumSourceKind& kind,
                             QString& errorMessage)
{
    const QString normalized = token.trimmed().toLower();
    if (normalized == QStringLiteral("simulated")) {
        kind = SpectrumSourceKind::Simulated;
        errorMessage.clear();
        return true;
    }
    if (normalized == QStringLiteral("dma")) {
        kind = SpectrumSourceKind::Dma;
        errorMessage.clear();
        return true;
    }
    if (normalized == QStringLiteral("replay")) {
        kind = SpectrumSourceKind::Replay;
        errorMessage.clear();
        return true;
    }

    errorMessage = QStringLiteral(
        "未知数据源“%1”；可选值为 simulated、dma 或 replay。").arg(token);
    return false;
}

QString spectrumSourceKindToken(const SpectrumSourceKind kind)
{
    switch (kind) {
    case SpectrumSourceKind::Dma:
        return QStringLiteral("dma");
    case SpectrumSourceKind::Replay:
        return QStringLiteral("replay");
    case SpectrumSourceKind::Simulated:
    default:
        return QStringLiteral("simulated");
    }
}

SourceCreationResult createSpectrumSource(const SpectrumSourceKind kind,
                                          const QString& replayPath)
{
    switch (kind) {
    case SpectrumSourceKind::Simulated:
        return SourceCreationResult { std::make_unique<SimulatedSpectrumSource>(), {} };
    case SpectrumSourceKind::Dma:
        return SourceCreationResult { std::make_unique<DmaSpectrumSource>(), {} };
    case SpectrumSourceKind::Replay: {
        if (replayPath.trimmed().isEmpty()) {
            return SourceCreationResult {
                {},
                QStringLiteral("回放数据源需要指定 dump 文件路径（--replay-file）。") };
        }
        SpectrumMetadata metadata;
        std::size_t frameCount = 0U;
        std::string error;
        if (!probeFrameDump(replayPath.toStdString(), metadata, frameCount, error)) {
            return SourceCreationResult {
                {},
                QStringLiteral("回放文件不可用：%1")
                    .arg(QString::fromStdString(error)) };
        }
        auto source = std::make_unique<ReplaySpectrumSource>();
        source->setSourcePath(replayPath);
        return SourceCreationResult { std::move(source), {} };
    }
    default:
        return SourceCreationResult { {}, QStringLiteral("不受支持的数据源类型。") };
    }
}

} // namespace rtsa
