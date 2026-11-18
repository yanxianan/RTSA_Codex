#pragma once

#include "sources/ISpectrumSource.h"

#include <QString>

#include <cstdint>
#include <memory>

namespace rtsa {

enum class SpectrumSourceKind : std::uint8_t {
    Simulated,
    Dma,
    Replay
};

struct SourceCreationResult {
    std::unique_ptr<ISpectrumSource> source;
    QString errorMessage;
};

bool parseSpectrumSourceKind(const QString& token,
                             SpectrumSourceKind& kind,
                             QString& errorMessage);
QString spectrumSourceKindToken(SpectrumSourceKind kind);
// replayPath is only used for SpectrumSourceKind::Replay; creation fails when
// the file cannot be opened or contains no decodable V1 frame.
SourceCreationResult createSpectrumSource(SpectrumSourceKind kind,
                                          const QString& replayPath = QString());

} // namespace rtsa
