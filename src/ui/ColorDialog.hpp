// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Color dialog (PSP 7): basic and custom colour grids, hue ring with a saturation/lightness
// square, RGB and HSL fields (0..255), HTML code, new/old colour swatches.

#include <array>
#include <functional>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
struct Rect;
}

namespace pictur::ui {

class ColorDialog {
public:
    using AcceptFn = std::function<void(unsigned rgb)>;

    explicit ColorDialog(Rml::ElementDocument* doc);

    // Fills the dialog for a colour; App then shows #dlg-color.
    void Prepare(const std::string& title, unsigned rgb, AcceptFn onAccept);
    void Accept() const;
    unsigned Color() const { return rgb_; }

    std::array<unsigned, 16>& CustomColors() { return custom_; }

    bool OnMouseDown(Rml::Event& event, float x, float y);
    void OnMouseMove(float x, float y);
    void OnMouseUp();
    bool OnClick(Rml::Event& event);
    bool OnChange(Rml::Event& event);
    void Update(); // picks up edits made through the number fields' spin buttons and bars

    // Painter for the hue ring and saturation/lightness square.
    void DrawWheel(NVGcontext* vg, const Rect& r);

    // PSP-style HSL with every channel 0..255.
    static void RgbToHsl(unsigned rgb, float& h, float& s, float& l);
    static unsigned HslToRgb(float h, float s, float l);

private:
    enum class Drag { None, Ring, Square };

    void SetRgb(unsigned rgb, bool keepHue);
    void SetHsl(float h, float s, float l);
    void WriteFields();
    void BuildGrids();
    void PickWheel(float x, float y, bool start);

    Rml::ElementDocument* doc_;
    AcceptFn onAccept_;
    unsigned rgb_ = 0, old_ = 0;
    float h_ = 0, s_ = 0, l_ = 0;
    std::array<unsigned, 16> custom_{};
    int customSlot_ = 0;
    Drag drag_ = Drag::None;

    // Last values written to the fields, to notice edits.
    std::array<int, 6> shown_{};

    // Wheel textures.
    int ringTex_ = -1, squareTex_ = -1;
    int ringSize_ = 0, squareSize_ = 0;
    float squareHue_ = -1;
};

} // namespace pictur::ui
