// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/camera/camera_path.h"

#include <algorithm>

namespace sh::camera {

namespace {

constexpr int kPieces = 8;
constexpr std::int32_t kAhead = 4 * 4096;

std::int64_t root(std::int64_t v) {
    if (v <= 0) return 0;
    std::int64_t r = 0, bit = std::int64_t{1} << 62;
    while (bit > v) bit >>= 2;
    for (; bit != 0; bit >>= 2) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
    }
    return r;
}

std::int32_t piece_length(const Vec3& a, const Vec3& b) {
    const std::int64_t x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
    return static_cast<std::int32_t>(root(x * x + y * y + z * z));
}

Vec3 between(const Vec3& a, const Vec3& b, std::int64_t part, std::int64_t whole) {
    if (whole <= 0) return a;
    return {static_cast<std::int32_t>(a.x + (b.x - a.x) * part / whole),
            static_cast<std::int32_t>(a.y + (b.y - a.y) * part / whole),
            static_cast<std::int32_t>(a.z + (b.z - a.z) * part / whole)};
}

// The point `along` the line from its start, and past its end along its last piece.
Vec3 point_along(const std::vector<Vec3>& line, std::int64_t along) {
    if (along <= 0) return line.front();
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        const std::int32_t far = piece_length(line[i], line[i + 1]);
        if (along <= far) return between(line[i], line[i + 1], along, far);
        along -= far;
    }
    const Vec3& a = line[line.size() - 2];
    const Vec3& b = line.back();
    const std::int32_t far = piece_length(a, b);
    return far > 0 ? between(a, b, far + along, far) : b;
}

}  // namespace

std::vector<Vec3> path_line(const std::vector<Vec3>& points, bool smooth) {
    if (!smooth || points.size() < 3) return points;
    std::vector<Vec3> line;
    line.reserve((points.size() - 1) * kPieces + 1);
    const auto at = [&points](std::size_t i, int step) {
        const std::size_t last = points.size() - 1;
        const std::size_t j = step < 0 ? (i == 0 ? 0 : i - 1) : std::min(i + static_cast<std::size_t>(step), last);
        return points[j];
    };
    // A curve that passes through every point (Catmull-Rom), in whole numbers: k of kPieces along a span.
    const auto blend = [](std::int64_t p0, std::int64_t p1, std::int64_t p2, std::int64_t p3, std::int64_t k) {
        const std::int64_t n = kPieces;
        const std::int64_t sum = 2 * p1 * n * n * n + (p2 - p0) * k * n * n +
                                 (2 * p0 - 5 * p1 + 4 * p2 - p3) * k * k * n + (3 * p1 - p0 - 3 * p2 + p3) * k * k * k;
        return static_cast<std::int32_t>(sum / (2 * n * n * n));
    };
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const Vec3 p0 = at(i, -1), p1 = points[i], p2 = points[i + 1], p3 = at(i, 2);
        for (int k = 0; k < kPieces; ++k)
            line.push_back(
                {blend(p0.x, p1.x, p2.x, p3.x, k), blend(p0.y, p1.y, p2.y, p3.y, k), blend(p0.z, p1.z, p2.z, p3.z, k)});
    }
    line.push_back(points.back());
    return line;
}

PathPlace path_place(const PathShot& path, std::int32_t x, std::int32_t z) {
    const std::vector<Vec3>& line = path.line;
    PathPlace out;
    if (line.empty()) return out;
    if (line.size() == 1) {
        out.at = out.ahead = line.front();
        return out;
    }
    std::int64_t best = -1, best_along = 0, walked = 0;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        const Vec3& a = line[i];
        const Vec3& b = line[i + 1];
        const std::int64_t dx = b.x - a.x, dz = b.z - a.z;
        const std::int64_t flat = dx * dx + dz * dz;
        std::int64_t part = flat > 0 ? ((x - a.x) * dx + (z - a.z) * dz) * 4096 / flat : 0;
        part = std::clamp<std::int64_t>(part, 0, 4096);
        const std::int64_t px = a.x + dx * part / 4096 - x, pz = a.z + dz * part / 4096 - z;
        const std::int64_t far = px * px + pz * pz;
        const std::int32_t length = piece_length(a, b);
        // The first of equally near places is kept: the earlier one along the line.
        if (best < 0 || far < best) {
            best = far;
            best_along = walked + length * part / 4096;
        }
        walked += length;
    }
    const std::int64_t along = std::max<std::int64_t>(best_along - path.behind, 0);
    out.at = point_along(line, along);
    out.ahead = point_along(line, along + kAhead);
    return out;
}

}  // namespace sh::camera
