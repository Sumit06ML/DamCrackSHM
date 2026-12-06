#include <opencv2/dnn.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include "DatabaseManager.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct Options {
    std::string source = "test_images/sample_crack.jpg";
    std::string zoneId = "DAM_ZONE_01";
    double gsdMmPerPixel = 0.20;
    double rateThresholdMmPerDay = 0.05;
    std::optional<std::int64_t> timestampUnix;
    std::string databasePath = "data/dam_inspections.db";
    std::optional<std::string> exportCsvPath;
    double logIntervalSeconds = 2.0;
    bool noGui = false;
    bool showHelp = false;
    bool sourceExplicit = false;
};

struct FrameAnalysis {
    SHMResult health;
    double confidence = 0.0;
    double latencyMilliseconds = 0.0;
};

std::string requiredValue(int argc, char* argv[], int& index, const std::string& option) {
    if (index + 1 >= argc || std::string(argv[index + 1]).rfind("--", 0) == 0) {
        throw std::invalid_argument("Missing value for " + option);
    }
    return argv[++index];
}

double parseDouble(const std::string& value, const std::string& name, bool allowZero = false) {
    std::size_t parsedLength = 0;
    const double parsedValue = std::stod(value, &parsedLength);
    if (parsedLength != value.size() || !std::isfinite(parsedValue) ||
        (allowZero ? parsedValue < 0.0 : parsedValue <= 0.0)) {
        throw std::invalid_argument(name + (allowZero ? " must be finite and non-negative"
                                                      : " must be finite and greater than zero"));
    }
    return parsedValue;
}

std::int64_t parseTimestamp(const std::string& value) {
    std::size_t parsedLength = 0;
    const long long parsedValue = std::stoll(value, &parsedLength);
    if (parsedLength != value.size()) {
        throw std::invalid_argument("--timestamp must be an integer Unix epoch value");
    }
    return static_cast<std::int64_t>(parsedValue);
}

Options parseArguments(int argc, char* argv[]) {
    Options options;
    std::vector<std::string> positionalArguments;
    bool gsdWasSpecified = false;

    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--help") {
            options.showHelp = true;
            return options;
        }
        if (argument == "--no-gui") {
            options.noGui = true;
        } else if (argument == "--source") {
            options.source = requiredValue(argc, argv, index, argument);
            options.sourceExplicit = true;
        } else if (argument == "--zone") {
            options.zoneId = requiredValue(argc, argv, index, argument);
        } else if (argument == "--gsd") {
            options.gsdMmPerPixel =
                parseDouble(requiredValue(argc, argv, index, argument), argument);
            gsdWasSpecified = true;
        } else if (argument == "--rate-threshold") {
            options.rateThresholdMmPerDay =
                parseDouble(requiredValue(argc, argv, index, argument), argument, true);
        } else if (argument == "--timestamp") {
            options.timestampUnix = parseTimestamp(requiredValue(argc, argv, index, argument));
        } else if (argument == "--db") {
            options.databasePath = requiredValue(argc, argv, index, argument);
        } else if (argument == "--export-csv") {
            options.exportCsvPath = requiredValue(argc, argv, index, argument);
        } else if (argument == "--log-interval") {
            options.logIntervalSeconds =
                parseDouble(requiredValue(argc, argv, index, argument), argument);
        } else if (argument.rfind("--", 0) == 0) {
            throw std::invalid_argument("Unknown option: " + argument);
        } else {
            positionalArguments.push_back(argument);
        }
    }

    if (positionalArguments.size() > 2) {
        throw std::invalid_argument(
            "Usage: DamCrackSHM.exe [image_path] [gsd] [--no-gui]");
    }
    if (!positionalArguments.empty()) {
        if (options.sourceExplicit) {
            throw std::invalid_argument("Use either --source or positional image_path, not both");
        }
        options.source = positionalArguments[0];
        options.sourceExplicit = true;
    }
    if (positionalArguments.size() == 2) {
        if (gsdWasSpecified) {
            throw std::invalid_argument("Use either --gsd or positional gsd, not both");
        }
        options.gsdMmPerPixel = parseDouble(positionalArguments[1], "gsd");
    }
    if (options.zoneId.empty()) {
        throw std::invalid_argument("--zone cannot be empty");
    }
    return options;
}

void printUsage() {
    std::cout
        << "DamCrackSHM [image_path] [gsd] [--no-gui]\n"
        << "  --source <path|cam_index>   Image, video, or camera source\n"
        << "  --zone <zone_id>            Zone identifier (default DAM_ZONE_01)\n"
        << "  --gsd <mm_per_px>           Ground sampling distance (default 0.20)\n"
        << "  --rate-threshold <mm/day>   Width-growth alert threshold (default 0.05)\n"
        << "  --timestamp <unix_seconds>  Override scan timestamp\n"
        << "  --db <sqlite_path>          SQLite database (default data/dam_inspections.db)\n"
        << "  --export-csv <csv_path>     Export inspections after scanning, or export only\n"
        << "  --log-interval <seconds>    Routine video logging interval (default 2.0)\n"
        << "  --no-gui                    Disable OpenCV display windows\n"
        << "  --help                      Show this help\n";
}

std::filesystem::path findProjectRoot(const std::filesystem::path& executablePath) {
    std::filesystem::path directory =
        std::filesystem::absolute(executablePath).parent_path();
    while (!directory.empty()) {
        if (std::filesystem::exists(directory / "models" / "dam_crack_cls.onnx")) {
            return directory;
        }
        const std::filesystem::path parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = parent;
    }
    throw std::runtime_error("Could not locate the DamCrackSHM workspace from the executable");
}

std::filesystem::path resolveProjectDataPath(
    const std::string& requestedPath,
    const std::filesystem::path& projectRoot,
    const std::string& description) {
    if (requestedPath.empty()) {
        throw std::invalid_argument(description + " path cannot be empty");
    }
    std::filesystem::path resolvedPath(requestedPath);
    if (resolvedPath.is_relative()) {
        resolvedPath = projectRoot / resolvedPath;
    }
    resolvedPath = std::filesystem::absolute(resolvedPath).lexically_normal();
    const std::filesystem::path relativePath = resolvedPath.lexically_relative(projectRoot);
    if (relativePath.empty() || relativePath == "." || relativePath.is_absolute() ||
        *relativePath.begin() == "..") {
        throw std::invalid_argument(description + " path must be inside the D: project workspace");
    }
    return resolvedPath;
}

std::filesystem::path resolveSourcePath(
    const std::string& requestedPath,
    const std::filesystem::path& projectRoot) {
    std::filesystem::path path(requestedPath);
    if (path.is_relative()) {
        path = projectRoot / path;
    }
    if (!std::filesystem::exists(path) && path.extension() == ".jpg") {
        const std::filesystem::path alternatePath(path.string() + ".jpg");
        if (std::filesystem::exists(alternatePath)) {
            path = alternatePath;
        }
    }
    if (!std::filesystem::exists(path)) {
        throw std::runtime_error("Source file does not exist: " + path.string());
    }
    return std::filesystem::absolute(path).lexically_normal();
}

bool isCameraIndex(const std::string& source) {
    return !source.empty() &&
           std::all_of(source.begin(), source.end(), [](unsigned char character) {
               return character >= '0' && character <= '9';
           });
}

bool isVideoFile(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return extension == ".mp4" || extension == ".avi" || extension == ".mkv" ||
           extension == ".mov" || extension == ".wmv" || extension == ".m4v";
}

cv::Mat preprocessImage(const cv::Mat& bgrImage) {
    cv::Mat rgbImage;
    cv::cvtColor(bgrImage, rgbImage, cv::COLOR_BGR2RGB);

    cv::Mat labImage;
    cv::cvtColor(rgbImage, labImage, cv::COLOR_RGB2Lab);

    std::array<cv::Mat, 3> labChannels;
    cv::split(labImage, labChannels.data());
    cv::createCLAHE(2.0, cv::Size(8, 8))->apply(labChannels[0], labChannels[0]);
    cv::merge(labChannels.data(), static_cast<int>(labChannels.size()), labImage);
    cv::cvtColor(labImage, rgbImage, cv::COLOR_Lab2RGB);

    cv::Mat resizedImage;
    cv::resize(rgbImage, resizedImage, cv::Size(224, 224), 0.0, 0.0, cv::INTER_LINEAR);

    cv::Mat floatImage;
    resizedImage.convertTo(floatImage, CV_32FC3, 1.0 / 255.0);

    constexpr std::array<float, 3> means = {0.485F, 0.456F, 0.406F};
    constexpr std::array<float, 3> standardDeviations = {0.229F, 0.224F, 0.225F};
    std::array<cv::Mat, 3> rgbChannels;
    cv::split(floatImage, rgbChannels.data());
    for (std::size_t channel = 0; channel < rgbChannels.size(); ++channel) {
        rgbChannels[channel].convertTo(
            rgbChannels[channel],
            CV_32F,
            1.0 / standardDeviations[channel],
            -means[channel] / standardDeviations[channel]);
    }

    cv::Mat normalizedRgbImage;
    cv::merge(rgbChannels.data(), static_cast<int>(rgbChannels.size()), normalizedRgbImage);

    cv::Mat blob;
    cv::dnn::blobFromImage(
        normalizedRgbImage,
        blob,
        1.0,
        cv::Size(224, 224),
        cv::Scalar(),
        false,
        false,
        CV_32F);
    return blob;
}

FrameAnalysis analyzeFrame(
    cv::dnn::Net& net,
    const HealthMonitor& healthMonitor,
    const cv::Mat& image) {
    net.setInput(preprocessImage(image));
    const auto inferenceStart = std::chrono::steady_clock::now();
    const cv::Mat output = net.forward();
    const auto inferenceEnd = std::chrono::steady_clock::now();
    if (output.total() != 2) {
        throw std::runtime_error("Expected two output logits, received " +
                                 std::to_string(output.total()));
    }

    cv::Mat logits;
    output.reshape(1, 1).convertTo(logits, CV_64F);
    const double logit0 = logits.at<double>(0, 0);
    const double logit1 = logits.at<double>(0, 1);
    if (!std::isfinite(logit0) || !std::isfinite(logit1)) {
        throw std::runtime_error("Model produced a non-finite logit");
    }
    const double maximumLogit = std::max(logit0, logit1);
    const double exp0 = std::exp(logit0 - maximumLogit);
    const double exp1 = std::exp(logit1 - maximumLogit);
    const double probability0 = exp0 / (exp0 + exp1);
    const double probability1 = exp1 / (exp0 + exp1);

    FrameAnalysis analysis;
    analysis.health = healthMonitor.analyze(image, static_cast<float>(probability0));
    analysis.confidence = std::max(probability0, probability1);
    analysis.latencyMilliseconds =
        std::chrono::duration<double, std::milli>(inferenceEnd - inferenceStart).count();
    return analysis;
}

cv::Mat renderAnnotatedImage(
    const cv::Mat& image,
    const SHMResult& result,
    double confidence) {
    cv::Mat annotatedImage = image.clone();
    if (result.isCrack) {
        if (!result.binaryMask.empty()) {
            cv::Mat redOverlay = annotatedImage.clone();
            redOverlay.setTo(cv::Scalar(0, 0, 255), result.binaryMask);
            cv::addWeighted(redOverlay, 0.40, annotatedImage, 0.60, 0.0, annotatedImage);
        }
        if (!result.skeletonMask.empty()) {
            annotatedImage.setTo(cv::Scalar(0, 255, 255), result.skeletonMask);
        }
    }

    cv::Mat bannerOverlay = annotatedImage.clone();
    const int bannerHeight = std::min(65, annotatedImage.rows);
    cv::rectangle(
        bannerOverlay,
        cv::Rect(0, 0, annotatedImage.cols, bannerHeight),
        cv::Scalar(15, 15, 15),
        cv::FILLED);
    cv::addWeighted(bannerOverlay, 0.75, annotatedImage, 0.25, 0.0, annotatedImage);

    std::ostringstream firstLine;
    firstLine << result.severityTier << " | SHI: " << std::fixed << std::setprecision(2)
              << result.shiScore << " | Conf: " << confidence * 100.0 << "%";
    std::ostringstream secondLine;
    secondLine << "Max W: " << std::fixed << std::setprecision(2) << result.maxWidthMm
               << " mm | Len: " << result.lengthMm << " mm | Density: "
               << result.densityPercent << "%";

    const int fontFace = cv::FONT_HERSHEY_SIMPLEX;
    const int textThickness = 1;
    const double initialFontScale = 0.55;
    int textBaseline = 0;
    const int firstLineWidth =
        cv::getTextSize(firstLine.str(), fontFace, initialFontScale, textThickness, &textBaseline)
            .width;
    const int secondLineWidth =
        cv::getTextSize(secondLine.str(), fontFace, initialFontScale, textThickness, &textBaseline)
            .width;
    const int availableTextWidth = std::max(1, annotatedImage.cols - 24);
    const int widestLine = std::max(firstLineWidth, secondLineWidth);
    const double fontScale = std::max(
        0.20,
        std::min(initialFontScale,
                 initialFontScale * static_cast<double>(availableTextWidth) / widestLine));
    const int firstLineY = std::max(1, std::min(bannerHeight - 4, bannerHeight / 2 - 7));
    const int secondLineY = std::max(1, std::min(bannerHeight - 2, firstLineY + 28));
    const cv::Scalar textColor(255, 255, 255);
    cv::putText(
        annotatedImage,
        firstLine.str(),
        cv::Point(12, firstLineY),
        fontFace,
        fontScale,
        textColor,
        textThickness,
        cv::LINE_AA);
    cv::putText(
        annotatedImage,
        secondLine.str(),
        cv::Point(12, secondLineY),
        fontFace,
        fontScale,
        textColor,
        textThickness,
        cv::LINE_AA);
    return annotatedImage;
}

std::filesystem::path saveAnnotatedImage(const cv::Mat& image) {
    const std::filesystem::path outputPath =
        std::filesystem::absolute(std::filesystem::current_path() / "output_shm.jpg");
    if (!cv::imwrite(outputPath.string(), image)) {
        throw std::runtime_error("Failed to save annotated image: " + outputPath.string());
    }
    std::cout << "Annotated image saved: " << outputPath.string() << '\n';
    return outputPath;
}

std::int64_t currentTimestampUnix() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int severityRank(const std::string& severityTier) {
    if (severityTier == "SEVERE / CRITICAL") {
        return 3;
    }
    if (severityTier == "MODERATE / WARNING") {
        return 2;
    }
    if (severityTier == "HAIRLINE / MONITOR") {
        return 1;
    }
    return 0;
}

void printInspection(
    const FrameAnalysis& analysis,
    const GrowthDelta& growth,
    const std::string& zoneId,
    std::int64_t timestampUnix) {
    std::cout << std::fixed << std::setprecision(3)
              << "Timestamp (UTC epoch): " << timestampUnix << '\n'
              << "Zone: " << zoneId << '\n'
              << "Prediction: " << (analysis.health.isCrack ? "crack" : "no_crack") << '\n'
              << "Confidence: " << analysis.confidence * 100.0 << "%\n"
              << "Inference latency: " << analysis.latencyMilliseconds << " ms\n"
              << "SHI score: " << analysis.health.shiScore << '\n'
              << "Severity: " << analysis.health.severityTier << '\n'
              << "Maximum crack width: " << analysis.health.maxWidthMm << " mm\n"
              << "Average crack width: " << analysis.health.avgWidthMm << " mm\n"
              << "Crack length: " << analysis.health.lengthMm << " mm\n"
              << "Crack density: " << analysis.health.densityPercent << "%\n";
    if (growth.hasHistory) {
        std::cout << "Width delta: " << growth.deltaMaxWidthMm << " mm\n"
                  << "Length delta: " << growth.deltaLengthMm << " mm\n"
                  << "SHI delta: " << growth.deltaShiScore << '\n'
                  << "Width growth rate: " << growth.widthGrowthRateMmPerDay << " mm/day\n";
    } else {
        std::cout << "Growth history: first scan for this zone\n";
    }
    std::cout << "Propagation alert: " << (growth.activePropagationAlert ? "ACTIVE" : "none")
              << "\n\n"
              << std::flush;
}

void exportCsvIfRequested(
    DatabaseManager& database,
    const Options& options,
    const std::filesystem::path& projectRoot) {
    if (!options.exportCsvPath.has_value()) {
        return;
    }
    const std::filesystem::path csvPath =
        resolveProjectDataPath(*options.exportCsvPath, projectRoot, "CSV export");
    if (!database.exportToCsv(csvPath.string())) {
        throw std::runtime_error(database.lastError());
    }
    std::cout << "CSV exported: " << csvPath.string() << '\n';
}

void inspectStillImage(
    const cv::Mat& image,
    const std::string& sourceName,
    const Options& options,
    cv::dnn::Net& net,
    const HealthMonitor& healthMonitor,
    DatabaseManager& database,
    const std::filesystem::path& projectRoot) {
    const FrameAnalysis analysis = analyzeFrame(net, healthMonitor, image);
    const std::int64_t timestampUnix = options.timestampUnix.value_or(currentTimestampUnix());
    const GrowthDelta growth = database.recordInspection(
        options.zoneId,
        sourceName,
        analysis.health,
        timestampUnix,
        options.rateThresholdMmPerDay);
    printInspection(analysis, growth, options.zoneId, timestampUnix);
    const cv::Mat annotatedImage =
        renderAnnotatedImage(image, analysis.health, analysis.confidence);
    saveAnnotatedImage(annotatedImage);
    exportCsvIfRequested(database, options, projectRoot);

    if (!options.noGui) {
        cv::imshow("Dam Crack Classification and SHM", annotatedImage);
        cv::waitKey(0);
    }
}

void inspectVideoStream(
    cv::VideoCapture& capture,
    bool useMediaClock,
    const std::string& sourceName,
    const Options& options,
    cv::dnn::Net& net,
    const HealthMonitor& healthMonitor,
    DatabaseManager& database,
    const std::filesystem::path& projectRoot) {
    const auto streamStart = std::chrono::steady_clock::now();
    auto lastDatabaseLog = streamStart;
    double firstMediaTimeSeconds = 0.0;
    double lastMediaTimeSeconds = -1.0;
    double lastDatabaseLogMediaSeconds = 0.0;
    std::int64_t timestampBase =
        options.timestampUnix.value_or(currentTimestampUnix());
    bool hasLoggedThisRun = false;
    bool processedFrame = false;
    std::uint64_t frameIndex = 0;
    double framesPerSecond = capture.get(cv::CAP_PROP_FPS);
    if (!std::isfinite(framesPerSecond) || framesPerSecond <= 0.0) {
        framesPerSecond = 10.0;
    }

    cv::Mat frame;
    while (capture.read(frame)) {
        if (frame.empty()) {
            continue;
        }
        processedFrame = true;
        const FrameAnalysis analysis = analyzeFrame(net, healthMonitor, frame);
        const auto now = std::chrono::steady_clock::now();
        double streamElapsedSeconds = std::chrono::duration<double>(now - streamStart).count();
        if (useMediaClock) {
            double mediaTimeSeconds = capture.get(cv::CAP_PROP_POS_MSEC) / 1000.0;
            if (!std::isfinite(mediaTimeSeconds) || mediaTimeSeconds < 0.0 ||
                (frameIndex > 0 && mediaTimeSeconds <= lastMediaTimeSeconds)) {
                mediaTimeSeconds = static_cast<double>(frameIndex) / framesPerSecond;
            }
            if (frameIndex == 0) {
                firstMediaTimeSeconds = mediaTimeSeconds;
            }
            lastMediaTimeSeconds = mediaTimeSeconds;
            streamElapsedSeconds = std::max(0.0, mediaTimeSeconds - firstMediaTimeSeconds);
        }
        const std::int64_t timestampUnix =
            timestampBase + static_cast<std::int64_t>(streamElapsedSeconds);

        const std::optional<InspectionRecord> previous =
            database.getLatestForZone(options.zoneId);
        const GrowthDelta preview = database.previewGrowthForZone(
            options.zoneId,
            analysis.health,
            timestampUnix,
            options.rateThresholdMmPerDay);
        const bool severityWorsened =
            previous.has_value() &&
            severityRank(analysis.health.severityTier) > severityRank(previous->severityTier);
        const bool intervalElapsed =
            !hasLoggedThisRun ||
            (useMediaClock
                 ? streamElapsedSeconds - lastDatabaseLogMediaSeconds >=
                       options.logIntervalSeconds
                 : std::chrono::duration<double>(now - lastDatabaseLog).count() >=
                       options.logIntervalSeconds);
        const bool shouldLog =
            intervalElapsed || preview.activePropagationAlert || severityWorsened;

        const cv::Mat annotatedImage =
            renderAnnotatedImage(frame, analysis.health, analysis.confidence);
        if (shouldLog) {
            const GrowthDelta growth = database.recordInspection(
                options.zoneId,
                sourceName,
                analysis.health,
                timestampUnix,
                options.rateThresholdMmPerDay);
            printInspection(analysis, growth, options.zoneId, timestampUnix);
            saveAnnotatedImage(annotatedImage);
            lastDatabaseLog = now;
            lastDatabaseLogMediaSeconds = streamElapsedSeconds;
            hasLoggedThisRun = true;
        }

        if (!options.noGui) {
            cv::imshow("Dam Crack Classification and SHM", annotatedImage);
            const int key = cv::waitKey(1);
            if (key == 27 || key == 'q' || key == 'Q') {
                break;
            }
        }
        ++frameIndex;
    }

    if (!processedFrame) {
        throw std::runtime_error("Video/camera source did not provide any frames: " + sourceName);
    }
    exportCsvIfRequested(database, options, projectRoot);
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const Options options = parseArguments(argc, argv);
        if (options.showHelp) {
            printUsage();
            return 0;
        }

        const std::filesystem::path projectRoot = findProjectRoot(argv[0]);
        const std::filesystem::path databasePath =
            resolveProjectDataPath(options.databasePath, projectRoot, "Database");
        DatabaseManager database(databasePath.string());

        if (options.exportCsvPath.has_value() && !options.sourceExplicit) {
            exportCsvIfRequested(database, options, projectRoot);
            return 0;
        }

        HealthMonitorConfig healthConfig;
        healthConfig.millimetersPerPixel = options.gsdMmPerPixel;
        const HealthMonitor healthMonitor(healthConfig);
        const std::filesystem::path modelPath = projectRoot / "models" / "dam_crack_cls.onnx";
        cv::dnn::Net net = cv::dnn::readNetFromONNX(modelPath.string());
        if (net.empty()) {
            throw std::runtime_error("Failed to load ONNX model: " + modelPath.string());
        }
        net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
        net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);

        if (isCameraIndex(options.source)) {
            const int cameraIndex = std::stoi(options.source);
            cv::VideoCapture capture(cameraIndex);
            if (!capture.isOpened()) {
                throw std::runtime_error("Could not open camera index " + options.source);
            }
            inspectVideoStream(
                capture,
                false,
                "camera:" + options.source,
                options,
                net,
                healthMonitor,
                database,
                projectRoot);
            return 0;
        }

        const std::filesystem::path sourcePath =
            resolveSourcePath(options.source, projectRoot);
        if (!isVideoFile(sourcePath)) {
            const cv::Mat image = cv::imread(sourcePath.string(), cv::IMREAD_COLOR);
            if (!image.empty()) {
                inspectStillImage(
                    image,
                    sourcePath.string(),
                    options,
                    net,
                    healthMonitor,
                    database,
                    projectRoot);
                return 0;
            }
        }

        cv::VideoCapture capture(sourcePath.string());
        if (!capture.isOpened()) {
            throw std::runtime_error("Could not read image or open video source: " +
                                     sourcePath.string());
        }
        inspectVideoStream(
            capture,
            true,
            sourcePath.string(),
            options,
            net,
            healthMonitor,
            database,
            projectRoot);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
