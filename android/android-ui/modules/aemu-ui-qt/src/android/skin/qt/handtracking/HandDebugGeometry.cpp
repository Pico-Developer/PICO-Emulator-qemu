#include "android/skin/qt/handtracking/HandDebugGeometry.h"

#include <QPointF>

#include <algorithm>
#include <cmath>
#include <vector>

#include "android/skin/qt/handtracking/HandAlgWire.h"

namespace handtracking {

namespace {

constexpr double kTriangleDenomEpsilon = 1e-12;
constexpr double kBarycentricEpsilon = 1e-9;
constexpr double kDepthEpsilon = 1e-9;
constexpr double kRectangleEdgeEpsilon = 1e-9;
constexpr double kRectangleSideEpsilon = 1e-9;

struct RotatedRectExtents {
    bool valid = false;
    double width = 0.0;
    double height = 0.0;
};

bool IsFiniteDebugPoint2D(const QVector3D& point) {
    return std::isfinite(point.x()) && std::isfinite(point.y());
}

bool IsFiniteDebugPoint3D(const QVector3D& point) {
    return IsFiniteDebugPoint2D(point) && std::isfinite(point.z());
}

bool Has3DLandmark(const QVector<QVector3D>& points, int index) {
    return index >= 0 && index < points.size() &&
           IsFiniteDebugPoint3D(points[index]);
}

bool IsThumbOccludedByTriangle(const QVector<QVector3D>& points,
                               int indexA,
                               int indexB,
                               int indexC) {
    if (!Has3DLandmark(points, indexA) ||
        !Has3DLandmark(points, indexB) ||
        !Has3DLandmark(points, indexC)) {
        return false;
    }

    const QVector3D& a = points[indexA];
    const QVector3D& b = points[indexB];
    const QVector3D& c = points[indexC];
    const double denom =
            (b.y() - c.y()) * (a.x() - c.x()) +
            (c.x() - b.x()) * (a.y() - c.y());
    if (std::abs(denom) < kTriangleDenomEpsilon) {
        return false;
    }

    static constexpr int kThumbNodes[] = {
            THUMB_MCP,
            THUMB_IP,
            THUMB_TIP,
    };
    for (int node : kThumbNodes) {
        if (!Has3DLandmark(points, node)) {
            return false;
        }
        const QVector3D& p = points[node];
        const double u =
                ((b.y() - c.y()) * (p.x() - c.x()) +
                 (c.x() - b.x()) * (p.y() - c.y())) /
                denom;
        const double v =
                ((c.y() - a.y()) * (p.x() - c.x()) +
                 (a.x() - c.x()) * (p.y() - c.y())) /
                denom;
        const double w = 1.0 - u - v;
        if (u >= -kBarycentricEpsilon &&
            v >= -kBarycentricEpsilon &&
            w >= -kBarycentricEpsilon) {
            const double planeZ = u * a.z() + v * b.z() + w * c.z();
            if (p.z() > planeZ + kDepthEpsilon) {
                return true;
            }
        }
    }
    return false;
}

bool IsThumbOccludedByPalm(const QVector<QVector3D>& points) {
    static constexpr int kOcclusionTriangles[][3] = {
            {INDEX_FINGER_TIP, PINKY_MCP, INDEX_FINGER_MCP},
            {INDEX_FINGER_PIP, INDEX_FINGER_DIP, INDEX_FINGER_MCP},
            {INDEX_FINGER_DIP, INDEX_FINGER_TIP, INDEX_FINGER_MCP},
    };
    for (const auto& triangle : kOcclusionTriangles) {
        if (IsThumbOccludedByTriangle(points,
                                      triangle[0],
                                      triangle[1],
                                      triangle[2])) {
            return true;
        }
    }
    return false;
}

std::vector<QPointF> BuildPixelPoints(const QVector<QVector3D>& points,
                                      int frameWidth,
                                      int frameHeight) {
    std::vector<QPointF> pixelPoints;
    pixelPoints.reserve(points.size());
    for (const QVector3D& point : points) {
        if (!IsFiniteDebugPoint2D(point)) {
            continue;
        }
        pixelPoints.emplace_back(point.x() * frameWidth,
                                 point.y() * frameHeight);
    }
    return pixelPoints;
}

double CrossProduct(const QPointF& o, const QPointF& a, const QPointF& b) {
    return (a.x() - o.x()) * (b.y() - o.y()) -
           (a.y() - o.y()) * (b.x() - o.x());
}

std::vector<QPointF> BuildConvexHull(std::vector<QPointF>& pixelPoints) {
    std::sort(pixelPoints.begin(),
              pixelPoints.end(),
              [](const QPointF& a, const QPointF& b) {
                  if (a.x() == b.x()) {
                      return a.y() < b.y();
                  }
                  return a.x() < b.x();
              });
    std::vector<QPointF> hull;
    hull.reserve(pixelPoints.size() * 2);
    for (const QPointF& point : pixelPoints) {
        while (hull.size() >= 2 &&
               CrossProduct(hull[hull.size() - 2], hull.back(), point) <=
                       0.0) {
            hull.pop_back();
        }
        hull.push_back(point);
    }
    const size_t lowerHullSize = hull.size();
    for (auto it = pixelPoints.rbegin(); it != pixelPoints.rend(); ++it) {
        while (hull.size() > lowerHullSize &&
               CrossProduct(hull[hull.size() - 2], hull.back(), *it) <=
                       0.0) {
            hull.pop_back();
        }
        hull.push_back(*it);
    }
    if (!hull.empty()) {
        hull.pop_back();
    }
    return hull;
}

double ProjectPoint(const QPointF& point, double x, double y) {
    return point.x() * x + point.y() * y;
}

RotatedRectExtents BoundingRectForAxis(const std::vector<QPointF>& points,
                                       double axisX,
                                       double axisY) {
    const double normalX = -axisY;
    const double normalY = axisX;

    double minAxis = ProjectPoint(points[0], axisX, axisY);
    double maxAxis = minAxis;
    double minNormal = ProjectPoint(points[0], normalX, normalY);
    double maxNormal = minNormal;
    for (const QPointF& point : points) {
        const double axisProjection = ProjectPoint(point, axisX, axisY);
        const double normalProjection = ProjectPoint(point, normalX, normalY);
        minAxis = std::min(minAxis, axisProjection);
        maxAxis = std::max(maxAxis, axisProjection);
        minNormal = std::min(minNormal, normalProjection);
        maxNormal = std::max(maxNormal, normalProjection);
    }

    RotatedRectExtents extents;
    extents.valid = true;
    extents.width = maxAxis - minAxis;
    extents.height = maxNormal - minNormal;
    return extents;
}

RotatedRectExtents MinAreaRectExtents(const std::vector<QPointF>& points,
                                      const std::vector<QPointF>& hull) {
    RotatedRectExtents best;
    double bestArea = 0.0;
    for (size_t i = 0; i < hull.size(); ++i) {
        const QPointF& a = hull[i];
        const QPointF& b = hull[(i + 1) % hull.size()];
        const double dx = b.x() - a.x();
        const double dy = b.y() - a.y();
        const double edgeLength = std::hypot(dx, dy);
        if (edgeLength <= kRectangleEdgeEpsilon) {
            continue;
        }

        const double axisX = dx / edgeLength;
        const double axisY = dy / edgeLength;
        const RotatedRectExtents candidate =
                BoundingRectForAxis(points, axisX, axisY);
        const double area = candidate.width * candidate.height;
        if (!best.valid || area < bestArea) {
            best = candidate;
            bestArea = area;
        }
    }
    return best;
}

double AspectRatioForRect(const RotatedRectExtents& rect) {
    if (!rect.valid) {
        return 1.0;
    }

    const double minSide = std::min(rect.width, rect.height);
    if (minSide < kRectangleSideEpsilon) {
        return 1.0;
    }
    return std::max(rect.width, rect.height) / minSide;
}

double HandAspectRatio(const QVector<QVector3D>& points,
                       int frameWidth,
                       int frameHeight) {
    if (frameWidth <= 0 || frameHeight <= 0) {
        return 1.0;
    }

    std::vector<QPointF> pixelPoints =
            BuildPixelPoints(points, frameWidth, frameHeight);
    if (pixelPoints.size() < 3) {
        return 1.0;
    }

    const std::vector<QPointF> hull = BuildConvexHull(pixelPoints);
    if (hull.size() < 3) {
        return 1.0;
    }

    return AspectRatioForRect(MinAreaRectExtents(pixelPoints, hull));
}

}  // namespace

bool IsHandTooHorizontal(const QVector<QVector3D>& normalizedLandmarks,
                         int frameWidth,
                         int frameHeight,
                         double aspectRatioThreshold) {
    return HandAspectRatio(normalizedLandmarks, frameWidth, frameHeight) >
           aspectRatioThreshold;
}

bool IsThumbIndexOverlapped(const QVector<QVector3D>& normalizedLandmarks,
                            int frameWidth,
                            int frameHeight,
                            double aspectRatioThreshold) {
    if (IsHandTooHorizontal(normalizedLandmarks,
                            frameWidth,
                            frameHeight,
                            aspectRatioThreshold)) {
        return false;
    }
    return IsThumbOccludedByPalm(normalizedLandmarks);
}

}  // namespace handtracking
