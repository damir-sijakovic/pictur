#include "ui/StylePalette.hpp"

#include "app/SettingsDb.hpp"
#include "gfx/NvgRenderer.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <nanovgx.h>
#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <format>
#include <numbers>

namespace pictur::ui {

namespace {

const char* KindName(StylePalette::Kind kind)
{
    switch (kind) {
    case StylePalette::Kind::Gradient: return "gradient";
    case StylePalette::Kind::Pattern: return "pattern";
    case StylePalette::Kind::None: return "none";
    default: return "color";
    }
}

StylePalette::Kind KindFrom(const std::string& name)
{
    return name == "pattern" ? StylePalette::Kind::Pattern : name == "none" ? StylePalette::Kind::None
        : name == "gradient"                                       ? StylePalette::Kind::Gradient
                                                                   : StylePalette::Kind::Color;
}

// "beach_sand.png" -> "Beach Sand"
std::string PrettyName(const std::filesystem::path& file)
{
    std::string s = file.stem().string();
    bool start = true;
    for (char& c : s) {
        if (c == '_' || c == '-')
            c = ' ';
        if (start && c >= 'a' && c <= 'z')
            c = char(c - 'a' + 'A');
        start = c == ' ';
    }
    return s;
}

int ParseInt(const std::string& s, int fallback)
{
    try {
        return s.empty() ? fallback : std::stoi(s);
    } catch (...) {
        return fallback;
    }
}

} // namespace

StylePalette::StylePalette(Rml::ElementDocument* doc, std::string patternDir, std::string gradientFile,
    std::function<std::pair<unsigned, unsigned>()> colors)
    : doc_(doc), patternDir_(std::move(patternDir)), gradientFile_(std::move(gradientFile)), colors_(std::move(colors))
{
    std::ifstream in(gradientFile_);
    std::stringstream text;
    text << in.rdbuf();
    fileGradients_ = doc::ParseGradients(text.str());
}

std::vector<doc::Gradient> StylePalette::Gradients() const
{
    const auto [fg, bg] = colors_();
    std::vector<doc::Gradient> list;
    for (int i = 0; i < 3; ++i)
        list.push_back(doc::ColorGradient(i, doc::Rgba::FromRgb(fg), doc::Rgba::FromRgb(bg)));
    list.insert(list.end(), fileGradients_.begin(), fileGradients_.end());
    return list;
}

doc::Gradient StylePalette::FindGradient(const std::string& name) const
{
    std::vector<doc::Gradient> list = Gradients();
    for (doc::Gradient& g : list)
        if (g.name == name)
            return g;
    return list.front();
}

StylePalette::~StylePalette() = default;

void StylePalette::ScanPatterns()
{
    if (scanned_)
        return;
    scanned_ = true;
    std::vector<Entry> files;
    std::error_code ec;
    for (const auto& it : std::filesystem::directory_iterator(patternDir_, ec)) {
        std::string ext = it.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" || ext == ".gif")
            files.push_back({"file:" + it.path().filename().string(), PrettyName(it.path()), it.path().string(), nullptr});
    }
    std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    entries_ = std::move(files);
}

std::shared_ptr<const doc::PatternImage> StylePalette::Load(Entry& e)
{
    if (e.image || e.path.empty())
        return e.image;
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load(e.path.c_str(), &w, &h, &n, 4);
    auto image = std::make_shared<doc::PatternImage>();
    if (data) {
        image->width = w;
        image->height = h;
        image->px.resize(size_t(w) * h);
        std::memcpy(image->px.data(), data, image->px.size() * 4);
        stbi_image_free(data);
    }
    e.image = image;
    return e.image;
}

StylePalette::Entry* StylePalette::Find(const std::string& id)
{
    ScanPatterns();
    for (Entry& e : entries_)
        if (e.id == id)
            return &e;
    return nullptr;
}

void StylePalette::LoadState()
{
    for (bool background : {false, true}) {
        Style& s = background ? bg_ : fg_;
        const std::string key = background ? "style.bg." : "style.fg.";
        s.kind = KindFrom(Db().Get(key + "kind", "color"));
        s.gradient = Db().Get(key + "gradient", s.gradient);
        auto& g = s.gradientSettings;
        g.style = doc::GradientStyle(std::clamp(ParseInt(Db().Get(key + "gradient.style", "0"), 0), 0, 3));
        g.angle = std::clamp(ParseInt(Db().Get(key + "gradient.angle", "0"), 0), 0, 359);
        g.repeats = std::clamp(ParseInt(Db().Get(key + "gradient.repeats", "0"), 0), 0, 999);
        g.centerX = std::clamp(ParseInt(Db().Get(key + "gradient.cx", "50"), 50), 0, 100);
        g.centerY = std::clamp(ParseInt(Db().Get(key + "gradient.cy", "50"), 50), 0, 100);
        g.invert = Db().Get(key + "gradient.invert", "0") == "1";
        s.pattern = Db().Get(key + "pattern", "");
        s.scale = std::clamp(ParseInt(Db().Get(key + "scale", "100"), 100), 10, 250);
        s.angle = std::clamp(ParseInt(Db().Get(key + "angle", "0"), 0), 0, 359);
        if (Entry* e = s.pattern.starts_with("file:") ? Find(s.pattern) : nullptr)
            s.image = Load(*e);
        if (s.kind == Kind::Pattern && (!s.image || s.image->Empty())) {
            // The remembered pattern is gone: use the first one, or fall back to the colour.
            ScanPatterns();
            if (!entries_.empty()) {
                s.pattern = entries_.front().id;
                s.image = Load(entries_.front());
            } else {
                s.kind = Kind::Color;
            }
        }
    }
}

void StylePalette::SaveState() const
{
    for (bool background : {false, true}) {
        const Style& s = background ? bg_ : fg_;
        const std::string key = background ? "style.bg." : "style.fg.";
        // Open images are not remembered as patterns.
        const bool fileOk = s.pattern.starts_with("file:");
        Db().Set(key + "kind", KindName(s.kind == Kind::Pattern && !fileOk ? Kind::Color : s.kind));
        if (fileOk)
            Db().Set(key + "pattern", s.pattern);
        Db().Set(key + "scale", std::to_string(s.scale));
        Db().Set(key + "angle", std::to_string(s.angle));
        const auto& g = s.gradientSettings;
        Db().Set(key + "gradient", s.gradient);
        Db().Set(key + "gradient.style", std::to_string(int(g.style)));
        Db().Set(key + "gradient.angle", std::to_string(g.angle));
        Db().Set(key + "gradient.repeats", std::to_string(g.repeats));
        Db().Set(key + "gradient.cx", std::to_string(g.centerX));
        Db().Set(key + "gradient.cy", std::to_string(g.centerY));
        Db().Set(key + "gradient.invert", g.invert ? "1" : "0");
    }
}

void StylePalette::Swap()
{
    std::swap(fg_, bg_);
}

std::shared_ptr<const doc::PaintSource> StylePalette::Source(bool background, doc::Document& doc) const
{
    const Style& s = Get(background);
    if (s.kind == Kind::Gradient)
        return std::make_shared<doc::GradientFill>(FindGradient(s.gradient), s.gradientSettings, doc.HasSelection() ? doc.EditArea() : doc.Bounds());
    if (s.kind != Kind::Pattern || !s.image || s.image->Empty())
        return nullptr;
    return std::make_shared<doc::PatternFill>(*s.image, s.scale, s.angle, doc.Width(), doc.Height());
}

// ---- flyout ----------------------------------------------------------------------

void StylePalette::OpenFlyout(bool background)
{
    Rml::Element* flyout = doc_->GetElementById("style-flyout");
    Rml::Element* swatch = doc_->GetElementById(background ? "cp-bg-style" : "cp-fg-style");
    if (!flyout || !swatch)
        return;
    flyoutBackground_ = background;
    flyoutOpen_ = true;
    // Below the swatch, its right edge at the palette's right edge (as in PSP).
    const Rml::Vector2f p = Pos(swatch), s = Size(swatch);
    const float width = 4 * 24 + 6;
    const float right = std::min(p.x + s.x + 22, float(doc_->GetContext()->GetDimensions().x) - 2);
    SetPx(flyout, "left", right - width);
    SetPx(flyout, "top", p.y + s.y + 3);
    flyout->SetClass("shown", true);
    Rml::ElementList buttons;
    flyout->GetElementsByClassName(buttons, "fly-btn");
    for (Rml::Element* b : buttons)
        b->SetClass("sel", KindFrom(Attr(b, "kind")) == Get(background).kind);
}

void StylePalette::CloseFlyout()
{
    flyoutOpen_ = false;
    if (Rml::Element* flyout = doc_->GetElementById("style-flyout"))
        flyout->SetClass("shown", false);
}

void StylePalette::SetKind(Kind kind)
{
    Style& s = flyoutBackground_ ? bg_ : fg_;
    s.kind = kind;
    if (kind == Kind::Pattern && (!s.image || s.image->Empty())) {
        ScanPatterns();
        if (!entries_.empty()) {
            s.pattern = entries_.front().id;
            s.image = Load(entries_.front());
        }
    }
    CloseFlyout();
}

// ---- events ------------------------------------------------------------------------

bool StylePalette::OnMouseDown(Rml::Event& event, float x, float y)
{
    Rml::Element* target = event.GetTargetElement();
    if (flyoutOpen_) {
        if (Rml::Element* flyout = doc_->GetElementById("style-flyout"); flyout && IsInside(target, flyout))
            return true;
        CloseFlyout();
        if (ClosestClass(target, "arrow") && Closest(target, "id"))
            return true; // pressing the arrow again closes it
    }
    if (ClosestClass(target, "arrow")) {
        for (Rml::Element* e = target; e; e = e->GetParentNode())
            if (e->GetId() == "cp-fg-style" || e->GetId() == "cp-bg-style") {
                OpenFlyout(e->GetId() == "cp-bg-style");
                return true;
            }
    }
    if (target->GetId() == "pd-dial") {
        draggingDial_ = true;
        AngleFromMouse(x, y);
        return true;
    }
    if (target->GetId() == "gd-preview") {
        draggingGradient_ = true;
        GradientFromMouse(x, y);
        return true;
    }
    if (Rml::Element* picker = doc_->GetElementById("gd-picker");
        picker && picker->IsClassSet("shown") && !IsInside(target, picker) && target->GetId() != "gd-drop")
        ClosePicker();
    if (Rml::Element* picker = doc_->GetElementById("pd-picker");
        picker && picker->IsClassSet("shown") && !IsInside(target, picker) && target->GetId() != "pd-drop" && target->GetId() != "pd-preview")
        ClosePicker();
    return false;
}

void StylePalette::OnMouseMove(float x, float y)
{
    if (draggingDial_)
        AngleFromMouse(x, y);
    if (draggingGradient_)
        GradientFromMouse(x, y);
}

void StylePalette::OnMouseUp()
{
    draggingDial_ = false;
    draggingGradient_ = false;
    // Press on the arrow, drag onto a style and release: picks it, like PSP's flyout.
    if (flyoutOpen_)
        if (Rml::Element* hover = doc_->GetContext()->GetHoverElement())
            if (Rml::Element* btn = ClosestClass(hover, "fly-btn"))
                SetKind(KindFrom(Attr(btn, "kind")));
}

bool StylePalette::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (Rml::Element* btn = ClosestClass(target, "fly-btn")) {
        SetKind(KindFrom(Attr(btn, "kind")));
        return true;
    }
    if (target->GetId() == "pd-drop" || target->GetId() == "pd-preview") {
        Rml::Element* picker = doc_->GetElementById("pd-picker");
        if (picker && picker->IsClassSet("shown"))
            ClosePicker();
        else
            OpenPicker();
        return true;
    }
    if (target->GetId() == "gd-drop") {
        Rml::Element* picker = doc_->GetElementById("gd-picker");
        if (picker && picker->IsClassSet("shown"))
            ClosePicker();
        else
            OpenGradientPicker();
        return true;
    }
    if (Rml::Element* item = ClosestClass(target, "gp-item")) {
        const std::vector<doc::Gradient> list = Gradients();
        const size_t i = size_t(ParseInt(Attr(item, "entry"), 0));
        if (i < list.size())
            edit_.gradient = list[i].name;
        ClosePicker();
        ShowGradientState();
        return true;
    }
    if (Rml::Element* btn = ClosestClass(target, "gd-style")) {
        edit_.gradientSettings.style = doc::GradientStyle(std::clamp(ParseInt(Attr(btn, "gstyle"), 0), 0, 3));
        ShowGradientState();
        return true;
    }
    if (Rml::Element* item = ClosestClass(target, "pp-item")) {
        SelectPattern(size_t(ParseInt(Attr(item, "entry"), 0)));
        ClosePicker();
        return true;
    }
    return false;
}

bool StylePalette::OnChange(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (target->GetId() == "gd-invert") {
        edit_.gradientSettings.invert = target->HasAttribute("checked");
        return true;
    }
    if (target->GetId() == "pd-angle") {
        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target)) {
            const std::string v = input->GetValue();
            if (!v.empty())
                edit_.angle = std::clamp(ParseInt(v, edit_.angle), 0, 359);
        }
        return true;
    }
    return false;
}

void StylePalette::Update()
{
    if (gradientDialog_) {
        auto& g = edit_.gradientSettings;
        auto read = [&](const char* id, int& value, int lo, int hi) {
            if (Rml::Element* el = doc_->GetElementById(id))
                value = std::clamp(ToolOptions::NumEditValue(el), lo, hi);
        };
        read("gd-h", g.centerX, 0, 100);
        read("gd-v", g.centerY, 0, 100);
        read("gd-angle", g.angle, 0, 359);
        read("gd-repeats", g.repeats, 0, 999);
        return;
    }
    if (Rml::Element* scale = doc_->GetElementById("pd-scale"))
        edit_.scale = std::clamp(ToolOptions::NumEditValue(scale), 10, 250);
}

// ---- Gradient dialog ------------------------------------------------------------------

void StylePalette::PrepareGradientDialog(bool background)
{
    gradientDialog_ = true;
    dialogBackground_ = background;
    edit_ = Get(background);
    edit_.gradient = FindGradient(edit_.gradient).name;
    const auto& g = edit_.gradientSettings;
    auto set = [&](const char* id, int value) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, value);
    };
    set("gd-h", g.centerX);
    set("gd-v", g.centerY);
    set("gd-angle", g.angle);
    set("gd-repeats", g.repeats);
    if (Rml::Element* invert = doc_->GetElementById("gd-invert")) {
        if (g.invert)
            invert->SetAttribute("checked", "");
        else
            invert->RemoveAttribute("checked");
    }
    ClosePicker();
    ShowGradientState();
}

void StylePalette::AcceptGradientDialog()
{
    Update();
    Style& s = dialogBackground_ ? bg_ : fg_;
    s.gradient = edit_.gradient;
    s.gradientSettings = edit_.gradientSettings;
    s.kind = Kind::Gradient;
    gradientDialog_ = false;
    ClosePicker();
}

void StylePalette::ShowGradientState()
{
    if (Rml::Element* name = doc_->GetElementById("gd-name"))
        name->SetInnerRML(Escape(edit_.gradient));
    const auto style = edit_.gradientSettings.style;
    Rml::ElementList buttons;
    if (Rml::Element* dlg = doc_->GetElementById("dlg-gradient"))
        dlg->GetElementsByClassName(buttons, "gd-style");
    for (Rml::Element* b : buttons)
        b->SetClass("sel", ParseInt(Attr(b, "gstyle"), -1) == int(style));
    // As in PSP: Linear has an angle but no centre; the others a centre but no angle.
    const bool linear = style == doc::GradientStyle::Linear;
    for (const char* id : {"gd-h", "gd-v"})
        if (Rml::Element* el = doc_->GetElementById(id))
            el->SetClass("off", linear);
    if (Rml::Element* el = doc_->GetElementById("gd-angle"))
        el->SetClass("off", !linear);
    for (const char* id : {"gd-h-label", "gd-v-label"})
        if (Rml::Element* el = doc_->GetElementById(id))
            el->SetClass("off", linear);
    if (Rml::Element* el = doc_->GetElementById("gd-angle-label"))
        el->SetClass("off", !linear);
}

void StylePalette::OpenGradientPicker()
{
    Rml::Element* picker = doc_->GetElementById("gd-picker");
    if (!picker)
        return;
    const std::vector<doc::Gradient> list = Gradients();
    std::string rml;
    for (size_t i = 0; i < list.size(); ++i)
        rml += std::format(R"(<div class="pp-item gp-item{}" entry="{}" tip="{}"><div class="pp-thumb" paint="gradient-thumb" entry="{}"/><div class="pp-name">{}</div></div>)",
            list[i].name == edit_.gradient ? " sel" : "", i, Escape(list[i].name), i, Escape(list[i].name));
    picker->SetInnerRML(rml);
    picker->SetClass("shown", true);
}

void StylePalette::GradientFromMouse(float x, float y)
{
    Rml::Element* preview = doc_->GetElementById("gd-preview");
    if (!preview)
        return;
    const Rml::Vector2f p = Pos(preview), s = Size(preview);
    auto& g = edit_.gradientSettings;
    if (g.style == doc::GradientStyle::Linear) {
        // The handle points from the centre to where the last colour ends up.
        const float dx = x - (p.x + s.x / 2), dy = y - (p.y + s.y / 2);
        if (dx * dx + dy * dy < 4)
            return;
        int a = int(std::lround(std::atan2(dx, -dy) * 180 / std::numbers::pi));
        g.angle = (a + 360) % 360;
        if (Rml::Element* el = doc_->GetElementById("gd-angle"))
            ToolOptions::SetNumEditValue(el, g.angle);
    } else {
        g.centerX = std::clamp(int(std::lround((x - p.x) / std::max(1.f, s.x) * 100)), 0, 100);
        g.centerY = std::clamp(int(std::lround((y - p.y) / std::max(1.f, s.y) * 100)), 0, 100);
        if (Rml::Element* el = doc_->GetElementById("gd-h"))
            ToolOptions::SetNumEditValue(el, g.centerX);
        if (Rml::Element* el = doc_->GetElementById("gd-v"))
            ToolOptions::SetNumEditValue(el, g.centerY);
    }
}

int StylePalette::GradientThumbnail(NVGcontext* vg, const doc::Gradient& gradient, const doc::GradientSettings& settings, int w, int h)
{
    const doc::GradientFill fill(gradient, settings, {0, 0, w, h});
    std::vector<unsigned char> px(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const doc::Rgba c = fill.At(x, y);
            // Transparent parts show over a checkerboard, as in PSP's thumbnails.
            const int check = ((x / 8 + y / 8) % 2) ? 0xC0 : 0xFF;
            unsigned char* p = &px[(size_t(y) * w + x) * 4];
            p[0] = uint8_t((c.r * c.a + check * (255 - c.a)) / 255);
            p[1] = uint8_t((c.g * c.a + check * (255 - c.a)) / 255);
            p[2] = uint8_t((c.b * c.a + check * (255 - c.a)) / 255);
            p[3] = 255;
        }
    return nvgCreateImageRGBA(vg, w, h, 0, px.data());
}

// ---- Pattern dialog ------------------------------------------------------------------

void StylePalette::PrepareDialog(bool background, std::vector<OpenImage> openImages)
{
    ScanPatterns();
    // Open images come first in the picker, as in PSP; they are refreshed each time.
    std::erase_if(entries_, [](const Entry& e) { return e.id.starts_with("image:"); });
    std::vector<Entry> images;
    for (OpenImage& o : openImages)
        images.push_back({"image:" + o.title, o.title, "", o.image});
    entries_.insert(entries_.begin(), images.begin(), images.end());

    gradientDialog_ = false;
    dialogBackground_ = background;
    edit_ = Get(background);
    if (!Find(edit_.pattern) && !entries_.empty()) {
        edit_.pattern = entries_.front().id;
        edit_.image = Load(entries_.front());
    }
    if (Rml::Element* scale = doc_->GetElementById("pd-scale"))
        ToolOptions::SetNumEditValue(scale, edit_.scale);
    SetAngle(edit_.angle);
    ClosePicker();
    ShowDialogState();
}

void StylePalette::AcceptDialog()
{
    Update();
    Style& s = dialogBackground_ ? bg_ : fg_;
    s = edit_;
    s.kind = Kind::Pattern;
    ClosePicker();
}

void StylePalette::ShowDialogState()
{
    if (Rml::Element* name = doc_->GetElementById("pd-name")) {
        const Entry* e = Find(edit_.pattern);
        name->SetInnerRML(Escape(e ? e->name : std::string("Current pattern")));
    }
}

void StylePalette::SetAngle(int angle)
{
    edit_.angle = ((angle % 360) + 360) % 360;
    if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("pd-angle")))
        if (input->GetValue() != std::to_string(edit_.angle))
            input->SetValue(std::to_string(edit_.angle));
}

void StylePalette::AngleFromMouse(float x, float y)
{
    Rml::Element* dial = doc_->GetElementById("pd-dial");
    if (!dial)
        return;
    const Rml::Vector2f p = Pos(dial), s = Size(dial);
    const float dx = x - (p.x + s.x / 2), dy = y - (p.y + s.y / 2);
    if (dx * dx + dy * dy < 1)
        return;
    // 0 points up, angles run clockwise.
    SetAngle(int(std::lround(std::atan2(dx, -dy) * 180 / std::numbers::pi)));
}

void StylePalette::OpenPicker()
{
    Rml::Element* picker = doc_->GetElementById("pd-picker");
    if (!picker)
        return;
    std::string rml;
    for (size_t i = 0; i < entries_.size(); ++i)
        rml += std::format(R"(<div class="pp-item{}" entry="{}" tip="{}"><div class="pp-thumb" paint="pattern-thumb" entry="{}"/><div class="pp-name">{}</div></div>)",
            entries_[i].id == edit_.pattern ? " sel" : "", i, Escape(entries_[i].name), i, Escape(entries_[i].name));
    picker->SetInnerRML(rml);
    picker->SetClass("shown", true);
    // Scroll the current pattern into view.
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].id == edit_.pattern)
            picker->SetScrollTop(float(i / 3) * 84.f);
}

void StylePalette::ClosePicker()
{
    for (const char* id : {"pd-picker", "gd-picker"})
        if (Rml::Element* picker = doc_->GetElementById(id)) {
            picker->SetClass("shown", false);
            picker->SetInnerRML("");
        }
}

void StylePalette::SelectPattern(size_t index)
{
    if (index >= entries_.size())
        return;
    edit_.pattern = entries_[index].id;
    edit_.image = Load(entries_[index]);
    ShowDialogState();
}

// ---- painters ------------------------------------------------------------------------

int StylePalette::Thumbnail(NVGcontext* vg, const doc::PatternImage& image, int w, int h, int scale, int angle)
{
    // The pattern scaled so that two tiles fit across the thumbnail, then the dialog's scale and angle.
    const double fit = std::min(w / 2.0 / image.width, h / 2.0 / image.height) * scale / 100.0;
    doc::PatternImage tile = image;
    if (std::abs(fit - 1) > 1e-3) {
        // ScalePattern works in whole percent; go in two steps for very small factors.
        const int pct = std::max(1, int(std::lround(fit * 100)));
        tile = doc::ScalePattern(image, pct);
    }
    const doc::PatternFill fill(tile, 100, angle, w, h);
    std::vector<unsigned char> px(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const doc::Rgba c = fill.At(x, y);
            unsigned char* p = &px[(size_t(y) * w + x) * 4];
            // Transparent pattern pixels show on white.
            p[0] = uint8_t((c.r * c.a + 255 * (255 - c.a)) / 255);
            p[1] = uint8_t((c.g * c.a + 255 * (255 - c.a)) / 255);
            p[2] = uint8_t((c.b * c.a + 255 * (255 - c.a)) / 255);
            p[3] = 255;
        }
    return nvgCreateImageRGBA(vg, w, h, 0, px.data());
}

void StylePalette::RegisterPainters(NvgRenderer& renderer)
{
    // Draws a cached thumbnail, remade when the pattern, size, scale or angle changes.
    auto drawThumb = [this](NVGcontext* vg, const std::string& slot, const std::shared_ptr<const doc::PatternImage>& image,
                         const Rect& r, int scale, int angle) {
        if (!image || image->Empty() || r.w < 1 || r.h < 1)
            return;
        vg_ = vg;
        const int w = int(std::lround(r.w)), h = int(std::lround(r.h));
        const std::string key = std::format("{}/{}x{}/{}/{}", static_cast<const void*>(image.get()), w, h, scale, angle);
        Thumb& t = thumbs_[slot];
        if (t.key != key || !t.image) {
            if (t.image)
                nvgDeleteImage(vg, t.image);
            t.image = Thumbnail(vg, *image, w, h, scale, angle);
            t.key = key;
        }
        nvgBeginPath(vg);
        nvgRect(vg, std::round(r.x), std::round(r.y), float(w), float(h));
        nvgFillPaint(vg, nvgImagePattern(vg, std::round(r.x), std::round(r.y), float(w), float(h), 0, t.image, 1));
        nvgFill(vg);
    };

    auto drawGradient = [this](NVGcontext* vg, const std::string& slot, const doc::Gradient& gradient, const doc::GradientSettings& g,
                            const Rect& r, const std::string& extra) {
        if (r.w < 1 || r.h < 1)
            return;
        vg_ = vg;
        const int w = int(std::lround(r.w)), h = int(std::lround(r.h));
        const std::string key = std::format("g/{}/{}x{}/{}/{}/{}/{}/{}/{}/{}", gradient.name, w, h, int(g.style), g.angle, g.repeats,
            g.centerX, g.centerY, g.invert, extra);
        Thumb& t = thumbs_[slot];
        if (t.key != key || !t.image) {
            if (t.image)
                nvgDeleteImage(vg, t.image);
            t.image = GradientThumbnail(vg, gradient, g, w, h);
            t.key = key;
        }
        nvgBeginPath(vg);
        nvgRect(vg, std::round(r.x), std::round(r.y), float(w), float(h));
        nvgFillPaint(vg, nvgImagePattern(vg, std::round(r.x), std::round(r.y), float(w), float(h), 0, t.image, 1));
        nvgFill(vg);
    };

    // The Styles swatches: the colour comes from the element's background; patterns and null draw over it.
    renderer.SetPainter("style-swatch", [this, drawThumb, drawGradient](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const bool background = Attr(el, "which") == "bg";
        const Style& s = Get(background);
        if (s.kind == Kind::Pattern) {
            drawThumb(vg, background ? "swatch-bg" : "swatch-fg", s.image, r, 100, 0);
        } else if (s.kind == Kind::Gradient) {
            const auto [fg, bg] = colors_();
            drawGradient(vg, background ? "swatch-bg" : "swatch-fg", FindGradient(s.gradient), s.gradientSettings, r,
                std::format("{:06x}{:06x}", fg, bg));
        } else if (s.kind == Kind::None) {
            nvgBeginPath(vg);
            nvgRect(vg, r.x, r.y, r.w, r.h);
            nvgFillColor(vg, nvgRGB(255, 255, 255));
            nvgFill(vg);
            // A "no" sign, as PSP shows for the null style.
            const float cx = r.x + r.w / 2, cy = r.y + r.h / 2, rad = std::min(r.w, r.h) / 2 - 3;
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, rad);
            nvgMoveTo(vg, cx - rad * 0.7f, cy - rad * 0.7f);
            nvgLineTo(vg, cx + rad * 0.7f, cy + rad * 0.7f);
            nvgStrokeColor(vg, nvgRGB(0, 0, 0));
            nvgStrokeWidth(vg, 1.5f);
            nvgStroke(vg);
        }
    });

    renderer.SetPainter("pattern-thumb", [this, drawThumb](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const size_t i = size_t(ParseInt(Attr(el, "entry"), -1));
        if (i >= entries_.size())
            return;
        drawThumb(vg, "thumb:" + entries_[i].id, Load(entries_[i]), r, 100, 0);
    });

    renderer.SetPainter("pattern-preview", [this, drawThumb](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        drawThumb(vg, "preview", edit_.image, r, edit_.scale, edit_.angle);
    });

    renderer.SetPainter("gradient-thumb", [this, drawGradient](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const std::vector<doc::Gradient> list = Gradients();
        const size_t i = size_t(ParseInt(Attr(el, "entry"), -1));
        if (i >= list.size())
            return;
        const auto [fg, bg] = colors_();
        drawGradient(vg, "gthumb:" + list[i].name, list[i], doc::GradientSettings{}, r, std::format("{:06x}{:06x}", fg, bg));
    });

    // Gradient dialog preview, with PSP's handle: the angle line (Linear) or a crosshair at the centre.
    renderer.SetPainter("gradient-preview", [this, drawGradient](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const auto [fg, bg] = colors_();
        const auto& g = edit_.gradientSettings;
        drawGradient(vg, "gpreview", FindGradient(edit_.gradient), g, r, std::format("{:06x}{:06x}", fg, bg));
        nvgStrokeColor(vg, nvgRGB(255, 255, 255));
        nvgStrokeWidth(vg, 1);
        if (g.style == doc::GradientStyle::Linear) {
            const float cx = std::round(r.x + r.w / 2) + .5f, cy = std::round(r.y + r.h / 2) + .5f;
            const double a = g.angle * std::numbers::pi / 180;
            const float len = std::min(r.w, r.h) / 2 - 4;
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx, cy);
            nvgLineTo(vg, cx + float(std::sin(a)) * len, cy - float(std::cos(a)) * len);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, 2.5f);
            nvgFillColor(vg, nvgRGB(255, 255, 255));
            nvgFill(vg);
        } else {
            const float cx = std::round(r.x + r.w * g.centerX / 100.f) + .5f, cy = std::round(r.y + r.h * g.centerY / 100.f) + .5f;
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - 7, cy);
            nvgLineTo(vg, cx + 8, cy);
            nvgMoveTo(vg, cx, cy - 7);
            nvgLineTo(vg, cx, cy + 8);
            nvgStroke(vg);
        }
    });

    // Gradient style buttons: a small black-to-white sample of each style.
    renderer.SetPainter("gradient-style", [this, drawGradient](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        doc::GradientSettings g;
        g.style = doc::GradientStyle(std::clamp(ParseInt(Attr(el, "gstyle"), 0), 0, 3));
        const doc::Gradient bw{"bw", {{0, {0, 0, 0, 255}}, {1, {255, 255, 255, 255}}}};
        const float size = std::min(r.w, r.h) - 4;
        drawGradient(vg, "gstyle" + Attr(el, "gstyle"), bw, g, {std::round(r.x + (r.w - size) / 2), std::round(r.y + (r.h - size) / 2), size, size}, "");
    });

    // Angle dial: etched circle, a dot in the middle and a hand pointing clockwise from straight up.
    renderer.SetPainter("angle-dial", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const float cx = std::round(r.x + r.w / 2) + .5f, cy = std::round(r.y + r.h / 2) + .5f;
        const float rad = std::min(r.w, r.h) / 2 - 1.5f;
        nvgBeginPath(vg);
        nvgArc(vg, cx, cy, rad, float(std::numbers::pi * 0.75), float(std::numbers::pi * 1.75), NVG_CW);
        nvgStrokeColor(vg, nvgRGB(0x80, 0x80, 0x80));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgArc(vg, cx, cy, rad, float(std::numbers::pi * 1.75), float(std::numbers::pi * 0.75), NVG_CW);
        nvgStrokeColor(vg, nvgRGB(0xFF, 0xFF, 0xFF));
        nvgStroke(vg);
        const double a = edit_.angle * std::numbers::pi / 180;
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx, cy);
        nvgLineTo(vg, cx + float(std::sin(a)) * rad * 0.72f, cy - float(std::cos(a)) * rad * 0.72f);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 2);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 2.5f);
        nvgFillColor(vg, nvgRGB(0, 0, 0));
        nvgFill(vg);
    });

    // Flyout glyph for the gradient style: a small black-to-white bar.
    renderer.SetPainter("gradient-glyph", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const float w = 10, h = std::min(r.h, 16.f), x = std::round(r.x + (r.w - w) / 2), y = std::round(r.y + (r.h - h) / 2);
        nvgBeginPath(vg);
        nvgRect(vg, x, y, w, h);
        nvgFillPaint(vg, nvgLinearGradient(vg, x, y, x + w, y, nvgRGB(255, 255, 255), nvgRGB(0, 0, 0)));
        nvgFill(vg);
    });
}

} // namespace pictur::ui
