#pragma once
// Colour maths for the player: levels, white balance and the camera matrices stored in MCRAW files.

#include "player_media.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace player {

using Mat3 = std::array<double, 9>;

inline Mat3 identity() { return {1, 0, 0, 0, 1, 0, 0, 0, 1}; }
inline Mat3 diagonal(double a, double b, double c) { return {a, 0, 0, 0, b, 0, 0, 0, c}; }
inline Mat3 multiply(const Mat3& a, const Mat3& b) {
    Mat3 out{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k) out[r * 3 + c] += a[r * 3 + k] * b[k * 3 + c];
    return out;
}
inline std::array<double, 3> multiply(const Mat3& m, const std::array<double, 3>& v) {
    return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2], m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
}
inline bool invert(const Mat3& m, Mat3& out) {
    const double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (std::abs(det) < 1e-12) return false;
    const double d = 1.0 / det;
    out = {(m[4] * m[8] - m[5] * m[7]) * d, (m[2] * m[7] - m[1] * m[8]) * d, (m[1] * m[5] - m[2] * m[4]) * d,
           (m[5] * m[6] - m[3] * m[8]) * d, (m[0] * m[8] - m[2] * m[6]) * d, (m[2] * m[3] - m[0] * m[5]) * d,
           (m[3] * m[7] - m[4] * m[6]) * d, (m[1] * m[6] - m[0] * m[7]) * d, (m[0] * m[4] - m[1] * m[3]) * d};
    return true;
}

enum class LevelMode { Auto, Bits10, Bits12, Bits14, Bits16, Custom };
enum class MatrixMode { Forward, Color, Off };
enum class ToneMode { Natural, Rec709, Log };

struct Levels {
    std::array<float, 4> black{64, 64, 64, 64};
    float white = 1023;
};

inline int bitDepth(float white) {
    return white <= 1023.5f ? 10 : white <= 4095.5f ? 12 : white <= 16383.5f ? 14 : 16;
}

inline Levels presetLevels(int bits) {
    Levels levels;
    levels.white = (float)((1 << bits) - 1);
    levels.black.fill((float)(1 << (bits - 4)));
    return levels;
}

// White level that fits the recorded data. Files from high dynamic range sensor modes often
// report a 10-bit white level although their samples and black level use 12 or more bits.
inline float detectWhite(const ClipInfo& clip, const FrameMeta& meta, int peak) {
    float white = meta.hasWhite ? meta.white : clip.white;
    if (white < 1) white = 1023;
    const float black = meta.hasBlack ? meta.black[0] : clip.black[0];
    if (peak > white * 1.5f) white = peak <= 4095 ? 4095.0f : peak <= 16383 ? 16383.0f : 65535.0f;
    if (black > white * 0.2f)
        for (int bits : {12, 14, 16})
            if (black <= (float)(1 << (bits - 4)) * 1.5f) { white = std::max(white, (float)((1 << bits) - 1)); break; }
    return white;
}

inline Levels autoLevels(const ClipInfo& clip, const FrameMeta& meta, float white) {
    Levels levels;
    levels.white = white;
    levels.black = meta.hasBlack ? meta.black : clip.black;
    const float expected = (white + 1.0f) / 16.0f;
    const float recorded = (meta.hasWhite ? meta.white : clip.white) + 1.0f;
    // Bring a black level given for a lower bit depth to the scale of the data.
    if (recorded < white && levels.black[0] < expected * 0.4f)
        for (float& value : levels.black) value *= (white + 1.0f) / recorded;
    for (float& value : levels.black) value = std::clamp(value, 0.0f, white * 0.9f);
    return levels;
}

struct ColorSolution {
    std::array<float, 3> gains{1, 1, 1};  // white balance, smallest gain is 1
    Mat3 matrix = identity();             // balanced camera RGB to linear sRGB
    double temperature = 0;
    bool usedForward = false, usedColor = false;
};

inline double illuminantTemperature(std::string name, double fallback) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (name == "standarda" || name == "a" || name == "tungsten") return 2856;
    if (name == "standardb" || name == "b") return 4874;
    if (name == "standardc" || name == "c") return 6774;
    if (name == "d50") return 5003;
    if (name == "d55" || name == "daylight" || name == "flash") return 5503;
    if (name == "d65" || name == "cloudyweather") return 6504;
    if (name == "d75" || name == "shade") return 7504;
    if (name.find("fluorescent") != std::string::npos) return 4230;
    return fallback;
}

inline ColorSolution solveColor(const ClipInfo& clip, const FrameMeta& meta, MatrixMode mode) {
    ColorSolution out;
    const std::array<double, 3> neutral{meta.neutral[0], meta.neutral[1], meta.neutral[2]};
    const double top = std::max({neutral[0], neutral[1], neutral[2]});
    for (int i = 0; i < 3; ++i) out.gains[i] = (float)(top / neutral[i]);

    auto load = [](const std::vector<float>& source, Mat3& m) {
        if (source.size() < 9) return false;
        double sum = 0;
        for (int i = 0; i < 9; ++i) { m[i] = source[i]; sum += std::abs(m[i]); }
        return sum > 1e-6;
    };
    Mat3 color1, color2, forward1, forward2, calibration1 = identity(), calibration2 = identity();
    bool hasColor1 = load(clip.colorMatrix1, color1), hasColor2 = load(clip.colorMatrix2, color2);
    bool hasForward1 = load(clip.forwardMatrix1, forward1), hasForward2 = load(clip.forwardMatrix2, forward2);
    if (!load(clip.calibration1, calibration1)) calibration1 = identity();
    if (!load(clip.calibration2, calibration2)) calibration2 = calibration1;
    if (!hasColor1 && hasColor2) { color1 = color2; hasColor1 = true; }
    if (!hasColor2) color2 = color1;
    if (!hasForward1 && hasForward2) { forward1 = forward2; hasForward1 = true; }
    if (!hasForward2) forward2 = forward1;

    const double t1 = illuminantTemperature(clip.illuminant1, 6504), t2 = illuminantTemperature(clip.illuminant2, 2856);
    auto blend = [](const Mat3& a, const Mat3& b, double weight) {
        Mat3 m;
        for (int i = 0; i < 9; ++i) m[i] = a[i] * weight + b[i] * (1 - weight);
        return m;
    };
    auto weightFor = [&](double temperature) {
        if (std::abs(t1 - t2) < 1) return 1.0;
        return std::clamp((1 / temperature - 1 / t2) / (1 / t1 - 1 / t2), 0.0, 1.0);
    };
    // The scene temperature selects the mix of both calibration matrices, as in the DNG specification.
    double temperature = 5000, weight = weightFor(temperature);
    std::array<double, 3> whiteXyz{0.9642, 1, 0.8251};
    if (hasColor1) {
        for (int i = 0; i < 12; ++i) {
            weight = weightFor(temperature);
            Mat3 inverse;
            if (!invert(multiply(blend(calibration1, calibration2, weight), blend(color1, color2, weight)), inverse)) break;
            whiteXyz = multiply(inverse, neutral);
            const double sum = whiteXyz[0] + whiteXyz[1] + whiteXyz[2];
            if (!(sum > 1e-9)) break;
            const double x = whiteXyz[0] / sum, y = whiteXyz[1] / sum;
            const double n = (x - 0.3320) / (0.1858 - y);
            const double next = std::clamp(449 * n * n * n + 3525 * n * n + 6823.3 * n + 5520.33, 1800.0, 15000.0);
            const bool settled = std::abs(next - temperature) < 1;
            temperature = next;
            if (settled) break;
        }
        weight = weightFor(temperature);
        out.temperature = temperature;
    }

    static const Mat3 d50ToSrgb{3.1338561, -1.6168667, -0.4906146, -0.9787684, 1.9161415, 0.0334540, 0.0719453, -0.2289914, 1.4052427};
    const Mat3 balancedToCamera = diagonal(neutral[0], neutral[1], neutral[2]);
    const Mat3 calibration = blend(calibration1, calibration2, weight);
    if (mode == MatrixMode::Forward && !hasForward1) mode = MatrixMode::Color;
    if (mode == MatrixMode::Color && !hasColor1) mode = hasForward1 ? MatrixMode::Forward : MatrixMode::Off;
    if (mode == MatrixMode::Forward) {
        Mat3 forward = blend(forward1, forward2, weight), inverse;
        // Rows add up to the D50 white point so neutral stays neutral.
        const double d50[3] = {0.9642, 1.0, 0.8251};
        for (int r = 0; r < 3; ++r) {
            const double sum = forward[r * 3] + forward[r * 3 + 1] + forward[r * 3 + 2];
            if (std::abs(sum) > 1e-6) for (int c = 0; c < 3; ++c) forward[r * 3 + c] *= d50[r] / sum;
        }
        if (invert(calibration, inverse)) {
            const auto reference = multiply(inverse, neutral);
            const Mat3 scale = diagonal(1 / reference[0], 1 / reference[1], 1 / reference[2]);
            out.matrix = multiply(d50ToSrgb, multiply(forward, multiply(scale, multiply(inverse, balancedToCamera))));
            out.usedForward = true;
        }
    } else if (mode == MatrixMode::Color) {
        Mat3 inverse;
        if (invert(multiply(calibration, blend(color1, color2, weight)), inverse) && whiteXyz[1] > 1e-6) {
            static const Mat3 bradford{0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296};
            static const Mat3 bradfordInverse{0.9869929, -0.1470543, 0.1599627, 0.4323053, 0.5183603, 0.0492912, -0.0085287, 0.0400428, 0.9684867};
            whiteXyz = multiply(inverse, neutral);
            const double luminance = whiteXyz[1];
            for (double& value : whiteXyz) value /= luminance;
            const auto from = multiply(bradford, whiteXyz), to = multiply(bradford, std::array<double, 3>{0.9642, 1, 0.8251});
            const Mat3 adapt = multiply(bradfordInverse, multiply(diagonal(to[0] / from[0], to[1] / from[1], to[2] / from[2]), bradford));
            out.matrix = multiply(d50ToSrgb, multiply(adapt, multiply(inverse, balancedToCamera)));
            for (double& value : out.matrix) value /= luminance;
            out.usedColor = true;
        }
    }
    return out;
}

// Rotation in clockwise degrees. Portrait clips report orientation 0 and rely on the sensor
// orientation, landscape clips report 2.
inline int displayRotation(const ClipInfo& clip, const FrameMeta& meta) {
    const bool storedLandscape = meta.width >= meta.height;
    if (storedLandscape && meta.originalHeight > meta.originalWidth) return clip.sensorOrientation ? clip.sensorOrientation % 360 : 90;
    switch (meta.orientation) {
    case 0: return clip.sensorOrientation % 360;
    case 3: return 180;
    case 6: return 90;
    case 8: return 270;
    default: return 0;
    }
}

} // namespace player
