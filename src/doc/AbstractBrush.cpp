#include "doc/AbstractBrush.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace pictur::doc {

namespace {

// Alchemy's line smoothing: lines for the first points, so small marks can be made; then a curve to the midpoint
// of each new point and the last, once the mouse has moved more than 5 pixels.
constexpr int kStartPoints = 5;
constexpr float kMinDistance = 5;

// Splatter: where the curve's control point is pushed past the last move.
constexpr float kMidPointPush = 0.5f;

float Distance(PointF a, PointF b)
{
    return std::hypot(b.x - a.x, b.y - a.y);
}

} // namespace

AbstractStroke::AbstractStroke(const AbstractSettings& settings, PointF start, uint32_t seed) : settings_(settings), rng_(seed)
{
    if (settings_.mode != AbstractMode::Splatter) {
        AbstractPath path;
        path.fill = settings_.fill;
        path.width = settings_.fill ? 0 : std::max(1.f, settings_.lineWidth);
        path.segments.push_back({'M', start, {}});
        paths_.push_back(std::move(path));
        lastPoint_ = oldPoint_ = start;
        points_ = 1;
    } else {
        start_ = end_ = start;
        // Size 1..100 maps to how much a new width counts against the last (0..2); the widest mark varies per stroke.
        influence_ = (std::clamp(settings_.splatterSize, 1, 100) - 1) / 99.f * 2;
        maxWidth_ = Random(50, 100);
        size_ = 1;
    }
}

float AbstractStroke::Random(float lo, float hi)
{
    return std::uniform_real_distribution<float>(lo, hi)(rng_);
}

void AbstractStroke::CurveTo(AbstractPath& path, PointF p)
{
    if (p.x == lastPoint_.x && p.y == lastPoint_.y)
        return;
    if (points_ < kStartPoints) {
        path.segments.push_back({'L', p, {}});
    } else {
        if (Distance(lastPoint_, p) <= kMinDistance)
            return;
        const PointF mid{(lastPoint_.x + p.x) / 2, (lastPoint_.y + p.y) / 2};
        path.segments.push_back({'Q', lastPoint_, mid});
    }
    lastPoint_ = p;
    ++points_;
}

void AbstractStroke::Splat(PointF start, PointF end, PointF mid, float d)
{
    // The mark: a curve from the last point to this one, as wide as the size.
    AbstractPath mark;
    mark.width = std::max(0.f, d);
    mark.segments.push_back({'M', start, {}});
    mark.segments.push_back({'Q', mid, end});
    paths_.push_back(std::move(mark));
    // The drops: scattered as far as the mark is long, each a dot half to one and a half times as wide as the mark.
    // As Alchemy, the count's limit is drawn again for every drop: a quarter of Drips and then fewer as it goes.
    const float splotch = Distance(start, end);
    const int drips = std::max(0, settings_.drips);
    for (int i = 0; i < float(drips / 4) + Random(0, float(drips)); ++i) {
        const float x4 = splotch * (Random(0, 1) - 0.5f), y4 = splotch * (Random(0, 1) - 0.5f);
        const float x5 = Random(0, 1) - 0.5f, y5 = Random(0, 1) - 0.5f;
        AbstractPath drop;
        drop.width = std::max(0.f, d * (0.5f + Random(0, 1)));
        drop.segments.push_back({'M', {start.x + x4, start.y + y4}, {}});
        drop.segments.push_back({'L', {start.x + x4 + x5, start.y + y4 + y5}, {}});
        paths_.push_back(std::move(drop));
    }
}

void AbstractStroke::DragTo(PointF p)
{
    if (settings_.mode == AbstractMode::Shapes) {
        CurveTo(paths_.back(), p);
        return;
    }
    if (settings_.mode == AbstractMode::Scrawl) {
        // Every Flow-th move: from where it last drew to the mouse in Detail steps, each nudged by up to Noise.
        // In whole pixels, as Alchemy (its steps and points are integers).
        if (moves_++ % std::max(1, settings_.flow) != 0)
            return;
        const int steps = std::max(2, settings_.detail);
        const float noise = float(std::max(1, settings_.noise));
        const int x0 = int(oldPoint_.x), y0 = int(oldPoint_.y), x1 = int(p.x), y1 = int(p.y);
        const int xStep = (x1 - x0) / steps, yStep = (y1 - y0) / steps;
        int x = x0, y = y0;
        for (int i = 0; i < steps - 1; ++i) {
            x = int(float(x) + float(xStep) + Random(-noise, noise));
            y = int(float(y) + float(yStep) + Random(-noise, noise));
            CurveTo(paths_.back(), {float(x), float(y)});
        }
        oldPoint_ = p;
        return;
    }
    if (settings_.mode == AbstractMode::Speed) {
        // Thrown ahead along the move by half its length across and down, times Speed.
        const float speed = std::floor((std::abs(p.x - oldPoint_.x) + std::abs(p.y - oldPoint_.y)) / 2) * float(std::max(0, settings_.speed));
        const float angle = std::atan2(p.y - oldPoint_.y, p.x - oldPoint_.x);
        const PointF thrown{p.x + speed * std::cos(angle), p.y + speed * std::sin(angle)};
        if (settings_.straight) {
            paths_.back().segments.push_back({'L', thrown, {}});
            lastPoint_ = thrown;
        } else {
            CurveTo(paths_.back(), thrown);
        }
        oldPoint_ = p;
        return;
    }
    // Splatter: the slower the mouse, the wider the marks.
    const PointF mid{(end_.x - start_.x) * (1 + kMidPointPush) + start_.x, (end_.y - start_.y) * (1 + kMidPointPush) + start_.y};
    start_ = end_;
    end_ = p;
    const float distance = std::max(1.f, Distance(start_, end_));
    size_ = influence_ * (maxWidth_ / distance) + (1 - influence_) * size_;
    Splat(start_, end_, mid, size_);
}

void AbstractStroke::Release(PointF p)
{
    if (settings_.mode == AbstractMode::Shapes && (p.x != lastPoint_.x || p.y != lastPoint_.y))
        paths_.back().segments.push_back({'L', p, {}});
    released_ = true;
}

std::string AbstractStroke::Svg(const std::string& color, float opacity, const std::vector<DabCopy>& copies, int width) const
{
    std::string out;
    for (const DabCopy& c : copies)
    for (const AbstractPath& path : paths_) {
        std::string d;
        for (const AbstractPath::Segment& s : path.segments) {
            if (s.op == 'Q')
                d += std::format("Q{:.2f} {:.2f} {:.2f} {:.2f}", c.X(s.a.x, width), c.Y(s.a.y), c.X(s.b.x, width), c.Y(s.b.y));
            else
                d += std::format("{}{:.2f} {:.2f}", s.op, c.X(s.a.x, width), c.Y(s.a.y));
        }
        // Alchemy's strokes: round ends, bevelled corners.
        if (path.fill)
            out += std::format(R"(<path d="{}" fill="{}" fill-opacity="{:.3f}" stroke="none"/>)", d, color, opacity);
        else if (path.width > 0)
            out += std::format(R"(<path d="{}" fill="none" stroke="{}" stroke-opacity="{:.3f}" stroke-width="{:.2f}" stroke-linecap="round" stroke-linejoin="bevel"/>)",
                d, color, opacity, path.width);
    }
    return out;
}

} // namespace pictur::doc
