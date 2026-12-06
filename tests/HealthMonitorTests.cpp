#include "HealthMonitor.hpp"

#include <opencv2/imgproc.hpp>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

}  // namespace

int main() {
    try {
        HealthMonitorConfig config;
        config.millimetersPerPixel = 0.25;
        config.minimumComponentArea = 1;
        const HealthMonitor monitor(config);

        const cv::Mat concrete(101, 101, CV_8UC3, cv::Scalar(180, 180, 180));
        const SHMResult noCrack = monitor.analyze(concrete, 0.2F);
        require(!noCrack.isCrack, "Below-threshold probability must not indicate a crack");
        require(noCrack.binaryMask.size() == concrete.size(), "No-crack mask size mismatch");
        require(cv::countNonZero(noCrack.binaryMask) == 0, "No-crack mask must be empty");
        require(noCrack.shiScore == 100.0 && noCrack.severityTier == "SAFE",
                "No-crack result must be safe");

        cv::Mat crackedConcrete = concrete.clone();
        cv::line(
            crackedConcrete,
            cv::Point(50, 15),
            cv::Point(50, 85),
            cv::Scalar(0, 0, 0),
            5);
        const SHMResult crack = monitor.analyze(crackedConcrete, 0.95F);
        require(crack.isCrack, "Above-threshold probability must indicate a crack");
        require(crack.crackProbability == 0.95F, "Crack probability was not preserved");
        require(cv::countNonZero(crack.binaryMask) > 0, "Crack mask must contain foreground");
        require(cv::countNonZero(crack.skeletonMask) > 0, "Crack skeleton must not be empty");
        require(cv::countNonZero(crack.skeletonMask) <= cv::countNonZero(crack.binaryMask),
                "Skeleton must not contain more pixels than the binary mask");
        require(crack.maxWidthMm > 0.0 && crack.avgWidthMm > 0.0,
                "Crack widths must be positive");
        require(crack.lengthMm > 0.0 && crack.densityPercent > 0.0,
                "Crack length and density must be positive");

        bool invalidScaleRejected = false;
        try {
            HealthMonitorConfig invalidConfig;
            invalidConfig.millimetersPerPixel = 0.0;
            HealthMonitor invalidMonitor(invalidConfig);
        } catch (const std::invalid_argument&) {
            invalidScaleRejected = true;
        }
        require(invalidScaleRejected, "A zero calibration scale must be rejected");

        std::cout << "HealthMonitor tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << "HealthMonitor test failure: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
