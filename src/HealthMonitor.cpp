#include "HealthMonitor.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

void validateConfig(const HealthMonitorConfig& config) {
    if (!std::isfinite(config.millimetersPerPixel) || config.millimetersPerPixel <= 0.0) {
        throw std::invalid_argument("millimetersPerPixel must be finite and greater than zero");
    }
    if (!std::isfinite(config.crackProbabilityThreshold) ||
        config.crackProbabilityThreshold < 0.0f ||
        config.crackProbabilityThreshold > 1.0f) {
        throw std::invalid_argument("crackProbabilityThreshold must be between 0 and 1");
    }
    if (config.adaptiveBlockSize < 3 || config.adaptiveBlockSize % 2 == 0) {
        throw std::invalid_argument("adaptiveBlockSize must be an odd value of at least 3");
    }
    if (!std::isfinite(config.adaptiveConstant) || config.minimumComponentArea < 1) {
        throw std::invalid_argument("Adaptive threshold settings are invalid");
    }
    if (!std::isfinite(config.criticalWidthMm) || config.criticalWidthMm <= 0.0 ||
        !std::isfinite(config.criticalLengthMm) || config.criticalLengthMm <= 0.0 ||
        !std::isfinite(config.criticalDensityPercent) ||
        config.criticalDensityPercent <= 0.0) {
        throw std::invalid_argument("SHI normalization limits must be finite and positive");
    }
    const std::array<double, 3> scoreThresholds = {
        config.safeScoreThreshold,
        config.hairlineScoreThreshold,
        config.moderateScoreThreshold};
    for (double threshold : scoreThresholds) {
        if (!std::isfinite(threshold) || threshold < 0.0 || threshold > 100.0) {
            throw std::invalid_argument("Severity score thresholds must be between 0 and 100");
        }
    }
    if (!(config.safeScoreThreshold > config.hairlineScoreThreshold &&
          config.hairlineScoreThreshold > config.moderateScoreThreshold)) {
        throw std::invalid_argument("Severity score thresholds must be strictly descending");
    }
}

cv::Mat toGrayscale8Bit(const cv::Mat& image) {
    if (image.empty()) {
        throw std::invalid_argument("HealthMonitor cannot analyze an empty image");
    }
    if (image.depth() != CV_8U) {
        throw std::invalid_argument("HealthMonitor expects an 8-bit image");
    }

    cv::Mat grayscale;
    switch (image.channels()) {
        case 1:
            grayscale = image;
            break;
        case 3:
            cv::cvtColor(image, grayscale, cv::COLOR_BGR2GRAY);
            break;
        case 4:
            cv::cvtColor(image, grayscale, cv::COLOR_BGRA2GRAY);
            break;
        default:
            throw std::invalid_argument("HealthMonitor expects a 1-, 3-, or 4-channel image");
    }
    return grayscale;
}

cv::Mat removeSmallComponents(const cv::Mat& binaryMask, int minimumArea) {
    cv::Mat labels;
    cv::Mat statistics;
    cv::Mat centroids;
    const int componentCount = cv::connectedComponentsWithStats(
        binaryMask,
        labels,
        statistics,
        centroids,
        8,
        CV_32S);

    std::vector<uchar> keepComponent(static_cast<std::size_t>(componentCount), 0);
    for (int label = 1; label < componentCount; ++label) {
        if (statistics.at<int>(label, cv::CC_STAT_AREA) >= minimumArea) {
            keepComponent[static_cast<std::size_t>(label)] = 1;
        }
    }

    cv::Mat filteredMask = cv::Mat::zeros(binaryMask.size(), CV_8UC1);
    for (int row = 0; row < labels.rows; ++row) {
        const int* labelRow = labels.ptr<int>(row);
        uchar* outputRow = filteredMask.ptr<uchar>(row);
        for (int column = 0; column < labels.cols; ++column) {
            const int label = labelRow[column];
            if (label > 0 && keepComponent[static_cast<std::size_t>(label)] != 0) {
                outputRow[column] = 255;
            }
        }
    }
    return filteredMask;
}

cv::Mat zhangSuenSkeleton(const cv::Mat& binaryMask) {
    cv::Mat binary;
    cv::compare(binaryMask, 0, binary, cv::CMP_GT);
    binary.convertTo(binary, CV_8U, 1.0 / 255.0);

    cv::Mat padded;
    cv::copyMakeBorder(
        binary,
        padded,
        1,
        1,
        1,
        1,
        cv::BORDER_CONSTANT,
        cv::Scalar(0));

    bool changed;
    do {
        changed = false;
        for (int phase = 0; phase < 2; ++phase) {
            std::vector<cv::Point> pixelsToRemove;
            for (int row = 1; row < padded.rows - 1; ++row) {
                const uchar* previous = padded.ptr<uchar>(row - 1);
                const uchar* current = padded.ptr<uchar>(row);
                const uchar* next = padded.ptr<uchar>(row + 1);
                for (int column = 1; column < padded.cols - 1; ++column) {
                    if (current[column] == 0) {
                        continue;
                    }

                    const std::array<uchar, 8> neighbors = {
                        previous[column],
                        previous[column + 1],
                        current[column + 1],
                        next[column + 1],
                        next[column],
                        next[column - 1],
                        current[column - 1],
                        previous[column - 1]};
                    const int neighborCount = static_cast<int>(
                        std::count(neighbors.begin(), neighbors.end(), static_cast<uchar>(1)));
                    if (neighborCount < 2 || neighborCount > 6) {
                        continue;
                    }

                    int transitions = 0;
                    for (std::size_t index = 0; index < neighbors.size(); ++index) {
                        if (neighbors[index] == 0 &&
                            neighbors[(index + 1) % neighbors.size()] == 1) {
                            ++transitions;
                        }
                    }
                    if (transitions != 1) {
                        continue;
                    }

                    const bool firstCondition =
                        phase == 0
                            ? neighbors[0] * neighbors[2] * neighbors[4] == 0 &&
                                  neighbors[2] * neighbors[4] * neighbors[6] == 0
                            : neighbors[0] * neighbors[2] * neighbors[6] == 0 &&
                                  neighbors[0] * neighbors[4] * neighbors[6] == 0;
                    if (firstCondition) {
                        pixelsToRemove.emplace_back(column, row);
                    }
                }
            }

            if (!pixelsToRemove.empty()) {
                changed = true;
                for (const cv::Point& pixel : pixelsToRemove) {
                    padded.at<uchar>(pixel.y, pixel.x) = 0;
                }
            }
        }
    } while (changed);

    cv::Mat skeleton = padded(cv::Rect(1, 1, binaryMask.cols, binaryMask.rows)).clone();
    skeleton *= 255;
    return skeleton;
}

std::string severityForScore(double score, const HealthMonitorConfig& config) {
    if (score >= config.safeScoreThreshold) {
        return "SAFE";
    }
    if (score >= config.hairlineScoreThreshold) {
        return "HAIRLINE / MONITOR";
    }
    if (score >= config.moderateScoreThreshold) {
        return "MODERATE / WARNING";
    }
    return "SEVERE / CRITICAL";
}

}  // namespace

HealthMonitor::HealthMonitor(HealthMonitorConfig config) : config_(std::move(config)) {
    validateConfig(config_);
}

SHMResult HealthMonitor::analyze(const cv::Mat& image, float crackProbability) const {
    if (!std::isfinite(crackProbability) || crackProbability < 0.0f ||
        crackProbability > 1.0f) {
        throw std::invalid_argument("crackProbability must be finite and between 0 and 1");
    }

    SHMResult result;
    result.crackProbability = crackProbability;
    result.isCrack = crackProbability >= config_.crackProbabilityThreshold;
    const cv::Mat grayscale = toGrayscale8Bit(image);
    if (!result.isCrack) {
        result.binaryMask = cv::Mat::zeros(image.size(), CV_8UC1);
        result.skeletonMask = cv::Mat::zeros(image.size(), CV_8UC1);
        return result;
    }

    const int smallestDimension = std::min(grayscale.rows, grayscale.cols);
    if (smallestDimension < 3) {
        throw std::invalid_argument("Image dimensions must be at least 3 by 3");
    }
    int blockSize = std::min(config_.adaptiveBlockSize, smallestDimension);
    if (blockSize % 2 == 0) {
        --blockSize;
    }

    cv::Mat thresholdMask;
    cv::adaptiveThreshold(
        grayscale,
        thresholdMask,
        255,
        cv::ADAPTIVE_THRESH_GAUSSIAN_C,
        cv::THRESH_BINARY_INV,
        blockSize,
        config_.adaptiveConstant);
    result.binaryMask = removeSmallComponents(thresholdMask, config_.minimumComponentArea);
    result.skeletonMask = zhangSuenSkeleton(result.binaryMask);

    const int foregroundPixelCount = cv::countNonZero(result.binaryMask);
    const int skeletonPixelCount = cv::countNonZero(result.skeletonMask);
    result.densityPercent =
        100.0 * static_cast<double>(foregroundPixelCount) /
        static_cast<double>(result.binaryMask.total());
    result.lengthMm = static_cast<double>(skeletonPixelCount) * config_.millimetersPerPixel;

    if (skeletonPixelCount > 0) {
        cv::Mat distanceMap;
        cv::distanceTransform(
            result.binaryMask,
            distanceMap,
            cv::DIST_L2,
            cv::DIST_MASK_PRECISE);

        double widthSumMm = 0.0;
        for (int row = 0; row < result.skeletonMask.rows; ++row) {
            const uchar* skeletonRow = result.skeletonMask.ptr<uchar>(row);
            const float* distanceRow = distanceMap.ptr<float>(row);
            for (int column = 0; column < result.skeletonMask.cols; ++column) {
                if (skeletonRow[column] == 0) {
                    continue;
                }
                const double widthMm =
                    2.0 * static_cast<double>(distanceRow[column]) * config_.millimetersPerPixel;
                result.maxWidthMm = std::max(result.maxWidthMm, widthMm);
                widthSumMm += widthMm;
            }
        }
        result.avgWidthMm = widthSumMm / static_cast<double>(skeletonPixelCount);
    }

    const double widthRisk = std::clamp(result.maxWidthMm / config_.criticalWidthMm, 0.0, 1.0);
    const double lengthRisk = std::clamp(result.lengthMm / config_.criticalLengthMm, 0.0, 1.0);
    const double densityRisk =
        std::clamp(result.densityPercent / config_.criticalDensityPercent, 0.0, 1.0);
    // The baseline SHI weights maximum width, length and density risks at 50/30/20%.
    const double combinedRisk = 0.50 * widthRisk + 0.30 * lengthRisk + 0.20 * densityRisk;
    result.shiScore = std::clamp(100.0 * (1.0 - combinedRisk), 0.0, 100.0);
    result.severityTier = severityForScore(result.shiScore, config_);
    return result;
}
