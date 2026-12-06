#pragma once

#include "HealthMonitor.hpp"

#include <cstdint>
#include <optional>
#include <string>

struct sqlite3;

struct GrowthDelta {
    bool hasHistory = false;
    double deltaMaxWidthMm = 0.0;
    double deltaLengthMm = 0.0;
    double deltaShiScore = 0.0;
    double widthGrowthRateMmPerDay = 0.0;
    bool activePropagationAlert = false;
};

struct InspectionRecord {
    std::int64_t id = 0;
    std::int64_t timestampUnix = 0;
    std::string timestampIso;
    std::string zoneId;
    std::string sourceName;
    bool isCrack = false;
    double confidence = 0.0;
    double maxWidthMm = 0.0;
    double avgWidthMm = 0.0;
    double lengthMm = 0.0;
    double densityPercent = 0.0;
    double shiScore = 100.0;
    std::string severityTier;
    double deltaWidthMm = 0.0;
    double deltaLengthMm = 0.0;
    double deltaShiScore = 0.0;
    double growthRateMmPerDay = 0.0;
    bool propagationAlert = false;
};

class DatabaseManager {
public:
    explicit DatabaseManager(const std::string& dbPath);
    ~DatabaseManager();

    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    bool initSchema();
    std::optional<InspectionRecord> getLatestForZone(const std::string& zoneId) const;
    GrowthDelta previewGrowthForZone(
        const std::string& zoneId,
        const SHMResult& result,
        std::int64_t timestampUnix,
        double rateThresholdMmPerDay = 0.05) const;
    GrowthDelta recordInspection(
        const std::string& zoneId,
        const std::string& sourceName,
        const SHMResult& result,
        std::int64_t timestampUnix,
        double rateThresholdMmPerDay = 0.05);
    bool exportToCsv(const std::string& csvPath) const;
    const std::string& lastError() const noexcept;

private:
    sqlite3* db_ = nullptr;
    mutable std::string lastError_;
};
