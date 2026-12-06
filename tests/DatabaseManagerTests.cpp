#include "DatabaseManager.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

}  // namespace

int main() {
    const std::filesystem::path testDirectory =
        std::filesystem::current_path() / "phase5_database_test";
    std::error_code cleanupError;
    std::filesystem::remove_all(testDirectory, cleanupError);
    if (cleanupError) {
        std::cerr << "Could not clear database test directory: " << cleanupError.message() << '\n';
        return 1;
    }

    try {
        const std::filesystem::path databasePath = testDirectory / "nested" / "test.db";
        const std::filesystem::path csvPath = testDirectory / "exports" / "history.csv";
        const std::string zoneId = "DAM, \"NORTH\"";

        {
            DatabaseManager database(databasePath.string());

            SHMResult dayZero;
            dayZero.isCrack = false;
            dayZero.crackProbability = 0.12F;
            dayZero.shiScore = 95.0;
            dayZero.severityTier = "SAFE";
            const GrowthDelta firstScan =
                database.recordInspection(zoneId, "camera, \"0\"", dayZero, 1700000000);
            require(!firstScan.hasHistory, "First inspection must have no history");
            require(!firstScan.activePropagationAlert, "First inspection must not alert");

            SHMResult dayFive;
            dayFive.isCrack = true;
            dayFive.crackProbability = 0.98F;
            dayFive.maxWidthMm = 0.5;
            dayFive.avgWidthMm = 0.3;
            dayFive.lengthMm = 40.0;
            dayFive.densityPercent = 0.2;
            dayFive.shiScore = 91.0;
            dayFive.severityTier = "SAFE";
            const std::int64_t dayFiveTimestamp = 1700000000 + 5 * 86400;
            const GrowthDelta highThresholdPreview =
                database.previewGrowthForZone(zoneId, dayFive, dayFiveTimestamp, 0.15);
            require(highThresholdPreview.hasHistory, "Second scan must find prior history");
            require(std::abs(highThresholdPreview.deltaMaxWidthMm - 0.5) < 1e-9,
                    "Maximum-width delta is incorrect");
            require(std::abs(highThresholdPreview.deltaLengthMm - 40.0) < 1e-9,
                    "Length delta is incorrect");
            require(std::abs(highThresholdPreview.widthGrowthRateMmPerDay - 0.1) < 1e-9,
                    "Width growth rate is incorrect");
            require(!highThresholdPreview.activePropagationAlert,
                    "Custom rate threshold should suppress this width-growth alert");

            const GrowthDelta secondScan =
                database.recordInspection(zoneId, "camera, \"0\"", dayFive, dayFiveTimestamp);
            require(secondScan.hasHistory, "Second scan must be marked as historical");
            require(secondScan.activePropagationAlert,
                    "Width growth above the default rate threshold must alert");

            SHMResult shiDrop = dayFive;
            shiDrop.shiScore = 84.0;
            const GrowthDelta shiDropPreview =
                database.previewGrowthForZone(zoneId, shiDrop, dayFiveTimestamp + 86400);
            require(shiDropPreview.deltaMaxWidthMm == 0.0,
                    "SHI-only alert test must not include width growth");
            require(shiDropPreview.deltaShiScore == -7.0,
                    "SHI delta is incorrect");
            require(shiDropPreview.activePropagationAlert,
                    "SHI decrease below -5 must trigger a propagation alert");

            const std::optional<InspectionRecord> latest = database.getLatestForZone(zoneId);
            require(latest.has_value(), "Latest zone inspection should exist");
            require(latest->timestampUnix == dayFiveTimestamp, "Latest timestamp mismatch");
            require(latest->timestampIso.size() == 20 && latest->timestampIso.back() == 'Z',
                    "Timestamp must use UTC ISO-8601 format");
            require(latest->propagationAlert, "Propagation alert was not stored");
            require(database.exportToCsv(csvPath.string()), "CSV export failed");
        }

        std::ifstream csv(csvPath, std::ios::binary);
        require(csv.is_open(), "CSV export file was not created");
        const std::string contents(
            (std::istreambuf_iterator<char>(csv)),
            std::istreambuf_iterator<char>());
        require(contents.find("timestamp_unix,timestamp_iso,zone_id,source_name") !=
                    std::string::npos,
                "CSV header is missing expected columns");
        require(contents.find("\"DAM, \"\"NORTH\"\"\"") != std::string::npos,
                "CSV zone identifier was not correctly quoted");
        require(contents.find("\"camera, \"\"0\"\"\"") != std::string::npos,
                "CSV source name was not correctly quoted");
        require(contents.find(",1\r\n") != std::string::npos,
                "CSV propagation alert value was not exported");
        csv.close();

        std::filesystem::remove_all(testDirectory, cleanupError);
        if (cleanupError) {
            throw std::runtime_error("Could not clean database test files: " +
                                     cleanupError.message());
        }
        std::cout << "DatabaseManager tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << "DatabaseManager test failure: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
