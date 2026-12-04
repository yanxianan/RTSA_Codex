#pragma once

#include "core/SpectrumFrame.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rtsa {

// Single calibration entry linking an RF frequency to its amplitude correction:
//   calibrated_dBm = uncalibrated_dBFS + correctionDb + externalAttenuationDb
struct CalibrationPoint {
    double frequencyHz = 0.0;
    double correctionDb = 0.0;
    double measuredDbfs = 0.0;
    double referenceDbm = -20.0;
    bool hasTraceability = false;
};

// Piece-wise linear frequency-response calibration table with CSV persistence.
// Pure C++17 (no Qt dependency) so it works identically in rtsa_core, CLI tools,
// unit tests, and ARM64 PetaLinux builds.
class CalibrationTable final {
public:
    void clear() noexcept;
    bool empty() const noexcept { return points_.empty(); }
    std::size_t size() const noexcept { return points_.size(); }
    const std::vector<CalibrationPoint>& points() const noexcept { return points_; }

    const std::string& createdAt() const noexcept { return createdAt_; }
    void setCreatedAt(std::string value) { createdAt_ = std::move(value); }

    const std::string& notes() const noexcept { return notes_; }
    void setNotes(std::string value) { notes_ = std::move(value); }

    // Replaces all entries, dropping non-finite rows, sorting by frequencyHz,
    // and deduplicating points within 1 Hz (keeping the later entry).
    void setPoints(std::vector<CalibrationPoint> points);

    // Inserts or updates a calibration point (matches existing points within 1 Hz).
    void upsertPoint(const CalibrationPoint& point);

    // Removes the entry at index. Returns false if out of range.
    bool removePoint(std::size_t index);

    // Evaluates correction in dB at frequencyHz via piecewise-linear interpolation
    // with flat endpoint clamping outside [minFreq, maxFreq]. Returns 0 when empty.
    double evaluateCorrectionDb(double frequencyHz) const noexcept;

    // True when empty, single-point, or all points agree within 1e-4 dB
    // (allows O(1) header-offset-only application on int16 logBins).
    bool isFlat() const noexcept;
    double flatCorrectionDb() const noexcept;

    // CSV serialization/deserialization. Supports both full 4-column exports
    // (frequency_hz,correction_db,measured_dbfs,reference_dbm) and minimal
    // user-authored 2-column tables (frequency_hz|frequency_mhz|frequency_ghz,
    // correction_db) with optional '#' metadata/comment lines.
    bool loadFromCsvString(const std::string& content, std::string& errorMessage);
    bool loadFromCsvFile(const std::string& path, std::string& errorMessage);
    std::string toCsvString() const;
    bool saveToCsvFile(const std::string& path, std::string& errorMessage) const;

private:
    std::vector<CalibrationPoint> points_;
    std::string createdAt_;
    std::string notes_;
};

struct AmplitudeCalibrationConfig {
    bool enabled = false;
    AmplitudeUnit displayUnit = AmplitudeUnit::Dbfs;
    // External fixed attenuator / path loss compensation in dB (positive adds dB).
    double externalAttenuationDb = 0.0;
    CalibrationTable table;

    bool isActive() const noexcept
    {
        return enabled
            || displayUnit != AmplitudeUnit::Dbfs
            || std::abs(externalAttenuationDb) > 1.0e-6;
    }

    bool isCalibrated() const noexcept
    {
        return enabled && !table.empty();
    }

    double totalCorrectionDb(const double frequencyHz) const noexcept
    {
        double total = std::isfinite(externalAttenuationDb) ? externalAttenuationDb : 0.0;
        if (enabled && !table.empty()) {
            total += table.evaluateCorrectionDb(frequencyHz);
        }
        return total;
    }
};

} // namespace rtsa
