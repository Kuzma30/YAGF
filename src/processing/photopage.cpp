// Photographed pages: the page found and drawn square on (perspective), and
// text lines curved near a book's spine made straight (line warp). The same
// methods as the Cuneiform Android app's PageFinder and Dewarper.
#include "imageprocessor.h"

#include <QPolygonF>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace yagf::processing {
namespace {

int otsu(const std::array<int, 256> &hist)
{
    long long total = 0, sum = 0;
    for (int i = 0; i < 256; ++i) { total += hist[i]; sum += (long long) i * hist[i]; }
    long long below = 0, sumBelow = 0;
    double best = -1;
    int threshold = 127;
    for (int t = 0; t < 255; ++t) {
        below += hist[t];
        sumBelow += (long long) t * hist[t];
        const long long above = total - below;
        if (!below || !above) continue;
        const double mb = double(sumBelow) / below, ma = double(sum - sumBelow) / above;
        const double between = double(below) * above * (mb - ma) * (mb - ma);
        if (between > best) { best = between; threshold = t; }
    }
    return threshold;
}

// ---------------------------------------------------------------- the page

// Every side runs along the page's edge: the page just inside it, the table
// just outside, nearly all the way (a corner lost in shadow is no corner).
bool onEdges(const std::array<QPoint, 4> &c, const std::vector<char> &outside, int sw, int sh)
{
    const auto isOutside = [&](double x, double y) {
        const int ix = qRound(x), iy = qRound(y);
        return ix < 0 || iy < 0 || ix >= sw || iy >= sh || outside[iy * sw + ix];
    };
    double mx = 0, my = 0;
    for (const auto &p : c) { mx += p.x() / 4.; my += p.y() / 4.; }
    const int gap = std::max(2, std::min(sw, sh) / 100);
    for (int i = 0; i < 4; ++i) {
        const auto a = c[i], b = c[(i + 1) % 4];
        const double dx = b.x() - a.x(), dy = b.y() - a.y(), length = std::hypot(dx, dy);
        if (length < 8) return false;
        double nx = dy / length, ny = -dx / length;
        if (((a.x() + b.x()) / 2. - mx) * nx + ((a.y() + b.y()) / 2. - my) * ny < 0) { nx = -nx; ny = -ny; }
        int good = 0;
        constexpr int samples = 40;
        for (int s = 0; s < samples; ++s) {
            const double f = .1 + .8 * s / (samples - 1), x = a.x() + dx * f, y = a.y() + dy * f;
            if (isOutside(x + nx * gap, y + ny * gap) && !isOutside(x - nx * gap, y - ny * gap)) ++good;
        }
        if (good < samples * .85) return false;
    }
    return true;
}

// A convex four-sided page that its bright part fills, no angle far from square.
bool plausible(const QPolygonF &q, double area, QSizeF image)
{
    double quadArea = 0;
    int sign = 0;
    for (int i = 0; i < 4; ++i) {
        const auto a = q[i], b = q[(i + 1) % 4], c = q[(i + 2) % 4];
        quadArea += a.x() * b.y() - b.x() * a.y();
        const double cross = (b.x() - a.x()) * (c.y() - b.y()) - (b.y() - a.y()) * (c.x() - b.x());
        const int s = cross > 0 ? 1 : cross < 0 ? -1 : 0;
        if (!s || (sign && s != sign)) return false;
        sign = s;
        const QPointF u = a - b, v = c - b;
        const double cos = QPointF::dotProduct(u, v) / std::sqrt(QPointF::dotProduct(u, u) * QPointF::dotProduct(v, v));
        if (std::abs(cos) > std::cos(50 * M_PI / 180)) return false;
    }
    quadArea = std::abs(quadArea) / 2;
    return quadArea > .2 * image.width() * image.height() && area > .92 * quadArea && area < 1.08 * quadArea;
}

// The page's width over its height from the corners of its photo and the
// camera's focal length (Zhang and He, "Whiteboard scanning and image
// enhancement", 2007), the principal point at the photo's centre; 0 when
// the corners do not give one.
double trueRatio(const QPolygonF &q, QSizeF image)
{
    using V = std::array<double, 3>;
    const auto cross = [](V a, V b) { return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; };
    const auto dot = [](V a, V b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const double u0 = image.width() / 2, v0 = image.height() / 2;
    const V m1{q[0].x() - u0, q[0].y() - v0, 1}, m2{q[1].x() - u0, q[1].y() - v0, 1};
    const V m3{q[3].x() - u0, q[3].y() - v0, 1}, m4{q[2].x() - u0, q[2].y() - v0, 1};
    const double k2 = dot(cross(m1, m4), m3) / dot(cross(m2, m4), m3);
    const double k3 = dot(cross(m1, m4), m2) / dot(cross(m3, m4), m2);
    const V n2{k2 * m2[0] - m1[0], k2 * m2[1] - m1[1], k2 * m2[2] - m1[2]};
    const V n3{k3 * m3[0] - m1[0], k3 * m3[1] - m1[1], k3 * m3[2] - m1[2]};
    const double f2 = -(n2[0] * n3[0] + n2[1] * n3[1]) / (n2[2] * n3[2]);
    if (!(f2 > 0) || !std::isfinite(f2)) return 0;
    const double f = std::sqrt(f2), side = std::max(image.width(), image.height());
    if (f < .3 * side || f > 5 * side) return 0;
    const double a = (n2[0] * n2[0] + n2[1] * n2[1]) / f2 + n2[2] * n2[2];
    const double b = (n3[0] * n3[0] + n3[1] * n3[1]) / f2 + n3[2] * n3[2];
    const double ratio = std::sqrt(a / b);
    return ratio > .2 && ratio < 5 ? ratio : 0;
}

// ----------------------------------------------------------- the text lines

struct Lines {
    int width = 0, height = 0;
    double letter = 0;	// usual letter height
    std::vector<std::array<int, 2>> spans;	// first and last column
    std::vector<std::vector<double>> course;	// the line's middle at each column of its span
};

std::vector<double> smooth(std::vector<double> a, int window)
{
    double last = NAN;
    for (auto &v : a) { if (std::isnan(v)) v = last; else last = v; }
    last = NAN;
    for (auto it = a.rbegin(); it != a.rend(); ++it) { if (std::isnan(*it)) *it = last; else last = *it; }
    std::vector<double> out(a.size());
    const int half = window / 2, n = int(a.size());
    for (int i = 0; i < n; ++i) {
        double s = 0; int k = 0;
        for (int j = std::max(0, i - half); j <= std::min(n - 1, i + half); ++j) { s += a[j]; ++k; }
        out[i] = s / k;
    }
    return out;
}

// The text lines of a binary page (0 ink), or nothing with too few letters
std::optional<Lines> findLines(const QImage &mask)
{
    const int w = mask.width(), h = mask.height();
    if (w < 64 || h < 64) return {};
    std::vector<char> ink(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < w; ++x) ink[size_t(y) * w + x] = row[x] < 128;
    }
    std::vector<int> label(ink.size()), queue(ink.size());
    const auto flood = [&](const std::vector<char> &on, int start, int id, QRect &box) {
        int n = 0, head = 0;
        label[start] = id; queue[n++] = start;
        int top = h, bottom = -1, left = w, right = -1;
        while (head < n) {
            const int p = queue[head++], x = p % w, y = p / w;
            top = std::min(top, y); bottom = std::max(bottom, y); left = std::min(left, x); right = std::max(right, x);
            for (const int q : {x > 0 ? p - 1 : -1, x < w - 1 ? p + 1 : -1, y > 0 ? p - w : -1, y < h - 1 ? p + w : -1})
                if (q >= 0 && on[q] && !label[q]) { label[q] = id; queue[n++] = q; }
        }
        box = QRect(QPoint(left, top), QPoint(right, bottom));
        return n;
    };
    // the letters' usual height: the median of the ink's pieces of letter size
    std::vector<int> heights;
    int labels = 0;
    for (int start = 0; start < int(ink.size()); ++start) {
        if (!ink[start] || label[start]) continue;
        QRect box;
        flood(ink, start, ++labels, box);
        if (box.height() >= 4 && box.height() <= h / 20 && box.width() <= 4 * box.height()) heights.push_back(box.height());
    }
    if (heights.size() < 60) return {};
    std::ranges::nth_element(heights, heights.begin() + heights.size() / 2);
    Lines lines;
    lines.width = w; lines.height = h;
    lines.letter = heights[heights.size() / 2];
    // the letters of a line run together: gaps shorter than a letter filled in
    auto strip = ink;
    const int gap = int(std::ceil(1.2 * lines.letter));
    for (int y = 0; y < h; ++y) {
        int last = -1;
        for (int x = 0; x < w; ++x) {
            if (!ink[size_t(y) * w + x]) continue;
            if (last >= 0 && x - last - 1 <= gap) for (int k = last + 1; k < x; ++k) strip[size_t(y) * w + k] = 1;
            last = x;
        }
    }
    std::ranges::fill(label, 0);
    labels = 0;
    const int minWidth = int(std::max(8 * lines.letter, w * .25));
    for (int start = 0; start < int(strip.size()); ++start) {
        if (!strip[start] || label[start]) continue;
        QRect box;
        const int n = flood(strip, start, ++labels, box);
        if (box.width() < minWidth) continue;
        std::vector<double> sum(box.width()), middle(box.width());
        std::vector<int> count(box.width());
        for (int i = 0; i < n; ++i) { const int p = queue[i]; sum[p % w - box.left()] += p / w; ++count[p % w - box.left()]; }
        int columns = 0;
        long thick = 0;
        for (int x = 0; x < box.width(); ++x) {
            middle[x] = count[x] ? sum[x] / count[x] : NAN;
            if (count[x]) { ++columns; thick += count[x]; }
        }
        // two lines run together are no line
        if (columns < box.width() * .8 || double(thick) / columns > 2.2 * lines.letter) continue;
        lines.spans.push_back({box.left(), box.right()});
        lines.course.push_back(smooth(std::move(middle), int(std::max(3., 2 * lines.letter))));
    }
    return lines;
}

// How curved the lines are: their mean distance from a straight line, in letters
double curvature(const Lines &lines)
{
    if (lines.course.empty()) return 1e9;
    double total = 0;
    for (const auto &c : lines.course) {
        const int n = int(c.size());
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (int x = 0; x < n; ++x) { sx += x; sy += c[x]; sxx += double(x) * x; sxy += x * c[x]; }
        const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx), at = (sy - slope * sx) / n;
        double s = 0;
        for (int x = 0; x < n; ++x) s += std::abs(c[x] - (at + slope * x));
        total += s / n;
    }
    return total / lines.course.size() / lines.letter;
}

// d = a + b y + c y² by least squares (c = 0 unless 'curved'): {a, b, c, ymin, ymax}
std::array<double, 5> parabola(const std::vector<std::array<double, 2>> &points, bool curved)
{
    const int k = curved ? 3 : 2;
    double m[3][4] = {};
    double low = 1e18, high = -1e18;
    for (const auto &p : points) {
        const double row[3] = {1, p[0], p[0] * p[0]};
        for (int i = 0; i < k; ++i) {
            for (int j = 0; j < k; ++j) m[i][j] += row[i] * row[j];
            m[i][k] += row[i] * p[1];
        }
        low = std::min(low, p[0]); high = std::max(high, p[0]);
    }
    for (int c = 0; c < k; ++c) {
        int pivot = c;
        for (int r = c + 1; r < k; ++r) if (std::abs(m[r][c]) > std::abs(m[pivot][c])) pivot = r;
        for (int j = 0; j <= k; ++j) std::swap(m[c][j], m[pivot][j]);
        if (std::abs(m[c][c]) < 1e-9) return {0, 0, 0, low, high};
        for (int r = 0; r < k; ++r) {
            if (r == c) continue;
            const double f = m[r][c] / m[c][c];
            for (int j = c; j <= k; ++j) m[r][j] -= f * m[c][j];
        }
    }
    return {m[0][k] / m[0][0], m[1][k] / m[1][1], curved ? m[2][k] / m[2][2] : 0, low, high};
}

// The vertical shift of the page's points (in the photo) that makes its
// lines straight, on a grid of gw x gh nodes in pixels; nothing when the
// lines are straight or too few cross the page's flat part.
constexpr int gridColumns = 65, gridRows = 33;
std::optional<std::vector<double>> shiftGrid(const Lines &lines)
{
    const int w = lines.width, h = lines.height;
    std::vector<int> cover(w);
    for (const auto &s : lines.spans) for (int x = s[0]; x <= s[1]; ++x) ++cover[x];
    int ref = w / 2;
    for (int x = w / 4; x < 3 * w / 4; ++x) if (cover[x] > cover[ref]) ref = x;
    std::vector<int> used;
    for (int i = 0; i < int(lines.course.size()); ++i)
        if (ref >= lines.spans[i][0] && ref <= lines.spans[i][1]) used.push_back(i);
    if (used.size() < 4) return {};
    const int band = int(std::max(2., lines.letter)), bands = (w + band - 1) / band;
    std::vector<std::optional<std::array<double, 5>>> fit(bands);
    double most = 0;
    for (int b = 0; b < bands; ++b) {
        const int x = std::min(w - 1, b * band + band / 2);
        std::vector<std::array<double, 2>> points;	// (y in the photo, shift to the line's height)
        for (const int i : used) {
            const auto &s = lines.spans[i];
            if (x < s[0] || x > s[1]) continue;
            const double target = lines.course[i][ref - s[0]], y = lines.course[i][x - s[0]];
            points.push_back({y, target - y});
            most = std::max(most, std::abs(target - y));
        }
        if (points.size() >= 3) fit[b] = parabola(points, points.size() >= 6);
    }
    if (most < lines.letter / 3) return {};
    int known = -1;
    for (int b = 0; b < bands; ++b) if (fit[b]) { known = b; break; }
    if (known < 0) return {};
    for (int b = 0; b < bands; ++b) if (!fit[b]) fit[b] = b < known ? fit[known] : fit[b - 1];
    std::vector<std::array<double, 5>> smoothed(bands);
    for (int b = 0; b < bands; ++b) {
        std::array<double, 5> s{};
        int n = 0;
        for (int k = std::max(0, b - 2); k <= std::min(bands - 1, b + 2); ++k, ++n) for (int c = 0; c < 5; ++c) s[c] += (*fit[k])[c];
        for (auto &v : s) v /= n;
        smoothed[b] = s;
    }
    std::vector<double> grid(size_t(gridColumns) * gridRows);
    for (int r = 0; r < gridRows; ++r) {
        const double y = double(r) * h / (gridRows - 1);
        for (int c = 0; c < gridColumns; ++c) {
            const double bx = (double(c) * w / (gridColumns - 1) - band / 2.) / band;
            const auto at = [&](int b) {
                const auto &f = smoothed[std::clamp(b, 0, bands - 1)];
                const double yy = std::clamp(y, f[3], f[4]);	// beyond the lines, as at the last
                return f[0] + f[1] * yy + f[2] * yy * yy;
            };
            const int b0 = int(std::floor(bx));
            const double t = bx - b0;
            grid[size_t(r) * gridColumns + c] = at(b0) * (1 - t) + at(b0 + 1) * t;
        }
    }
    return grid;
}

} // namespace

std::optional<QTransform> ImageProcessor::detectPagePerspective(const QImage &upright)
{
    if (upright.isNull()) return {};
    // a copy about 512 pixels long, smoothed a little
    const QImage small = upright.convertToFormat(QImage::Format_Grayscale8)
        .scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const int sw = small.width(), sh = small.height();
    if (sw < 32 || sh < 32) return {};
    std::vector<int> grey(size_t(sw) * sh);
    for (int y = 0; y < sh; ++y)
        for (int x = 0; x < sw; ++x) {
            int s = 0, n = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                if (y + dy < 0 || y + dy >= sh) continue;
                const uchar *row = small.constScanLine(y + dy);
                for (int dx = -1; dx <= 1; ++dx) if (x + dx >= 0 && x + dx < sw) { s += row[x + dx]; ++n; }
            }
            grey[size_t(y) * sw + x] = s / n;
        }
    std::array<int, 256> hist{};
    for (const int v : grey) ++hist[v];
    const int threshold = otsu(hist);
    // the largest bright part is the page
    std::vector<int> label(grey.size()), queue(grey.size());
    int best = 0, bestSize = 0, labels = 0;
    for (int start = 0; start < int(grey.size()); ++start) {
        if (label[start] || grey[start] <= threshold) continue;
        const int id = ++labels;
        int n = 0, head = 0;
        label[start] = id; queue[n++] = start;
        while (head < n) {
            const int p = queue[head++], x = p % sw, y = p / sw;
            for (const int q : {x > 0 ? p - 1 : -1, x < sw - 1 ? p + 1 : -1, y > 0 ? p - sw : -1, y < sh - 1 ? p + sw : -1})
                if (q >= 0 && !label[q] && grey[q] > threshold) { label[q] = id; queue[n++] = q; }
        }
        if (n > bestSize) { bestSize = n; best = id; }
    }
    if (bestSize < int(grey.size()) / 5) return {};
    // the page with its letters filled in: what the outside does not reach
    std::vector<char> outside(grey.size());
    int n = 0, head = 0;
    const auto reach = [&](int p) { if (!outside[p] && label[p] != best) { outside[p] = 1; queue[n++] = p; } };
    for (int x = 0; x < sw; ++x) { reach(x); reach((sh - 1) * sw + x); }
    for (int y = 0; y < sh; ++y) { reach(y * sw); reach(y * sw + sw - 1); }
    while (head < n) {
        const int p = queue[head++], x = p % sw, y = p / sw;
        if (x > 0) reach(p - 1);
        if (x < sw - 1) reach(p + 1);
        if (y > 0) reach(p - sw);
        if (y < sh - 1) reach(p + sw);
    }
    // its corners: furthest out towards each corner of the photo
    std::array<double, 4> score{1e18, -1e18, -1e18, 1e18};
    std::array<QPoint, 4> corner;
    double area = 0;
    int touches = 0;
    for (int y = 0; y < sh; ++y)
        for (int x = 0; x < sw; ++x) {
            if (outside[size_t(y) * sw + x]) continue;
            ++area;
            if (!x || !y || x == sw - 1 || y == sh - 1) ++touches;
            const double sum = x + y, diff = x - y;
            if (sum < score[0]) { score[0] = sum; corner[0] = {x, y}; }
            if (diff > score[1]) { score[1] = diff; corner[1] = {x, y}; }
            if (sum > score[2]) { score[2] = sum; corner[2] = {x, y}; }
            if (diff < score[3]) { score[3] = diff; corner[3] = {x, y}; }
        }
    if (touches > (sw + sh) / 8 || !onEdges(corner, outside, sw, sh)) return {};
    QPolygonF quad;
    for (const auto &c : corner) quad << QPointF(c.x() + .5, c.y() + .5);
    if (!plausible(quad, area, QSizeF(sw, sh))) return {};
    // the rectangle: the page's true proportions, as large as the photo holds, centred
    const auto length = [&](int i, int j) { return std::hypot(quad[i].x() - quad[j].x(), quad[i].y() - quad[j].y()); };
    double ratio = trueRatio(quad, QSizeF(sw, sh));
    if (ratio <= 0) ratio = (length(0, 1) + length(3, 2)) / (length(0, 3) + length(1, 2));
    const double imageRatio = double(sw) / sh, fill = .98;
    const double rw = ratio > imageRatio ? fill : fill * ratio / imageRatio;
    const double rh = ratio > imageRatio ? fill * imageRatio / ratio : fill;
    QPolygonF from, to;
    for (const auto &p : quad) from << QPointF(p.x() / sw, p.y() / sh);
    to << QPointF((1 - rw) / 2, (1 - rh) / 2) << QPointF((1 + rw) / 2, (1 - rh) / 2)
       << QPointF((1 + rw) / 2, (1 + rh) / 2) << QPointF((1 - rw) / 2, (1 + rh) / 2);
    QTransform mapping;
    if (!QTransform::quadToQuad(from, to, mapping)) return {};
    return mapping;
}

QImage ImageProcessor::warpLines(const QImage &source, const core::CoordinateStep &warp)
{
    const int w = source.width(), h = source.height();
    const int gw = warp.gridSize.width(), gh = warp.gridSize.height();
    if (source.isNull() || gw < 2 || gh < 2 || warp.displacement.size() != gw * gh) return source;
    const QImage grey = source.convertToFormat(QImage::Format_Grayscale8);
    QImage out(w, h, QImage::Format_Grayscale8);
    std::vector<double> column(gh);
    for (int x = 0; x < w; ++x) {
        // the shift along this column at each grid row (pixels)
        const double gx = (x + .5) / w * (gw - 1);
        const int c0 = std::clamp(int(gx), 0, gw - 2);
        const double t = gx - c0;
        for (int r = 0; r < gh; ++r)
            column[r] = (warp.displacement[r * gw + c0].y() * (1 - t) + warp.displacement[r * gw + c0 + 1].y() * t) * h;
        const auto shift = [&](double y) {
            const double gy = std::clamp(y / h * (gh - 1), 0., double(gh - 1));
            const int r0 = std::min(int(gy), gh - 2);
            const double u = gy - r0;
            return column[r0] * (1 - u) + column[r0 + 1] * u;
        };
        for (int y = 0; y < h; ++y) {
            // the photo's point that moves here: y = from + shift(from)
            double from = y + .5;
            for (int i = 0; i < 6; ++i) from = y + .5 - shift(from);
            from -= .5;
            const int iy = int(std::floor(from));
            if (iy < 0 || iy >= h - 1) { out.scanLine(y)[x] = 255; continue; }
            const double v = from - iy;
            out.scanLine(y)[x] = uchar(qRound(grey.constScanLine(iy)[x] * (1 - v) + grey.constScanLine(iy + 1)[x] * v));
        }
    }
    out.setDotsPerMeterX(source.dotsPerMeterX());
    out.setDotsPerMeterY(source.dotsPerMeterY());
    return out;
}

std::optional<core::CoordinateStep> ImageProcessor::estimateLineWarp(const QImage &upright)
{
    if (upright.isNull()) return {};
    // black and white as for reading, then a copy at most 1600 pixels long:
    // a cell a quarter dark or more is ink
    const auto binary = apply(upright, {.adaptiveBinarization = true, .levelShadows = true});
    if (!binary) return {};
    QImage mask = binary->convertToFormat(QImage::Format_Grayscale8);
    if (mask.width() > 1600 || mask.height() > 1600) {
        mask = mask.scaled(1600, 1600, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        for (int y = 0; y < mask.height(); ++y) {
            uchar *row = mask.scanLine(y);
            for (int x = 0; x < mask.width(); ++x) row[x] = row[x] <= 191 ? 0 : 255;
        }
    }
    const auto lines = findLines(mask);
    if (!lines || lines->course.size() < 4) return {};
    const auto grid = shiftGrid(*lines);
    if (!grid) return {};
    core::CoordinateStep warp;
    warp.operation = QStringLiteral("dewarp-lines");
    warp.inputSize = warp.outputSize = QSizeF(1, 1);
    warp.gridSize = QSize(gridColumns, gridRows);
    for (const double d : *grid) warp.displacement.append(QPointF(0, d / mask.height()));
    // kept only if the lines come out straighter
    const QImage straight = warpLines(mask, warp);
    QImage straightMask(straight.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < straight.height(); ++y)
        for (int x = 0; x < straight.width(); ++x) straightMask.scanLine(y)[x] = straight.constScanLine(y)[x] < 128 ? 0 : 255;
    const auto again = findLines(straightMask);
    if (!again || curvature(*again) >= .7 * curvature(*lines)) return {};
    return warp;
}

QImage ImageProcessor::levelledBinary(const QImage &levelled)
{
    const QImage grey = levelled.convertToFormat(QImage::Format_Grayscale8);
    std::array<int, 256> hist{};
    for (int y = 0; y < grey.height(); ++y) {
        const uchar *row = grey.constScanLine(y);
        for (int x = 0; x < grey.width(); ++x) ++hist[row[x]];
    }
    const int threshold = otsu(hist);
    QImage out(grey.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < grey.height(); ++y) {
        const uchar *row = grey.constScanLine(y);
        uchar *o = out.scanLine(y);
        for (int x = 0; x < grey.width(); ++x) o[x] = row[x] > threshold ? 255 : 0;
    }
    return out;
}

} // namespace yagf::processing
