#pragma once
// The Abstract Brush: four of Alchemy's drawing modules (Alchemy, Karl D.D. Willis and contributors, GPL 3), whose
// strokes are not paint along the mouse's way but shapes made from its movement.
//   Shapes    one shape per stroke, its outline the mouse's way smoothed into curves; filled or outlined.
//   Splatter  wet, round-ended marks whose width grows as the mouse slows, each with drops flung around it.
//   Speed     one shape like Shapes, each point thrown ahead along the mouse's way by its speed.
//   Scrawl    one shape like Shapes, its way broken into jittering steps: a scribble.
// The stroke builds paths in image coordinates; the tool shows them while it is drawn and paints them when it ends.

#include "doc/Document.hpp"
#include "doc/Selection.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace pictur::doc {

enum class AbstractMode { Shapes, Splatter, Speed, Scrawl };

struct AbstractSettings {
    AbstractMode mode = AbstractMode::Shapes;
    bool fill = false;         // Shapes: filled; else outlined (Splatter is always marks of a width)
    float lineWidth = 1;       // outlines
    bool outlineWhileDrawing = false; // Shapes, filled: shown as an outline until the stroke ends
    int splatterSize = 50;     // 1..100: how much the marks grow as the mouse slows
    int drips = 10;            // 0..50: drops flung around each mark
    int speed = 15;            // 0..35: Speed, how far the mouse's speed throws each point
    bool straight = false;     // Speed: straight lines between the points, not curves
    int flow = 10;             // 1..25: Scrawl draws on every Flow-th move of the mouse
    int detail = 10;           // 2..50: steps from one drawn point to the next
    int noise = 10;            // 1..50: how far each step jitters, in pixels
};

// A path: moves, lines and quadratic curves (Alchemy's GeneralPath), with its width and style.
struct AbstractPath {
    struct Segment {
        char op; // 'M', 'L' or 'Q'
        PointF a, b; // L, M: a; Q: control a, end b
    };
    std::vector<Segment> segments;
    float width = 1;
    bool fill = false;
};

class AbstractStroke {
public:
    AbstractStroke(const AbstractSettings& settings, PointF start, uint32_t seed);
    void DragTo(PointF p);  // the mouse moved, the button down
    void Release(PointF p); // the stroke ends
    const std::vector<AbstractPath>& Paths() const { return paths_; }
    // Whether the shapes show as outlines for now (Shapes' "outline while drawing").
    bool Outlined() const { return !released_ && settings_.mode == AbstractMode::Shapes && settings_.fill && settings_.outlineWhileDrawing; }
    // SVG elements for the paths and their copies (Mirror and Wrap Around Edit, the paths themselves among them),
    // in one colour (#rrggbb) at an opacity (0..1). The copies mirror across an image of the width.
    std::string Svg(const std::string& color, float opacity, const std::vector<DabCopy>& copies, int width) const;

private:
    void CurveTo(AbstractPath& path, PointF p);
    void Splat(PointF start, PointF end, PointF mid, float d);
    float Random(float lo, float hi);

    AbstractSettings settings_;
    std::vector<AbstractPath> paths_;
    std::mt19937 rng_;
    bool released_ = false;
    // Shapes: Alchemy's line smoothing (the first points as lines, then curves through the midpoints).
    PointF lastPoint_{};
    int points_ = 0;
    // Speed and Scrawl: where the mouse was last (Scrawl: drawn from)
    PointF oldPoint_{};
    int moves_ = 0; // Scrawl: moves of the mouse so far
    // Splatter
    PointF start_{}, end_{};
    float size_ = 1, influence_ = 1, maxWidth_ = 75;
};

} // namespace pictur::doc
