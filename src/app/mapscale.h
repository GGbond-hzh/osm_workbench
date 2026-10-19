#pragma once

#include <cmath>

namespace app {

struct MapScale {
    double meters = 0;
    double pixels = 0;
};

// Ground distance along a parallel, evaluated at the scale bar's latitude.
// Input and output pixels are logical pixels, independent of display DPI.
inline MapScale mapScale(double longitudeDegreesPerPixel, double latitude, double maxPixels)
{
    constexpr double pi = 3.14159265358979323846;
    if (!std::isfinite(longitudeDegreesPerPixel) || !std::isfinite(latitude)
        || !std::isfinite(maxPixels) || longitudeDegreesPerPixel <= 0
        || std::abs(latitude) >= 90 || maxPixels <= 0)
        return {};
    const double metersPerPixel = longitudeDegreesPerPixel * (6371008.8 * pi / 180)
        * std::cos(latitude * pi / 180);
    const double limit = metersPerPixel * maxPixels;
    if (!std::isfinite(limit) || limit <= 0)
        return {};
    const double magnitude = std::pow(10.0, std::floor(std::log10(limit)));
    const double normalized = limit / magnitude;
    const double meters = (normalized >= 5 ? 5 : normalized >= 2 ? 2 : 1) * magnitude;
    return {meters, meters / metersPerPixel};
}

} // namespace app
