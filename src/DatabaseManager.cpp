#include "DatabaseManager.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace {

constexpr const char* kInspectionColumns =
    "id, timestamp_unix, timestamp_iso, zone_id, source_name, is_crack, confidence, "
    "max_width_mm, avg_width_mm, length_mm, density_percent, shi_score, severity_tier, "
    "delta_width_mm, delta_length_mm, delta_shi_score, growth_rate_mm_per_day, "
    "propagation_alert";

using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

std::string sqliteError(sqlite3* database, const std::string& operation) {
    return operation + ": " +
           (database != nullptr ? sqlite3_errmsg(database) : "SQLite database is unavailable");
}

void checkSqlite(sqlite3* database, int resultCode, const std::string& operation) {
    if (resultCode != SQLITE_OK) {
        throw std::runtime_error(sqliteError(database, operation));
    }
}

Statement prepareStatement(sqlite3* database, const char* sql) {
    sqlite3_stmt* statement = nullptr;
    const int resultCode = sqlite3_prepare_v2(database, sql, -1, &statement, nullptr);
    if (resultCode != SQLITE_OK) {
        throw std::runtime_error(sqliteError(database, "Preparing SQLite statement"));
    }
    return Statement(statement, sqlite3_finalize);
}

void checkBinding(sqlite3* database, int resultCode) {
    checkSqlite(database, resultCode, "Binding SQLite parameter");
}

std::string columnText(sqlite3_stmt* statement, int column) {
    const unsigned char* text = sqlite3_column_text(statement, column);
    return text != nullptr ? reinterpret_cast<const char*>(text) : std::string();
}

InspectionRecord readInspection(sqlite3_stmt* statement) {
    InspectionRecord record;
    record.id = sqlite3_column_int64(statement, 0);
    record.timestampUnix = sqlite3_column_int64(statement, 1);
    record.timestampIso = columnText(statement, 2);
    record.zoneId = columnText(statement, 3);
    record.sourceName = columnText(statement, 4);
    record.isCrack = sqlite3_column_int(statement, 5) != 0;
    record.confidence = sqlite3_column_double(statement, 6);
    record.maxWidthMm = sqlite3_column_double(statement, 7);
    record.avgWidthMm = sqlite3_column_double(statement, 8);
    record.lengthMm = sqlite3_column_double(statement, 9);
    record.densityPercent = sqlite3_column_double(statement, 10);
    record.shiScore = sqlite3_column_double(statement, 11);
    record.severityTier = columnText(statement, 12);
    record.deltaWidthMm = sqlite3_column_double(statement, 13);
    record.deltaLengthMm = sqlite3_column_double(statement, 14);
    record.deltaShiScore = sqlite3_column_double(statement, 15);
    record.growthRateMmPerDay = sqlite3_column_double(statement, 16);
    record.propagationAlert = sqlite3_column_int(statement, 17) != 0;
    return record;
}

std::string timestampToIso8601(std::int64_t timestampUnix) {
    const std::time_t timestamp = static_cast<std::time_t>(timestampUnix);
    if (static_cast<std::int64_t>(timestamp) != timestampUnix) {
        throw std::out_of_range("Timestamp is outside the supported UTC time range");
    }
    std::tm utcTime{};
#ifdef _WIN32
    if (gmtime_s(&utcTime, &timestamp) != 0) {
#else
    if (gmtime_r(&timestamp, &utcTime) == nullptr) {
#endif
        throw std::runtime_error("Could not convert inspection timestamp to UTC");
    }

    char buffer[21] = {};
    if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utcTime) == 0) {
        throw std::runtime_error("Could not format inspection timestamp");
    }
    return buffer;
}

void validateThreshold(double rateThresholdMmPerDay) {
    if (!std::isfinite(rateThresholdMmPerDay) || rateThresholdMmPerDay < 0.0) {
        throw std::invalid_argument("Rate threshold must be finite and non-negative");
    }
}

void writeCsvText(std::ostream& output, const std::string& value) {
    output << '"';
    for (char character : value) {
        if (character == '"') {
            output << '"';
        }
        output << character;
    }
    output << '"';
}

}  // namespace

DatabaseManager::DatabaseManager(const std::string& dbPath) {
    if (dbPath.empty()) {
        throw std::invalid_argument("Database path cannot be empty");
    }

    const std::filesystem::path databasePath(dbPath);
    if (!databasePath.parent_path().empty()) {
        std::filesystem::create_directories(databasePath.parent_path());
    }

    const int openResult = sqlite3_open(dbPath.c_str(), &db_);
    if (openResult != SQLITE_OK) {
        const std::string message = sqliteError(db_, "Opening SQLite database");
        if (db_ != nullptr) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        throw std::runtime_error(message);
    }

    try {
        char* errorMessage = nullptr;
        const int pragmaResult =
            sqlite3_exec(db_, "PRAGMA journal_mode=WAL;", nullptr, nullptr, &errorMessage);
        if (pragmaResult != SQLITE_OK) {
            const std::string message =
                errorMessage != nullptr ? errorMessage : sqlite3_errmsg(db_);
            sqlite3_free(errorMessage);
            throw std::runtime_error("Enabling SQLite WAL mode: " + message);
        }
        sqlite3_free(errorMessage);

        if (!initSchema()) {
            throw std::runtime_error(lastError_);
        }
    } catch (...) {
        sqlite3_close(db_);
        db_ = nullptr;
        throw;
    }
}

DatabaseManager::~DatabaseManager() {
    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool DatabaseManager::initSchema() {
    const char* schema =
        "CREATE TABLE IF NOT EXISTS inspections ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "timestamp_unix INTEGER NOT NULL,"
        "timestamp_iso TEXT NOT NULL,"
        "zone_id TEXT NOT NULL,"
        "source_name TEXT NOT NULL,"
        "is_crack INTEGER NOT NULL,"
        "confidence REAL NOT NULL,"
        "max_width_mm REAL NOT NULL,"
        "avg_width_mm REAL NOT NULL,"
        "length_mm REAL NOT NULL,"
        "density_percent REAL NOT NULL,"
        "shi_score REAL NOT NULL,"
        "severity_tier TEXT NOT NULL,"
        "delta_width_mm REAL NOT NULL,"
        "delta_length_mm REAL NOT NULL,"
        "delta_shi_score REAL NOT NULL,"
        "growth_rate_mm_per_day REAL NOT NULL,"
        "propagation_alert INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_zone_time "
        "ON inspections (zone_id, timestamp_unix DESC);";

    char* errorMessage = nullptr;
    const int resultCode = sqlite3_exec(db_, schema, nullptr, nullptr, &errorMessage);
    if (resultCode != SQLITE_OK) {
        lastError_ = errorMessage != nullptr ? errorMessage : sqlite3_errmsg(db_);
        sqlite3_free(errorMessage);
        return false;
    }
    sqlite3_free(errorMessage);
    lastError_.clear();
    return true;
}

std::optional<InspectionRecord> DatabaseManager::getLatestForZone(
    const std::string& zoneId) const {
    lastError_.clear();
    const std::string sql =
        "SELECT * FROM inspections WHERE zone_id = ? "
        "ORDER BY timestamp_unix DESC, id DESC LIMIT 1";
    Statement statement = prepareStatement(db_, sql.c_str());
    checkBinding(
        db_,
        sqlite3_bind_text(statement.get(), 1, zoneId.c_str(), -1, SQLITE_TRANSIENT));

    const int stepResult = sqlite3_step(statement.get());
    if (stepResult == SQLITE_DONE) {
        return std::nullopt;
    }
    if (stepResult != SQLITE_ROW) {
        throw std::runtime_error(sqliteError(db_, "Querying latest zone inspection"));
    }
    return readInspection(statement.get());
}

GrowthDelta DatabaseManager::previewGrowthForZone(
    const std::string& zoneId,
    const SHMResult& result,
    std::int64_t timestampUnix,
    double rateThresholdMmPerDay) const {
    validateThreshold(rateThresholdMmPerDay);
    GrowthDelta delta;
    const std::optional<InspectionRecord> previous = getLatestForZone(zoneId);
    if (!previous.has_value()) {
        return delta;
    }

    delta.hasHistory = true;
    delta.deltaMaxWidthMm = result.maxWidthMm - previous->maxWidthMm;
    delta.deltaLengthMm = result.lengthMm - previous->lengthMm;
    delta.deltaShiScore = result.shiScore - previous->shiScore;
    const std::int64_t elapsedSeconds =
        std::max<std::int64_t>(timestampUnix - previous->timestampUnix, 1);
    const double elapsedDays = static_cast<double>(elapsedSeconds) / 86400.0;
    delta.widthGrowthRateMmPerDay =
        delta.deltaMaxWidthMm > 0.0 ? delta.deltaMaxWidthMm / elapsedDays : 0.0;
    delta.activePropagationAlert =
        ((delta.deltaMaxWidthMm > 0.05) &&
         (delta.widthGrowthRateMmPerDay >= rateThresholdMmPerDay)) ||
        (delta.deltaShiScore < -5.0);
    return delta;
}

GrowthDelta DatabaseManager::recordInspection(
    const std::string& zoneId,
    const std::string& sourceName,
    const SHMResult& result,
    std::int64_t timestampUnix,
    double rateThresholdMmPerDay) {
    const GrowthDelta delta =
        previewGrowthForZone(zoneId, result, timestampUnix, rateThresholdMmPerDay);
    const std::string timestampIso = timestampToIso8601(timestampUnix);
    const char* sql =
        "INSERT INTO inspections (timestamp_unix, timestamp_iso, zone_id, source_name, "
        "is_crack, confidence, max_width_mm, avg_width_mm, length_mm, density_percent, "
        "shi_score, severity_tier, delta_width_mm, delta_length_mm, delta_shi_score, "
        "growth_rate_mm_per_day, propagation_alert) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)";
    Statement statement = prepareStatement(db_, sql);

    int bindIndex = 1;
    checkBinding(db_, sqlite3_bind_int64(statement.get(), bindIndex++, timestampUnix));
    checkBinding(
        db_,
        sqlite3_bind_text(statement.get(), bindIndex++, timestampIso.c_str(), -1, SQLITE_TRANSIENT));
    checkBinding(
        db_, sqlite3_bind_text(statement.get(), bindIndex++, zoneId.c_str(), -1, SQLITE_TRANSIENT));
    checkBinding(db_,
                 sqlite3_bind_text(statement.get(), bindIndex++, sourceName.c_str(), -1,
                                   SQLITE_TRANSIENT));
    checkBinding(db_, sqlite3_bind_int(statement.get(), bindIndex++, result.isCrack ? 1 : 0));
    checkBinding(
        db_, sqlite3_bind_double(statement.get(), bindIndex++, result.crackProbability));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, result.maxWidthMm));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, result.avgWidthMm));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, result.lengthMm));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, result.densityPercent));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, result.shiScore));
    checkBinding(db_, sqlite3_bind_text(statement.get(), bindIndex++, result.severityTier.c_str(), -1,
                                        SQLITE_TRANSIENT));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, delta.deltaMaxWidthMm));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, delta.deltaLengthMm));
    checkBinding(db_, sqlite3_bind_double(statement.get(), bindIndex++, delta.deltaShiScore));
    checkBinding(
        db_, sqlite3_bind_double(statement.get(), bindIndex++, delta.widthGrowthRateMmPerDay));
    checkBinding(
        db_, sqlite3_bind_int(statement.get(), bindIndex++, delta.activePropagationAlert ? 1 : 0));

    const int stepResult = sqlite3_step(statement.get());
    if (stepResult != SQLITE_DONE) {
        throw std::runtime_error(sqliteError(db_, "Inserting inspection record"));
    }
    return delta;
}

bool DatabaseManager::exportToCsv(const std::string& csvPath) const {
    lastError_.clear();
    if (csvPath.empty()) {
        lastError_ = "CSV path cannot be empty";
        return false;
    }

    const std::filesystem::path outputPath(csvPath);
    if (!outputPath.parent_path().empty()) {
        std::error_code directoryError;
        std::filesystem::create_directories(outputPath.parent_path(), directoryError);
        if (directoryError) {
            lastError_ = "Creating CSV directory failed: " + directoryError.message();
            return false;
        }
    }

    std::ofstream output(outputPath, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!output.is_open()) {
        lastError_ = "Could not open CSV file for writing: " + outputPath.string();
        return false;
    }

    const std::string sql =
        std::string("SELECT ") + kInspectionColumns + " FROM inspections ORDER BY id ASC";
    sqlite3_stmt* rawStatement = nullptr;
    const int prepareResult = sqlite3_prepare_v2(db_, sql.c_str(), -1, &rawStatement, nullptr);
    if (prepareResult != SQLITE_OK) {
        lastError_ = sqliteError(db_, "Preparing CSV export query");
        return false;
    }
    Statement statement(rawStatement, sqlite3_finalize);

    output << "id,timestamp_unix,timestamp_iso,zone_id,source_name,is_crack,confidence,"
              "max_width_mm,avg_width_mm,length_mm,density_percent,shi_score,severity_tier,"
              "delta_width_mm,delta_length_mm,delta_shi_score,growth_rate_mm_per_day,"
              "propagation_alert\r\n";
    output << std::setprecision(std::numeric_limits<double>::max_digits10);

    int stepResult = SQLITE_ROW;
    while ((stepResult = sqlite3_step(statement.get())) == SQLITE_ROW) {
        const InspectionRecord record = readInspection(statement.get());
        output << record.id << ',' << record.timestampUnix << ',';
        writeCsvText(output, record.timestampIso);
        output << ',';
        writeCsvText(output, record.zoneId);
        output << ',';
        writeCsvText(output, record.sourceName);
        output << ',' << (record.isCrack ? 1 : 0) << ',' << record.confidence << ','
               << record.maxWidthMm << ',' << record.avgWidthMm << ',' << record.lengthMm << ','
               << record.densityPercent << ',' << record.shiScore << ',';
        writeCsvText(output, record.severityTier);
        output << ',' << record.deltaWidthMm << ',' << record.deltaLengthMm << ','
               << record.deltaShiScore << ',' << record.growthRateMmPerDay << ','
               << (record.propagationAlert ? 1 : 0) << "\r\n";
        if (!output) {
            lastError_ = "Writing CSV data failed: " + outputPath.string();
            return false;
        }
    }

    if (stepResult != SQLITE_DONE) {
        lastError_ = sqliteError(db_, "Reading inspection rows for CSV export");
        return false;
    }
    output.flush();
    if (!output) {
        lastError_ = "Flushing CSV data failed: " + outputPath.string();
        return false;
    }
    return true;
}

const std::string& DatabaseManager::lastError() const noexcept {
    return lastError_;
}
