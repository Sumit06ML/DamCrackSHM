#pragma once

#include <opencv2/core.hpp>

#include <string>

struct SHMResult {
    bool isCrack = false;
    float crackProbability = 0.0f;
    double maxWidthMm = 0.0;
    double avgWidthMm = 0.0;
    double lengthMm = 0.0;
    double densityPercent = 0.0;
    double shiScore = 100.0;
    std::string severityTier = "SAFE";
    cv::Mat binaryMask;
    cv::Mat skeletonMask;
};

struct HealthMonitorConfig {
    // Must come from camera/scene calibration for physical measurements.
    double millimetersPerPixel = 0.0;
    float crackProbabilityThreshold = 0.5f;
    int adaptiveBlockSize = 31;
    double adaptiveConstant = 7.0;
    int minimumComponentArea = 3;
    double criticalWidthMm = 5.0;
    double criticalLengthMm = 1000.0;
    double criticalDensityPercent = 5.0;
    double safeScoreThreshold = 85.0;
    double hairlineScoreThreshold = 65.0;
    double moderateScoreThreshold = 40.0;
};

class HealthMonitor {
public:
    explicit HealthMonitor(HealthMonitorConfig config);

    SHMResult analyze(const cv::Mat& image, float crackProbability) const;

private:
    HealthMonitorConfig config_;
};
