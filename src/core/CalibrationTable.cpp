#include "core/CalibrationTable.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace rtsa {
namespace {

constexpr double kDuplicateFrequencyToleranceHz = 1.0;

std::string trim(const std::string& text)
{
    std::size_t begin = 0U;
    while (begin < text.size()
           && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    std::size_t end = text.size();
    while (end > begin
           && std::isspace(static_cast<unsigned char>(text[end - 1U])) != 0) {
        --end;
    }
    return text.substr(begin, end - begin);
}

std::string toLowerAscii(std::string text)
{
    for (char& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

std::vector<std::string> splitCsvLine(const std::string& line)
{
    std::vector<std::string> fields;
    std::size_t start = 0U;
    while (start <= line.size()) {
        const std::size_t comma = line.find(',', start);
        if (comma == std::string::npos) {
            fields.push_back(trim(line.substr(start)));
            break;
        }
        fields.push_back(trim(line.substr(start, comma - start)));
        start = comma + 1U;
    }
    return fields;
}

bool parseDoubleStrict(const std::string& token, double& out) noexcept
{
    if (token.empty()) {
        return false;
    }
    char* endPtr = nullptr;
    const double val = std::strtod(token.c_str(), &endPtr);
    if (endPtr == token.c_str() || *endPtr != '\0' || !std::isfinite(val)) {
        return false;
    }
    out = val;
    return true;
}

} // namespace

void CalibrationTable::clear() noexcept
{
    points_.clear();
    createdAt_.clear();
    notes_.clear();
}

void CalibrationTable::setPoints(std::vector<CalibrationPoint> points)
{
    std::vector<CalibrationPoint> filtered;
    filtered.reserve(points.size());
    for (const CalibrationPoint& pt : points) {
        if (!std::isfinite(pt.frequencyHz) || pt.frequencyHz < 0.0
            || !std::isfinite(pt.correctionDb)) {
            continue;
        }
        CalibrationPoint clean = pt;
        if (!std::isfinite(clean.measuredDbfs) || !std::isfinite(clean.referenceDbm)) {
            clean.hasTraceability = false;
            clean.measuredDbfs = 0.0;
            clean.referenceDbm = -20.0;
        }
        filtered.push_back(clean);
    }

    std::stable_sort(filtered.begin(), filtered.end(),
                     [](const CalibrationPoint& a, const CalibrationPoint& b) {
                         return a.frequencyHz < b.frequencyHz;
                     });

    points_.clear();
    points_.reserve(filtered.size());
    for (const CalibrationPoint& pt : filtered) {
        if (!points_.empty()
            && std::abs(pt.frequencyHz - points_.back().frequencyHz)
                <= kDuplicateFrequencyToleranceHz) {
            points_.back() = pt;
        } else {
            points_.push_back(pt);
        }
    }
}

void CalibrationTable::upsertPoint(const CalibrationPoint& point)
{
    if (!std::isfinite(point.frequencyHz) || point.frequencyHz < 0.0
        || !std::isfinite(point.correctionDb)) {
        return;
    }
    for (CalibrationPoint& existing : points_) {
        if (std::abs(existing.frequencyHz - point.frequencyHz)
            <= kDuplicateFrequencyToleranceHz) {
            existing = point;
            return;
        }
    }
    points_.push_back(point);
    std::stable_sort(points_.begin(), points_.end(),
                     [](const CalibrationPoint& a, const CalibrationPoint& b) {
                         return a.frequencyHz < b.frequencyHz;
                     });
}

bool CalibrationTable::removePoint(const std::size_t index)
{
    if (index >= points_.size()) {
        return false;
    }
    points_.erase(points_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

double CalibrationTable::evaluateCorrectionDb(const double frequencyHz) const noexcept
{
    if (points_.empty() || !std::isfinite(frequencyHz)) {
        return 0.0;
    }
    if (points_.size() == 1U || frequencyHz <= points_.front().frequencyHz) {
        return points_.front().correctionDb;
    }
    if (frequencyHz >= points_.back().frequencyHz) {
        return points_.back().correctionDb;
    }

    const auto upper = std::lower_bound(
        points_.begin(), points_.end(), frequencyHz,
        [](const CalibrationPoint& pt, const double freq) {
            return pt.frequencyHz < freq;
        });
    if (upper == points_.begin()) {
        return upper->correctionDb;
    }
    if (upper == points_.end()) {
        return points_.back().correctionDb;
    }
    const auto lower = upper - 1;
    const double span = upper->frequencyHz - lower->frequencyHz;
    if (span <= 0.0) {
        return upper->correctionDb;
    }
    const double ratio = (frequencyHz - lower->frequencyHz) / span;
    return lower->correctionDb + ratio * (upper->correctionDb - lower->correctionDb);
}

bool CalibrationTable::isFlat() const noexcept
{
    if (points_.size() <= 1U) {
        return true;
    }
    const double first = points_.front().correctionDb;
    for (std::size_t i = 1U; i < points_.size(); ++i) {
        if (std::abs(points_[i].correctionDb - first) > 1.0e-4) {
            return false;
        }
    }
    return true;
}

double CalibrationTable::flatCorrectionDb() const noexcept
{
    return points_.empty() ? 0.0 : points_.front().correctionDb;
}

bool CalibrationTable::loadFromCsvString(const std::string& content,
                                         std::string& errorMessage)
{
    std::string text = content;
    // Strip UTF-8 BOM if present.
    if (text.size() >= 3U
        && static_cast<unsigned char>(text[0]) == 0xEFU
        && static_cast<unsigned char>(text[1]) == 0xBBU
        && static_cast<unsigned char>(text[2]) == 0xBFU) {
        text.erase(0U, 3U);
    }

    std::istringstream stream(text);
    std::string line;
    std::string parsedCreatedAt;
    std::string parsedNotes;
    std::vector<CalibrationPoint> parsedPoints;
    double frequencyScale = 1.0; // default Hz
    bool headerSeen = false;
    std::size_t lineNumber = 0U;

    while (std::getline(stream, line)) {
        ++lineNumber;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::string trimmed = trim(line);
        if (trimmed.empty()) {
            continue;
        }
        if (trimmed[0] == '#') {
            const std::string meta = trim(trimmed.substr(1U));
            const std::size_t eq = meta.find('=');
            if (eq != std::string::npos) {
                const std::string key = toLowerAscii(trim(meta.substr(0U, eq)));
                const std::string value = trim(meta.substr(eq + 1U));
                if (key == "created_at") {
                    parsedCreatedAt = value;
                } else if (key == "notes") {
                    parsedNotes = value;
                }
            }
            continue;
        }

        const auto fields = splitCsvLine(trimmed);
        if (fields.size() < 2U) {
            errorMessage = "line " + std::to_string(lineNumber)
                + ": expected at least 2 CSV columns (frequency, correction_db)";
            return false;
        }

        double freqVal = 0.0;
        double corrVal = 0.0;
        if (!headerSeen && !parseDoubleStrict(fields[0], freqVal)) {
            headerSeen = true;
            const std::string col0 = toLowerAscii(fields[0]);
            if (col0.find("ghz") != std::string::npos) {
                frequencyScale = 1.0e9;
            } else if (col0.find("mhz") != std::string::npos) {
                frequencyScale = 1.0e6;
            } else if (col0.find("khz") != std::string::npos) {
                frequencyScale = 1.0e3;
            } else {
                frequencyScale = 1.0;
            }
            continue;
        }

        if (!parseDoubleStrict(fields[0], freqVal)
            || !parseDoubleStrict(fields[1], corrVal)) {
            errorMessage = "line " + std::to_string(lineNumber)
                + ": invalid numeric value";
            return false;
        }
        if (freqVal < 0.0) {
            errorMessage = "line " + std::to_string(lineNumber)
                + ": negative frequency";
            return false;
        }

        CalibrationPoint point;
        point.frequencyHz = freqVal * frequencyScale;
        point.correctionDb = corrVal;
        if (fields.size() >= 4U) {
            double measured = 0.0;
            double ref = 0.0;
            if (parseDoubleStrict(fields[2], measured)
                && parseDoubleStrict(fields[3], ref)) {
                point.measuredDbfs = measured;
                point.referenceDbm = ref;
                point.hasTraceability = true;
            }
        }
        parsedPoints.push_back(point);
    }

    if (parsedPoints.empty()) {
        errorMessage = "CSV calibration table contains no valid data rows";
        return false;
    }

    setPoints(std::move(parsedPoints));
    createdAt_ = std::move(parsedCreatedAt);
    notes_ = std::move(parsedNotes);
    errorMessage.clear();
    return true;
}

bool CalibrationTable::loadFromCsvFile(const std::string& path,
                                       std::string& errorMessage)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        errorMessage = "cannot open calibration file: " + path;
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (!input && !input.eof()) {
        errorMessage = "failed reading calibration file: " + path;
        return false;
    }
    return loadFromCsvString(buffer.str(), errorMessage);
}

std::string CalibrationTable::toCsvString() const
{
    std::ostringstream out;
    out << "# RTSA Amplitude & Frequency Response Calibration Table\n";
    out << "# version=1\n";
    if (!createdAt_.empty()) {
        out << "# created_at=" << createdAt_ << "\n";
    }
    if (!notes_.empty()) {
        out << "# notes=" << notes_ << "\n";
    }
    out << "frequency_hz,correction_db,measured_dbfs,reference_dbm\n";
    out << std::fixed;
    for (const CalibrationPoint& pt : points_) {
        out << std::setprecision(1) << pt.frequencyHz << ','
            << std::setprecision(4) << pt.correctionDb << ',';
        if (pt.hasTraceability) {
            out << std::setprecision(3) << pt.measuredDbfs << ','
                << std::setprecision(3) << pt.referenceDbm;
        } else {
            out << ',';
        }
        out << '\n';
    }
    return out.str();
}

bool CalibrationTable::saveToCsvFile(const std::string& path,
                                     std::string& errorMessage) const
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        errorMessage = "cannot write calibration file: " + path;
        return false;
    }
    const std::string csv = toCsvString();
    output.write(csv.data(), static_cast<std::streamsize>(csv.size()));
    if (!output) {
        errorMessage = "short write to calibration file: " + path;
        return false;
    }
    errorMessage.clear();
    return true;
}

} // namespace rtsa
