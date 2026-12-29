// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/App.hpp"
#include "ui/RemoteControl.hpp"
#include "app/Config.hpp"
#include "app/Platform.hpp"
#include "app/UiScale.hpp"
#include "app/SettingsDb.hpp"

#include "gfx/FontLibrary.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/Painters.hpp"
#include "gfx/Scheme.hpp"
#include "gfx/SvgDraw.hpp"
#include "gfx/LineStyles.hpp"
#include "gfx/SvgTree.hpp"
#include "ui/UiUtil.hpp"
#include "doc/Artistic.hpp"
#include "doc/EdgeEffects.hpp"
#include "doc/TextureEffects.hpp"
#include "doc/EditOps.hpp"
#include "doc/Model3D.hpp"
#include "doc/Skin.hpp"
#include "doc/ImageFile.hpp"
#include "doc/Channels.hpp"
#include "doc/Palette.hpp"
#include "doc/Selection.hpp"

#include <GLFW/glfw3.h>
#include <RmlUi/Core.h>
#include <nanovgx.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <pugixml.hpp>
#include <functional>
#include <sstream>

namespace fs = std::filesystem;

namespace pictur::ui {

namespace {

// The element with this id, or the nearest of its ancestors that has it (null when none does).
Rml::Element* WithId(Rml::Element* e, const char* id)
{
    for (; e; e = e->GetParentNode())
        if (e->GetId() == id)
            return e;
    return nullptr;
}

} // namespace

namespace {

double TooltipDelay() { return Conf().Number("ui.tooltip_delay", 0.5); }
double TooltipDuration() { return Conf().Number("ui.tooltip_duration", 6.0); }
constexpr size_t kMaxRecent = 6;

void ForEachElement(Rml::Element* root, const std::function<void(Rml::Element*)>& fn)
{
    fn(root);
    for (int i = 0; i < root->GetNumChildren(); ++i)
        ForEachElement(root->GetChild(i), fn);
}

std::string FileName(const std::string& path)
{
    return fs::path(path).filename().string();
}

} // namespace

App::App(GLFWwindow* window, Rml::Context* context) : window_(window), context_(context) {}

App::~App()
{
    if (doc_) {
        for (auto id : {Rml::EventId::Mousedown, Rml::EventId::Click, Rml::EventId::Dblclick, Rml::EventId::Mousemove,
                 Rml::EventId::Mouseover})
            doc_->RemoveEventListener(id, this, true);
        doc_->RemoveEventListener(Rml::EventId::Change, this, false);
    }
}

bool App::Load(const std::string& resourceDir, NvgRenderer& renderer)
{
    renderer_ = &renderer;
    resourceDir_ = resourceDir;
    // Text's fonts: pictur.conf's font_dir and Pictur's own (and the user's fonts folder beside pictur.conf), scanned while
    // the window opens. Every kind of resource is read from the user's folder too (see platform::ResourceDirs): an
    // AppImage's own folders cannot be added to.
    for (const std::string& dir : platform::ResourceDirs(resourceDir, "fonts"))
        Fonts().AddFolder(dir);
    Fonts().ScanSoon();
    // The colour scheme chosen in Preferences > Color Scheme (Standard when none), before anything is laid out.
    if (auto colors = Db().Get("colorscheme.colors"))
        scheme::SetCurrent(scheme::Deserialize(Db().Get("colorscheme.name", "Standard"), *colors));
    // main.rml with the stylesheet in it, its $colours filled in (ApplyScheme replaces it when the scheme changes).
    {
        auto read = [](const std::string& path) {
            std::ifstream in(path);
            std::stringstream text;
            text << in.rdbuf();
            return text.str();
        };
        std::string rml = read(resourceDir + "/ui/main.rml");
        const std::string marker = "<!-- psp.rcss: App puts it here, in the colour scheme's colours -->";
        if (const size_t at = rml.find(marker); at != std::string::npos)
            rml.replace(at, marker.size(), "<style>" + scheme::Fill(read(resourceDir + "/ui/psp.rcss")) + "</style>");
        NvgRenderer::UseScheme();
        doc_ = context_->LoadDocumentFromMemory(rml, resourceDir + "/ui/main.rml");
    }
    if (!doc_)
        return false;

    menus_ = std::make_unique<MenuController>(
        doc_, [this](const std::string& cmd, Rml::Element* item) { Execute(cmd, item); },
        [this](const std::string& text) { SetStatus(text); });
    menus_->Load(resourceDir + "/ui/menus.rml");

    windows_ = std::make_unique<WindowManager>(doc_, [this] { RefreshImageState(); });
    windows_->onPaletteVisibility = [this](const std::string& id, bool visible) {
        static const std::pair<const char*, const char*> map[] = {
            {"pal-tooloptions", "tb-tooloptions"}, {"pal-layers", "tb-layers"}, {"pal-overview", "tb-overview"}, {"pal-histogram", "tb-histogram"},
            {"pal-html", "tb-html"}, {"pal-swatches", "tb-swatches"}};
        for (auto [pal, btn] : map)
            if (id == pal)
                if (Rml::Element* b = doc_->GetElementById(btn))
                    b->SetClass("checked", visible);
    };
    windows_->onClosing = [this](WindowManager::Image* image) { canvas_->ReleaseTexture(renderer_->Vg(), image); };

    tools_ = std::make_unique<ToolOptions>(doc_);
    tubeDir_ = platform::UserResourceDir("tubes");
    tubeDirs_ = platform::ResourceDirs(resourceDir, "tubes");
    LoadTubes();
    // Preset Shapes: the SVG files in resources/shapes (and the user's shapes folder).
    shapes_ = std::make_unique<ShapeLibrary>(platform::ResourceDirs(resourceDir, "shapes"));
    modelDialog_ = std::make_unique<ModelDialog>(doc_, platform::ResourceDirs(resourceDir, "objs"));
    gifDialog_ = std::make_unique<GifDialog>(doc_, platform::ResourceDirs(resourceDir, "palettes"));
    shapes_->Load();
    {
        std::vector<std::string> names;
        for (const PresetShape& shape : shapes_->Shapes())
            names.push_back(shape.name);
        tools_->SetShapes(std::move(names));
        if (shapes_->Skipped() > 0)
            std::fprintf(stderr, "resources/shapes: %d file(s) named .svg are not SVG and were left out\n", shapes_->Skipped());
    }
    tools_->BuildToolStrip();
    tools_->Select("arrow");
    ToolOptions::BuildNumEdits(doc_);

    CanvasController::Host host;
    host.shiftHeld = [this] { return glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS; };
    host.ctrlHeld = [this] { return glfwGetKey(window_, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS; };
    host.shape = [this](const std::string& name) { return shapes_ ? shapes_->Find(name) : nullptr; };
    host.objectProperties = [this](int layer, const std::string& path) { ShowVectorDialog(layer, path); };
    host.popup = [this](const std::string& menu, float x, float y) { menus_->OpenPopup(menu, x, y); };
    host.guideProperties = [this](WindowManager::Image* image, int guide) { ShowGuideDialog(image, guide); };
    host.textTool = [this](WindowManager::Image* image, Rml::Vector2f at) { ShowTextDialog(image, at); };
    host.rasterizeSvg = [this](const std::string& svg, int w, int h, std::vector<doc::Rgba>& out) {
        if (!vg_)
            return false;
        if (!html_)
            html_ = std::make_unique<HtmlLayerRenderer>(vg_, *renderer_);
        std::string error;
        return html_->RenderSvg(svg, w, h, out, error);
    };
    host.foreground = [this] { return ImageColor(fg_); };
    host.background = [this] { return ImageColor(bg_); };
    host.setColor = [this](unsigned rgb, bool background) {
        (background ? bg_ : fg_) = rgb;
        UpdateColors();
    };
    host.paint = [this](bool background, doc::Document& d) { return styles_->Source(background, d); };
    host.nullStyle = [this](bool background) { return styles_->Get(background).kind == StylePalette::Kind::None; };
    host.stylePaints = [this](doc::Document& d, int layer, const std::string& path, bool stroke) {
        // Only when a style is a gradient or pattern (solid colours are already in the shape).
        auto special = [](const StylePalette::Style& s) { return s.kind == StylePalette::Kind::Gradient || s.kind == StylePalette::Kind::Pattern; };
        StylePalette::Style fg = styles_->Get(false);
        StylePalette::Style bg = styles_->Get(true);
        // The palette's solid styles take their colours from the foreground and background colours.
        fg.color = ImageColor(fg_), bg.color = ImageColor(bg_);
        if (!stroke)
            fg.kind = StylePalette::Kind::None;
        if (!special(fg) && !special(bg))
            return false;
        return vector_->SetPaints(d, layer, path, fg, bg);
    };
    host.styleSvg = [this](std::string& svg, int width, int height, const std::string& path, bool stroke) {
        auto special = [](const StylePalette::Style& s) { return s.kind == StylePalette::Kind::Gradient || s.kind == StylePalette::Kind::Pattern; };
        StylePalette::Style fg = styles_->Get(false);
        StylePalette::Style bg = styles_->Get(true);
        // The palette's solid styles take their colours from the foreground and background colours.
        fg.color = ImageColor(fg_), bg.color = ImageColor(bg_);
        if (!stroke)
            fg.kind = StylePalette::Kind::None;
        if (!special(fg) && !special(bg))
            return false;
        return vector_->SetPaints(svg, width, height, path, fg, bg);
    };
    host.texture = [this](bool background) { return styles_->Texture(background); };
    host.tube = [this](const std::string& name) -> const doc::Tube* { return GetTube(name); };
    host.status = [this](const std::string& s) { SetStatus(s); };
    host.documentChanged = [this] { RefreshImageState(); };
    canvas_ = std::make_unique<CanvasController>(doc_, *windows_, *tools_, std::move(host));
    files_ = std::make_unique<FileDialog>(doc_);
    colors_ = std::make_unique<ColorDialog>(doc_);
    styles_ = std::make_unique<StylePalette>(doc_, platform::ResourceDirs(resourceDir, "patterns"), platform::ResourceDirs(resourceDir, "gradients"),
        platform::ResourceDirs(resourceDir, "textures"), platform::UserResourceDir("gradients"),
        [this] { return std::pair{ImageColor(fg_), ImageColor(bg_)}; });
    styles_->RegisterPainters(renderer);
    {
        GradientEditor::Host host;
        host.colors = [this] { return std::pair{ImageColor(fg_), ImageColor(bg_)}; };
        host.gradients = [this] { return styles_->Gradients(); };
        host.reload = [this] { styles_->ReloadGradients(); };
        host.setCurrent = [this](const doc::GradientDef& def) { styles_->SetCurrentGradient(def); };
        host.askName = [this](const std::string& title, const std::string& value, std::function<void(const std::string&)> done) {
            AskName(title, "Gradient name:", value, std::move(done));
        };
        host.confirm = [this](const std::string& text, std::function<void()> yes) {
            MessageBox("Gradient Editor", text, "question", {"Yes", "No"}, [yes](int button) {
                if (button == 0)
                    yes();
            });
        };
        host.error = [this](const std::string& text) { MessageBox("Gradient Editor", Escape(text), "warning", {"OK"}, {}); };
        host.pickColor = [this](unsigned rgb, std::function<void(unsigned)> done) {
            colors_->Prepare("Color", rgb, std::move(done));
            ShowDialog("dlg-color");
        };
        host.importFile = [this](std::function<void(const std::string&)> done) {
            const std::string home = platform::HomeDir().string();
            files_->Prepare(FileDialog::Mode::Open, "Import Gradient", Db().Get("gradient.importdir", home), "",
                [this, done](const std::string& path) {
                    Db().Set("gradient.importdir", std::filesystem::path(path).parent_path().string());
                    done(path);
                },
                {{"Gradients (*.ggr, *.jgd, *.grd, *.gradient)", {"ggr", "jgd", "grd", "gradient"}}, {"GIMP Gradient (*.ggr)", {"ggr"}},
                    {"Paint Shop Pro Gradient (*.jgd)", {"jgd"}}, {"Photoshop 5 Gradient (*.grd)", {"grd"}}, {"Pictur Gradient (*.gradient)", {"gradient"}},
                    {"All Files (*.*)", {}}});
            ShowDialog("dlg-file");
        };
        host.exportFile = [this](const std::string& name, std::function<void(const std::string&)> done) {
            const std::string home = platform::HomeDir().string();
            files_->Prepare(FileDialog::Mode::Save, "Export Gradient", Db().Get("gradient.importdir", home), name + ".ggr", std::move(done),
                {{"GIMP Gradient (*.ggr)", {"ggr"}}, {"Pictur Gradient (*.gradient)", {"gradient"}}});
            ShowDialog("dlg-file");
        };
        gradientEditor_ = std::make_unique<GradientEditor>(doc_, styles_->GradientDir(), std::move(host));
        gradientEditor_->RegisterPainters(renderer);
    }
    vector_ = std::make_unique<VectorDialog>(doc_, *styles_);
    text_ = std::make_unique<TextDialog>(doc_, *styles_);
    text_->RegisterPainters(renderer);
    imageDialogs_ = std::make_unique<ImageDialogs>(doc_);
    adjust_ = std::make_unique<AdjustDialogs>(doc_);
    adjust_->RegisterPainters(renderer);
    adjust_->SetPaletteDirs(platform::ResourceDirs(resourceDir, "palettes"));
    adjust_->SetImageDirs(platform::ResourceDirs(resourceDir, "patterns"), platform::ResourceDirs(resourceDir, "textures"));
    adjust_->SetGradientDirs(platform::ResourceDirs(resourceDir, "gradients"));
    adjust_->SetGeneratorDirs(platform::ResourceDirs(resourceDir, "clouds"), platform::ResourceDirs(resourceDir, "reflections"));
    adjust_->SetUserShaderDirs(platform::ResourceDirs(resourceDir, "filters"), platform::UserResourceDir("filters"));
    adjust_->SetPresetDirs(resourceDir + "/presets/bevel", (fs::path(Db().Path()).parent_path() / "presets" / "bevel").string());
    palettes_ = std::make_unique<PaletteDialogs>(doc_, [this] { return ActiveDocument(); });
    palettes_->RegisterPainters(renderer);
    // Colour schemes: Pictur's own, and the user's beside pictur.db.
    colorScheme_ = std::make_unique<ColorSchemeDialog>(doc_, resourceDir + "/schemes", (fs::path(Db().Path()).parent_path() / "schemes").string());
    colorScheme_->RegisterPainters(renderer);
    swatches_ = std::make_unique<SwatchPalette>(doc_, platform::ResourceDirs(resourceDir, "palettes"));
    swatches_->RegisterPainters(renderer);
    histogram_ = std::make_unique<HistogramPalette>(doc_);
    histogram_->RegisterPainters(renderer);
    // The Editor box's font size (pictur.conf [ui] svg_html_edit_font_size).
    if (Rml::Element* box = doc_->GetElementById("html-text")) {
        const int size = std::clamp(Conf().Int("ui.svg_html_edit_font_size", 16), 6, 72);
        box->SetProperty("font-size", std::format("{}px", size));
        box->SetProperty("line-height", std::format("{}px", int(std::lround(size * 1.2))));
    }
    // "Registered To:" the person logged in.
    if (Rml::Element* user = doc_->GetElementById("sp-user")) {
        user->SetInnerRML(Escape(platform::UserName()));
    }
    // Preset shape thumbnails (the picker and the Tool Options preview): the shape on white, fitted with a margin.
    renderer.SetPainter("shape-thumb", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, r.w, r.h);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        std::string name = Attr(el, "shape");
        if (name.empty())
            name = Attr(el, "value");
        const PresetShape* shape = shapes_ ? shapes_->Find(name) : nullptr;
        if (!shape)
            return;
        const float pad = 4;
        std::string error;
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
        nvgTranslate(vg, r.x + pad, r.y + pad);
        DrawSvg(vg, shape->markup, r.w - 2 * pad, r.h - 2 * pad, error);
        nvgRestore(vg);
    });
    // Rulers with the guides' boxes on them.
    for (const bool horizontal : {true, false})
        renderer.SetPainter(horizontal ? "ruler-h" : "ruler-v", [this, horizontal](NVGcontext* vg, Rml::Element* el, const Rect& r) {
            auto num = [&](const char* name, float fallback) {
                const std::string v = Attr(el, name);
                return v.empty() ? fallback : std::strtof(v.c_str(), nullptr);
            };
            DrawRuler(vg, r, horizontal, num("offset", 0), num("length", 1e9f), num("zoom", 1));
            canvas_->DrawRulerGuides(vg, el, r, horizontal);
        });
    // Transparency Preferences: the checkerboard as the dialog has it.
    renderer.SetPainter("checker-preview", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        int size = 8;
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-size")))
            size = std::max(1, std::atoi(sel->GetValue().c_str()));
        FillCheckerColors(vg, r.x + 2, r.y + 2, r.w - 4, r.h - 4, float(size), r.x + 2, r.y + 2, prefsLight_, prefsDark_);
    });
    renderer.SetPainter("full-preview", [this](NVGcontext* vg, Rml::Element*, const Rect& r) { DrawPreview(vg, r); });
    // Splash photo, scaled to cover its box and centred (CSS "center / cover").
    splashImageFile_ = resourceDir + "/splash/image.jpg";
    renderer.SetPainter("splash-image", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        static int w = 0, h = 0;
        // Another picture in splash.conf: the old one goes.
        if (splashImageShown_ != splashImageFile_) {
            if (splashImage_ > 0)
                nvgDeleteImage(vg, splashImage_);
            splashImage_ = 0;
            splashImageShown_ = splashImageFile_;
        }
        if (!splashImage_) {
            doc::PatternImage img;
            if (!doc::LoadImageFile(splashImageFile_, img) || img.Empty()) {
                splashImage_ = -1;
                return;
            }
            w = img.width;
            h = img.height;
            splashImage_ = nvgCreateImageRGBA(vg, w, h, 0, reinterpret_cast<const unsigned char*>(img.px.data()));
        }
        if (splashImage_ <= 0)
            return;
        const float scale = std::max(r.w / float(w), r.h / float(h)), iw = w * scale, ih = h * scale;
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, r.w, r.h);
        nvgFillPaint(vg, nvgImagePattern(vg, r.x + (r.w - iw) / 2, r.y + (r.h - ih) / 2, iw, ih, 0, splashImage_, 1));
        nvgFill(vg);
        nvgRestore(vg);
    });

    LayerPalette::Host layerHost;
    layerHost.document = [this] { return ActiveDocument(); };
    layerHost.changed = [this] { refreshPending_ = true; };
    layerHost.popup = [this](const std::string& menu, float x, float y) { menus_->OpenPopup(menu, x, y); };
    layerHost.properties = [this](int layer) { ShowLayerDialog(layer, false); };
    layerHost.objectProperties = [this](int layer, const std::string& path) {
        // A text object opens Text Entry on it (as Objects > Edit Text); other objects Vector Properties.
        doc::Document* d = ActiveDocument();
        if (d && layer >= 0 && layer < d->LayerCount() && d->Layers()[size_t(layer)].kind == doc::LayerKind::Vector &&
            SvgElementName(d->Layers()[size_t(layer)].markup, path) == "text") {
            d->SetCurrent(layer);
            d->Layers()[size_t(layer)].selectedObject = path;
            RefreshImageState();
            ShowTextDialog(windows_->Active(), {0, 0}, path);
            return;
        }
        ShowVectorDialog(layer, path);
    };
    layerHost.skinChosen = [this] {
        // A skin object chosen in the palette: the Skin Object tool, showing it.
        if (tools_->Current().kind != ToolKind::Skin) {
            tools_->Select("skin");
            canvas_->ToolChanged();
        }
        canvas_->SkinShowChosen();
    };
    layers_ = std::make_unique<LayerPalette>(doc_, std::move(layerHost));
    if (auto* blend = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ld-blend")))
        for (int i = 0; i < doc::kBlendModeCount; ++i)
            blend->Add(doc::BlendModeName(doc::BlendMode(i)), std::to_string(i));

    renderer.SetPainter("canvas", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) { canvas_->DrawCanvas(vg, el, r); });
    // Picture tube preview and picker thumbnails: the tube's first cell, fitted and centred on white.
    auto tubeThumb = [this](NVGcontext* vg, Rml::Element* el, const Rect& r, const std::string& name) {
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, r.w, r.h);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        const doc::Tube* t = name.empty() ? nullptr : GetTube(name);
        if (!t || t->sheet.Empty() || r.w < 2 || r.h < 2)
            return;
        const int w = int(r.w), h = int(r.h);
        const std::string key = std::format("{}/{}x{}/{}x{}", name, w, h, t->across, t->down);
        auto& [made, image] = tubeThumbs_[Attr(el, "id") + "|" + name];
        if (made != key) {
            if (image)
                nvgDeleteImage(vg, image);
            doc::PatternImage cell;
            // Very narrow cells (a tube drawn a column at a time, like Music) show a run of them.
            cell.width = t->CellWidth() * 4 < t->CellHeight() ? std::min(t->sheet.width, t->CellHeight()) : t->CellWidth();
            cell.height = t->CellHeight();
            cell.px.resize(size_t(cell.width) * cell.height);
            for (int y = 0; y < cell.height; ++y)
                for (int x = 0; x < cell.width; ++x)
                    cell.px[size_t(y) * cell.width + x] = t->sheet.px[size_t(y) * t->sheet.width + x];
            const double fit = std::min({1.0, double(w) / cell.width, double(h) / cell.height});
            if (fit < 1)
                cell = doc::ScalePattern(cell, std::max(1, int(fit * 100)));
            std::vector<unsigned char> px(size_t(w) * h * 4, 255);
            const int ox = (w - cell.width) / 2, oy = (h - cell.height) / 2;
            for (int y = 0; y < cell.height; ++y)
                for (int x = 0; x < cell.width; ++x) {
                    const int X = ox + x, Y = oy + y;
                    if (X < 0 || Y < 0 || X >= w || Y >= h)
                        continue;
                    const doc::Rgba c = cell.px[size_t(y) * cell.width + x];
                    unsigned char* p = &px[(size_t(Y) * w + X) * 4];
                    for (int k = 0; k < 3; ++k)
                        p[k] = uint8_t(((&c.r)[k] * c.a + 255 * (255 - c.a)) / 255);
                }
            image = nvgCreateImageRGBA(vg, w, h, 0, px.data());
            made = key;
        }
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, float(w), float(h));
        nvgFillPaint(vg, nvgImagePattern(vg, r.x, r.y, float(w), float(h), 0, image, 1));
        nvgFill(vg);
    };
    renderer.SetPainter("tube-preview", [tubeThumb](NVGcontext* vg, Rml::Element* el, const Rect& r) { tubeThumb(vg, el, r, Attr(el, "value")); });
    renderer.SetPainter("skin-preview", [this](NVGcontext* vg, Rml::Element*, const Rect& r) { canvas_->DrawSkinPreview(vg, r); });
    renderer.SetPainter("model-preview", [this](NVGcontext* vg, Rml::Element*, const Rect& r) { modelDialog_->DrawPreview(vg, r); });
    renderer.SetPainter("gif-preview", [this](NVGcontext* vg, Rml::Element*, const Rect& r) { gifDialog_->DrawPreview(vg, r); });
    renderer.SetPainter("tube-thumb", [tubeThumb](NVGcontext* vg, Rml::Element* el, const Rect& r) { tubeThumb(vg, el, r, Attr(el, "tube")); });
    renderer.SetPainter("overview", [this](NVGcontext* vg, Rml::Element*, const Rect& r) { canvas_->DrawOverview(vg, r); });
    renderer.SetPainter("file-preview", [this](NVGcontext* vg, Rml::Element*, const Rect& r) { files_->DrawPreview(vg, r); });
    renderer.SetPainter("color-wheel", [this](NVGcontext* vg, Rml::Element*, const Rect& r) { colors_->DrawWheel(vg, r); });
    renderer.SetPainter("line-style", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        // A line style's sample, as the list shows it: a line across, dashed or with arrowheads.
        const int style = el ? el->GetAttribute<int>("ls", 0) : 0;
        const float y = std::round(r.y + r.h / 2) + 0.5f, x0 = r.x + 6, x1 = r.Right() - 6;
        const std::string attrs = LineStyleAttributes(style, 2);
        std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg"><defs>{}</defs><path d="M{} {} L{} {}" fill="none" stroke="{}" stroke-width="2"{}/></svg>)",
            LineStyleDefs(style, 2), x0 + 4, y, x1 - 4, y, std::format("#{:06x}", scheme::Color("windowtext") & 0xFFFFFF), attrs);
        std::string error;
        DrawSvg(vg, svg, 10000, 10000, error);
    });
    renderer.SetPainter("merge-op", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        // Merge With's icon, as Inkscape's: a square (the lower layer) and a circle (the upper), the result filled
        // (white from the lower, purple from the upper), outlined; what is left out shows only as a faint outline.
        int op = 0;
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("mw-op")))
            op = std::clamp(std::atoi(sel->GetValue().c_str()), 0, 4);
        static int images[5] = {0, 0, 0, 0, 0};
        constexpr int W = 48, H = 32;
        if (!images[op]) {
            std::vector<unsigned char> px(size_t(W) * H * 4, 0);
            auto inSquare = [](float x, float y) { return x >= 8 && x < 28 && y >= 10 && y < 30; };
            auto inCircle = [](float x, float y) { return std::hypot(x - 30, y - 12) < 11; };
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    // 4x4 samples: how much is the lower's result, the upper's, and each shape's edge.
                    float fromLower = 0, fromUpper = 0, shapes = 0;
                    for (int sy = 0; sy < 4; ++sy)
                        for (int sx = 0; sx < 4; ++sx) {
                            const float fx = x + (sx + 0.5f) / 4, fy = y + (sy + 0.5f) / 4;
                            const bool s = inSquare(fx, fy), c = inCircle(fx, fy);
                            const bool keep = op == 0 ? (s || c) : op == 1 ? (s && !c) : op == 2 ? (s && c) : op == 3 ? (s != c) : s;
                            if (keep)
                                (c && op != 1 && op != 4 ? fromUpper : fromLower) += 1.f / 16;
                            shapes += (s || c) ? 1.f / 16 : 0;
                        }
                    unsigned char* p = &px[(size_t(y) * W + x) * 4];
                    const float a = fromLower + fromUpper;
                    if (a > 0) {
                        const float r = (fromLower * 250 + fromUpper * 140) / a, g = (fromLower * 250 + fromUpper * 30) / a,
                                    b = (fromLower * 250 + fromUpper * 90) / a;
                        p[0] = uint8_t(r), p[1] = uint8_t(g), p[2] = uint8_t(b), p[3] = uint8_t(a * 255);
                    } else if (shapes > 0) {
                        p[0] = p[1] = p[2] = 128, p[3] = uint8_t(shapes * 50); // left out: faint
                    }
                }
            // The result outlined: its pixels next to one it does not cover darkened.
            {
                std::vector<unsigned char> alpha(size_t(W) * H);
                for (size_t i = 0; i < alpha.size(); ++i)
                    alpha[i] = px[i * 4 + 3] > 120 && !(px[i * 4] == 128 && px[i * 4 + 1] == 128) ? 1 : 0;
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        if (!alpha[size_t(y) * W + x])
                            continue;
                        bool edge = false;
                        for (auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                            const int nx = x + dx, ny = y + dy;
                            edge |= nx < 0 || ny < 0 || nx >= W || ny >= H || !alpha[size_t(ny) * W + nx];
                        }
                        if (edge) {
                            unsigned char* p = &px[(size_t(y) * W + x) * 4];
                            p[0] = p[1] = p[2] = 40, p[3] = 255;
                        }
                    }
            }
            // Division: the square cut along the circle's edge.
            if (op == 4)
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        const float d = std::fabs(std::hypot(x + 0.5f - 30, y + 0.5f - 12) - 11);
                        if (d < 0.8f && inSquare(x + 0.5f, y + 0.5f)) {
                            unsigned char* p = &px[(size_t(y) * W + x) * 4];
                            p[0] = 40, p[1] = 40, p[2] = 40, p[3] = 255;
                        }
                    }
            images[op] = nvgCreateImageRGBA(vg, W, H, 0, px.data());
        }
        const float x = std::round(r.x + (r.w - W) / 2), y = std::round(r.y + (r.h - H) / 2);
        nvgBeginPath(vg);
        nvgRect(vg, x, y, W, H);
        nvgFillPaint(vg, nvgImagePattern(vg, x, y, W, H, 0, images[op], 1));
        nvgFill(vg);
    });

    // Capture phase: menus and window dragging see clicks before the target does.
    for (auto id : {Rml::EventId::Mousedown, Rml::EventId::Click, Rml::EventId::Dblclick, Rml::EventId::Mousemove, Rml::EventId::Mouseover})
        doc_->AddEventListener(id, this, true);
    doc_->AddEventListener(Rml::EventId::Change, this, false);

    LoadSettings();
    RebuildRecentMenu();
    UpdateColors();
    RefreshImageState();
    doc_->Show();
    return true;
}

// ---- status, state -----------------------------------------------------------

void App::SetStatus(const std::string& text)
{
    if (Rml::Element* msg = doc_->GetElementById("status-msg")) {
        const std::string rml = Escape(text.empty() ? defaultStatus_ : text);
        if (msg->GetInnerRML() != rml)
            msg->SetInnerRML(rml);
    }
}

void App::SetEnabled(const std::string& cmd, bool enabled)
{
    Rml::ElementList list;
    doc_->QuerySelectorAll(list, "[cmd=" + cmd + "]");
    for (Rml::Element* el : list) {
        if (enabled)
            el->RemoveAttribute("disabled");
        else if (!el->HasAttribute("disabled"))
            el->SetAttribute("disabled", "1");
    }
}

void App::SetMenuLabel(const std::string& cmd, const std::string& rml)
{
    Rml::ElementList list;
    doc_->QuerySelectorAll(list, "mi[cmd=" + cmd + "] .mi-label");
    for (Rml::Element* label : list)
        if (label->GetInnerRML() != rml) {
            label->SetInnerRML(rml);
            if (Rml::Element* menu = ClosestClass(label, "menu"))
                menu->RemoveAttribute("sized");
        }
}

void App::RefreshImageState()
{
    const bool have = !windows_->Images().empty();
    WindowManager::Image* active = windows_->Active();

    ForEachElement(doc_, [&](Rml::Element* el) {
        if (!el->HasAttribute("needs-image"))
            return;
        if (el->IsClassSet("mb")) {
            el->SetProperty("display", have ? "block" : "none");
        } else if (!el->HasAttribute("always-disabled")) {
            if (have)
                el->RemoveAttribute("disabled");
            else
                el->SetAttribute("disabled", "1");
        }
    });
    menus_->SetHaveImage(have);

    // Commands that depend on the active image's state.
    doc::Document* d = active ? active->doc.get() : nullptr;
    SetEnabled("edit.undo", d && d->CanUndo());
    SetEnabled("edit.redo", d && d->CanRedo());
    const bool selection = d && d->HasSelection();
    const bool floating = d && d->FloatingIndex() >= 0;
    for (const char* c : {"sel.none", "sel.invert", "sel.promote", "sel.float", "smod.contract", "smod.expand", "smod.feather", "smod.grow",
             "smod.similar", "image.crop"})
        SetEnabled(c, selection);
    SetEnabled("sel.float", selection && !floating);
    // Matting changes pixels: raster layers only (the layer's matte, or the selection's).
    const bool raster = d && d->Current().kind == doc::LayerKind::Raster;
    for (const char* c : {"smatte.defringe", "smatte.black", "smatte.white"})
        SetEnabled(c, selection && raster);
    for (const char* c : {"matte.black", "matte.white"})
        SetEnabled(c, raster);
    SetEnabled("layer.toraster", d && d->Current().kind != doc::LayerKind::Raster);
    // Objects > Arrange: the chosen skin object moves up and down among its layer's, the chosen vector object among
    // its siblings (in its group, or the root).
    {
        bool chosen = false;
        int sel = 0, top = 0;
        if (d && d->Current().kind == doc::LayerKind::Skin && d->Current().selectedSkin >= 0 && d->Current().selectedSkin < int(d->Current().skins.size())) {
            chosen = true, sel = d->Current().selectedSkin, top = int(d->Current().skins.size()) - 1;
        } else if (d && d->Current().kind == doc::LayerKind::Vector && !d->Current().selectedObject.empty()) {
            int count = 0;
            chosen = SvgObjectPlace(d->Current().markup, d->Current().selectedObject, sel, count);
            top = count - 1;
        }
        SetEnabled("oarr.top", chosen && sel < top);
        SetEnabled("oarr.up", chosen && sel < top);
        SetEnabled("oarr.down", chosen && sel > 0);
        SetEnabled("oarr.bottom", chosen && sel > 0);
    }
    // Image types: Grey Scale for colour images, back to 16 million colours and Edit Palette for palette ones;
    // colour-only adjustments are not for greyscale images.
    const bool paletted = d && d->Paletted(), grey = d && d->colorMode == doc::ColorMode::Greyscale;
    SetEnabled("col.grey", d && !grey);
    // As PSP: 16 colours from 2, 256 from 2 or 16; 16 million from any palette.
    const bool indexed = d && d->colorMode == doc::ColorMode::Palette;
    SetEnabled("depth.inc16", indexed && d->palette.size() <= 2);
    SetEnabled("depth.inc256", indexed && d->palette.size() <= 16);
    SetEnabled("depth.inc24", paletted);
    SetEnabled("col.editpal", paletted);
    SetEnabled("col.savepal", paletted);
    // As PSP: the histogram functions on greyscale and 16 million colour images.
    SetEnabled("hist.equalize", d && d->colorMode != doc::ColorMode::Palette);
    SetEnabled("hist.stretch", d && d->colorMode != doc::ColorMode::Palette);
    for (const char* c : {"col.colorize", "adj.mixer", "adj.balance", "adj.hsl", "adj.huemap", "adj.rgb"})
        SetEnabled(c, d && !grey);
    // The colour panel shows the image's palette, and the swatches the colours it can hold.
    if (Rml::Element* field = doc_->GetElementById("cp-field-inner"); field && Attr(field, "paint") != (paletted ? "palette-field" : "hsl-field"))
        field->SetAttribute("paint", paletted ? "palette-field" : "hsl-field");
    UpdateColors();
    SetEnabled("sel.defloat", floating);
    for (const char* c : {"paste.newimage", "paste.newlayer", "paste.newselection", "paste.transparent", "paste.into"})
        SetEnabled(c, !clipboard_.Empty() && (d || std::string(c) == "paste.newimage"));
    menus_->SetChecked("sel.hide", d && d->marqueeHidden);
    for (const auto& im : windows_->Images())
        windows_->SyncCanvasSize(im.get());
    SetEnabled("view.normal", active && active->zoom != 1.f);
    SetMenuLabel("edit.undo", d && d->CanUndo() ? "<u>U</u>ndo " + Escape(d->UndoName()) : "<u>U</u>ndo Unavailable");
    SetMenuLabel("edit.redo", d && d->CanRedo() ? "<u>R</u>edo " + Escape(d->RedoName()) : "<u>R</u>edo");

    // Window titles and the Window menu list.
    std::vector<std::string> titles;
    int activeIndex = -1;
    for (size_t i = 0; i < windows_->Images().size(); ++i) {
        WindowManager::Image* im = windows_->Images()[i].get();
        windows_->UpdateTitle(im);
        titles.push_back(im->Title());
        if (im == active)
            activeIndex = int(i);
    }
    menus_->SetWindowList(titles, activeIndex);

    // Status bar, window title, layer palette and overview.
    if (Rml::Element* info = doc_->GetElementById("status-img")) {
        const std::string colors = !d || d->colorMode == doc::ColorMode::Rgb ? "16 Million"
            : d->colorMode == doc::ColorMode::Greyscale                       ? "256 Greys"
                                                                              : std::format("{} Colors", d->palette.size());
        const std::string text = d ? std::format("Image:  {} x {} x {} - {:.1f} KBytes", d->Width(), d->Height(), colors,
                                         double(d->Width()) * d->Height() * 4 / 1024.0 + 1.0)
                                   : "Image: None";
        if (info->GetInnerRML() != text)
            info->SetInnerRML(text);
    }

    const std::string layer = d ? d->Current().name : std::string();
    if (Rml::Element* title = doc_->GetElementById("layers-title")) {
        const std::string t = d ? "Layer Palette - " + Escape(layer) + (d->EditingMask() ? " - Mask" : "") : "Layer Palette";
        if (title->GetInnerRML() != t)
            title->SetInnerRML(t);
    }
    layers_->Refresh();
    SetEnabled("layer.delete", d && d->LayerCount() > 1);
    SetEnabled("layer.promote", d && d->Current().background);
    SetEnabled("merge.visible", d && d->LayerCount() > 1);
    SetEnabled("merge.with", d && d->LayerCount() > 1);
    SetEnabled("merge.all", d && d->LayerCount() > 1);
    // Masks: of the current layer.
    const bool masked = d && d->Current().HasMask();
    for (const char* c : {"mask.delete", "mask.invert", "mask.edit"})
        SetEnabled(c, masked);
    // Merging needs pixels of the layer's own (markup layers are drawn again from their markup).
    SetEnabled("mask.merge", masked && d->Current().kind == doc::LayerKind::Raster);
    menus_->SetChecked("mask.edit", masked && d->EditingMask());
    menus_->SetChecked("mask.invert", masked && d->Current().maskInverted);
    // Layers only in 16 million colour images: after the rules above, which these override.
    const bool layersAllowed = d && !d->Paletted();
    for (const char* c : {"layer.newraster", "layer.newvector", "layer.newhtml", "layer.newshader", "layer.newskin", "layer.duplicate", "adjlayer.brightness",
             "adjlayer.mixer", "adjlayer.balance", "adjlayer.curves", "adjlayer.hsl", "adjlayer.invert", "adjlayer.levels", "adjlayer.posterize",
             "adjlayer.threshold"})
        SetEnabled(c, layersAllowed);
    if (d && d->Paletted())
        for (const char* c : {"layer.promote", "sel.promote", "paste.newlayer"})
            SetEnabled(c, false);
    RebuildLayerMenu(d);
    // Tool Options zoom box follows the active image.
    if (auto* zoom = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("opt-zoom")); zoom && active) {
        const std::string v = std::format("{:g}", std::round(WindowManager::ShownZoom(active->zoom) * 1000) / 1000);
        if (zoom->GetValue() != v)
            zoom->SetValue(v);
    }
    if (Rml::Element* thumb = doc_->GetElementById("overview-thumb")) {
        if (active)
            thumb->SetAttribute("paint", "overview");
        else
            thumb->RemoveAttribute("paint");
    }
}

// ---- dialogs -----------------------------------------------------------------

void App::ShowDialog(const std::string& id)
{
    Rml::Element* dlg = doc_->GetElementById(id);
    if (!dlg)
        return;
    menus_->CloseAll();
    for (const std::string& below : dialogs_)
        if (Rml::Element* b = doc_->GetElementById(below))
            b->SetClass("under", true);
    dialogs_.push_back(id);
    doc_->GetElementById("modal-shade")->SetClass("shown", true);
    dlg->SetClass("shown", true);
    dlg->SetClass("under", false);
    doc_->UpdateDocument();
    const Rml::Vector2i dim = context_->GetDimensions();
    const Rml::Vector2f s = Size(dlg);
    SetPx(dlg, "left", std::round((float(dim.x) - s.x) / 2));
    SetPx(dlg, "top", std::round((float(dim.y) - s.y) / 2.5f));
    if (id == "dlg-new")
        UpdateNewImageMemory();
    if (id == "dlg-file")
        if (auto* name = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("fd-name"))) {
            // The name is selected, so typing replaces it (as in Windows).
            name->Focus();
            name->SetSelectionRange(0, int(name->GetValue().size()));
        }
}

void App::CloseDialog()
{
    if (dialogs_.empty())
        return;
    if (Rml::Element* dlg = doc_->GetElementById(dialogs_.back())) {
        dlg->SetClass("shown", false);
        // A hidden text box must not keep the keyboard.
        if (Rml::Element* focus = context_->GetFocusElement(); focus && IsInside(focus, dlg))
            focus->Blur();
    }
    dialogs_.pop_back();
    if (dialogs_.empty())
        doc_->GetElementById("modal-shade")->SetClass("shown", false);
    else if (Rml::Element* top = doc_->GetElementById(dialogs_.back()))
        top->SetClass("under", false);
}

void App::MessageBox(const std::string& title, const std::string& text, const std::string& icon, const std::vector<std::string>& buttons,
    Answer answer)
{
    static const std::pair<const char*, const char*> icons[] = {{"warning", "filled/alert-triangle"}, {"question", "filled/help-circle"},
        {"info", "filled/info-circle"}, {"error", "filled/alert-triangle"}};
    static const std::pair<const char*, const char*> colors[] = {{"warning", "#d0a000"}, {"question", "#0a246a"}, {"info", "#0a246a"}, {"error", "#c00000"}};
    if (Rml::Element* t = doc_->GetElementById("msg-title"))
        t->SetInnerRML(Escape(title));
    if (Rml::Element* t = doc_->GetElementById("msg-text"))
        t->SetInnerRML(text);
    if (Rml::Element* ic = doc_->GetElementById("msg-icon")) {
        for (auto [k, v] : icons)
            if (icon == k)
                ic->SetAttribute("icon", v);
        for (auto [k, v] : colors)
            if (icon == k)
                ic->SetProperty("color", v);
    }
    std::string rml;
    for (size_t i = 0; i < buttons.size(); ++i)
        rml += std::format(R"(<div class="button{}" cmd="msg.{}">{}</div>)", i == 0 ? " default" : "", i, buttons[i]);
    if (Rml::Element* b = doc_->GetElementById("msg-buttons"))
        b->SetInnerRML(rml);
    messageAnswer_ = std::move(answer);
    // Remember how many buttons there are, for Esc.
    doc_->GetElementById("dlg-msg")->SetAttribute("buttons", int(buttons.size()));
    ShowDialog("dlg-msg");
}

double App::NewImagePixelsPerUnit(const std::string& units) const
{
    if (units == "px")
        return 1;
    // The resolution as pixels per inch.
    double res = ToolOptions::NumEditNumber(doc_->GetElementById("new-res"));
    if (newResUnit_ == "ppcm")
        res *= 2.54;
    res = std::max(1.0, res);
    return units == "in" ? res : units == "cm" ? res / 2.54 : res / 25.4;
}

void App::SetNewImageUnits(const std::string& units)
{
    // Width and Height kept the same size, shown in the new units (whole pixels; inches and centimetres to two places,
    // millimetres to one).
    Rml::Element* w = doc_->GetElementById("new-width");
    Rml::Element* h = doc_->GetElementById("new-height");
    if (!w || !h)
        return;
    const double from = NewImagePixelsPerUnit(newUnits_), to = NewImagePixelsPerUnit(units);
    const double pw = ToolOptions::NumEditNumber(w) * from, ph = ToolOptions::NumEditNumber(h) * from;
    const int places = units == "px" ? 0 : units == "mm" ? 1 : 2;
    for (Rml::Element* e : {w, h}) {
        e->SetAttribute("decimals", std::to_string(places));
        e->SetAttribute("min", std::format("{}", 1 / to));
        e->SetAttribute("max", std::format("{}", 20000 / to));
    }
    newUnits_ = units;
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("new-units")); sel && sel->GetValue() != units)
        sel->SetValue(units);
    ToolOptions::SetNumEditNumber(w, pw / to);
    ToolOptions::SetNumEditNumber(h, ph / to);
}

void App::UpdateNewImageMemory()
{
    Rml::Element* w = doc_->GetElementById("new-width");
    Rml::Element* h = doc_->GetElementById("new-height");
    Rml::Element* mem = doc_->GetElementById("new-mem");
    if (!w || !h || !mem)
        return;
    // The size list names the size when it is one of its own (in its units), else Custom.
    if (auto* preset = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("new-preset"))) {
        std::string match;
        for (int i = 0; i < preset->GetNumOptions(); ++i) {
            const std::string value = preset->GetOption(i)->GetAttribute<Rml::String>("value", "");
            const auto colon = value.find(':');
            const std::string units = colon == std::string::npos ? "px" : value.substr(0, colon);
            double pw = 0, ph = 0;
            if (units == newUnits_ && std::sscanf(value.c_str() + (colon == std::string::npos ? 0 : colon + 1), "%lfx%lf", &pw, &ph) == 2 &&
                std::abs(pw - ToolOptions::NumEditNumber(w)) < 0.01 && std::abs(ph - ToolOptions::NumEditNumber(h)) < 0.01)
                match = value;
        }
        if (preset->GetValue() != match)
            preset->SetValue(match);
    }
    const double k = NewImagePixelsPerUnit(newUnits_);
    const long pw = std::clamp(std::lround(ToolOptions::NumEditNumber(w) * k), 1L, 20000L), ph = std::clamp(std::lround(ToolOptions::NumEditNumber(h) * k), 1L, 20000L);
    const double kb = double(pw) * double(ph) * 4 / 1024.0 + 1.0;
    const std::string memory = kb >= 1024 ? std::format("{:.1f} MBytes", kb / 1024.0) : std::format("{:.1f} KBytes", kb);
    // In other units the pixels it makes are shown too.
    mem->SetInnerRML(newUnits_ == "px" ? "Memory Required: " + memory : std::format("{} x {} pixels, {}", pw, ph, memory));
}

void App::ApplyScheme()
{
    NvgRenderer::UseScheme();
    std::ifstream in(resourceDir_ + "/ui/psp.rcss");
    std::stringstream rcss;
    rcss << in.rdbuf();
    if (auto sheet = Rml::Factory::InstanceStyleSheetString(scheme::Fill(rcss.str())))
        doc_->SetStyleSheetContainer(std::move(sheet));
}

void App::TogglePalette(const std::string& paletteId)
{
    windows_->SetPaletteVisible(paletteId, !windows_->IsPaletteVisible(paletteId), true);
}

// ---- colours -----------------------------------------------------------------

void App::UpdateColors()
{
    auto set = [&](const char* id, unsigned rgb) {
        if (Rml::Element* el = doc_->GetElementById(id))
            el->SetProperty("background-color", Hex(rgb));
    };
    // As the active image can hold them: greys for a Greyscale image, the nearest entries of a palette.
    set("cp-fg", ImageColor(fg_));
    set("cp-fg-small", ImageColor(fg_));
    set("cp-bg", ImageColor(bg_));
    set("cp-bg-small", ImageColor(bg_));
}

void App::ShowPixelReadout(const doc::Rgba* c)
{
    Rml::Element* r = doc_->GetElementById("cp-r");
    Rml::Element* g = doc_->GetElementById("cp-g");
    Rml::Element* b = doc_->GetElementById("cp-b");
    Rml::Element* preview = doc_->GetElementById("cp-preview");
    auto set = [](Rml::Element* e, const std::string& v) {
        if (e && e->GetInnerRML() != v)
            e->SetInnerRML(v);
    };
    if (!c) {
        set(r, "--");
        set(g, "--");
        set(b, "--");
        if (preview && Attr(preview, "paint") != "no-color")
            preview->SetAttribute("paint", "no-color");
        return;
    }
    set(r, std::to_string(c->r));
    set(g, std::to_string(c->g));
    set(b, std::to_string(c->b));
    preview->SetAttribute("paint", "swatch");
    preview->SetAttribute("color", Hex(c->Rgb()));
}

void App::UpdateColorReadout(Rml::Element* field, Rml::Vector2f mouse)
{
    if (!field) {
        ShowPixelReadout(nullptr);
        return;
    }
    if (doc::Document* d = ActiveDocument(); d && d->Paletted()) {
        const int i = palettes_->FieldCell(field, mouse.x, mouse.y);
        ShowPixelReadout(i >= 0 ? &d->palette[size_t(i)] : nullptr);
        return;
    }
    const Rml::Vector2f p = Pos(field), s = Size(field);
    unsigned char rgb[3];
    HslFieldColor((mouse.x - p.x) / std::max(1.f, s.x - 1), (mouse.y - p.y) / std::max(1.f, s.y), rgb);
    const doc::Rgba c{rgb[0], rgb[1], rgb[2], 255};
    ShowPixelReadout(&c);
}

// ---- files -------------------------------------------------------------------

void App::LoadSettings()
{
    // Remembered state lives in pictur.db (see SettingsDb).
    SettingsDb& db = Db();
    lastDir_ = db.Get("files.last_dir", "");
    recent_ = db.RecentFiles();
    if (recent_.size() > kMaxRecent)
        recent_.resize(kMaxRecent);
    auto color = [&](const char* key, unsigned fallback) {
        const std::string v = db.Get(key, "");
        return v.size() == 6 ? unsigned(std::strtoul(v.c_str(), nullptr, 16)) : fallback;
    };
    fg_ = color("colors.fg", fg_);
    // The transparency checkerboard as File > Preferences > Transparency left it (else pictur.conf's).
    if (auto size = db.Get("transparency.size"))
        Checker().size = std::clamp(std::atoi(size->c_str()), 1, 64);
    Checker().light = color("transparency.light", Checker().light);
    Checker().dark = color("transparency.dark", Checker().dark);
    Checker().wireOpacity = std::clamp(std::atoi(db.Get("transparency.wire", "50").c_str()), 0, 100);
    Checker().stripes = db.Get("background.pattern", "plain") == "stripes";
    Checker().stripe1 = color("background.stripe1", Checker().stripe1);
    Checker().stripe2 = color("background.stripe2", Checker().stripe2);
    bg_ = color("colors.bg", bg_);
    recentColors_.clear();
    std::istringstream recent(db.Get("colors.recent", ""));
    for (std::string hex; std::getline(recent, hex, ',');)
        if (hex.size() == 6 && recentColors_.size() < 10)
            recentColors_.push_back(unsigned(std::strtoul(hex.c_str(), nullptr, 16)));
    // 16 custom colours of the Color dialog, comma separated.
    windows_->LoadState();
    swatches_->Load();
    doc::Symmetry().mirror = Db().Get("view.mirror", "0") == "1";
    doc::Symmetry().wrap = Db().Get("view.wrap", "0") == "1";
    menus_->SetChecked("view.mirror", doc::Symmetry().mirror);
    menus_->SetChecked("view.wrap", doc::Symmetry().wrap);
    histogram_->LoadState();
    menus_->SetChecked("view.rulers", windows_->Rulers());
    ShowUiScale();
    {
        CanvasController::GridGuides& g = canvas_->Grid();
        auto flag = [&](const char* key, bool fallback) { return db.Get(key, fallback ? "1" : "0") == "1"; };
        g.showGrid = flag("grid.show", false);
        g.showGuides = flag("grid.guides", true);
        g.snapGrid = flag("grid.snapgrid", false);
        g.snapGuides = flag("grid.snapguides", false);
        g.units = std::clamp(std::atoi(db.Get("grid.units", "0").c_str()), 0, 3);
        g.columns = std::clamp(std::atoi(db.Get("grid.columns", "3").c_str()), 1, 1000);
        g.rows = std::clamp(std::atoi(db.Get("grid.rows", "3").c_str()), 1, 1000);
        g.hSpacing = std::max(0.01f, std::strtof(db.Get("grid.hspacing", "10").c_str(), nullptr));
        g.vSpacing = std::max(0.01f, std::strtof(db.Get("grid.vspacing", "10").c_str(), nullptr));
        g.gridColor = color("grid.color", g.gridColor);
        g.guideColor = color("grid.guidecolor", g.guideColor);
        g.snapPoint = std::clamp(std::atoi(db.Get("grid.snappoint", "0").c_str()), 0, 8);
        g.influence = std::clamp(std::atoi(db.Get("grid.influence", "15").c_str()), 1, 100);
        SyncGridMenu();
    }
    tools_->LoadState();
    styles_->LoadState();
    for (const char* panel : {"toolstrip", "colorpanel"})
        if (auto shown = db.Get(std::string("ui.") + panel + ".visible"); shown && *shown == "0") {
            doc_->GetElementById(panel)->SetProperty("display", "none");
            if (Rml::Element* b = doc_->GetElementById(std::string("tb-") + panel))
                b->SetClass("checked", false);
        }
    const std::string custom = db.Get("colors.custom", "");
    size_t pos = 0;
    for (size_t i = 0; i < 16 && pos < custom.size(); ++i) {
        colors_->CustomColors()[i] = unsigned(std::strtoul(custom.c_str() + pos, nullptr, 16));
        pos = custom.find(',', pos);
        if (pos == std::string::npos)
            break;
        ++pos;
    }
}

void App::SaveSettings() const
{
    SettingsDb& db = Db();
    db.Begin();
    db.Set("files.last_dir", lastDir_);
    styles_->SaveState();
    swatches_->SaveState();
    histogram_->SaveState();
    db.Set("colors.fg", std::format("{:06x}", fg_ & 0xFFFFFF));
    std::string recent;
    for (unsigned rgb : recentColors_)
        recent += (recent.empty() ? "" : ",") + std::format("{:06x}", rgb & 0xFFFFFF);
    db.Set("colors.recent", recent);
    db.Set("transparency.size", std::to_string(Checker().size));
    db.Set("transparency.light", std::format("{:06x}", Checker().light & 0xFFFFFF));
    db.Set("transparency.dark", std::format("{:06x}", Checker().dark & 0xFFFFFF));
    db.Set("transparency.wire", std::to_string(Checker().wireOpacity));
    db.Set("background.pattern", Checker().stripes ? "stripes" : "plain");
    db.Set("background.stripe1", std::format("{:06x}", Checker().stripe1 & 0xFFFFFF));
    db.Set("background.stripe2", std::format("{:06x}", Checker().stripe2 & 0xFFFFFF));
    {
        const CanvasController::GridGuides& g = canvas_->Grid();
        db.Set("grid.show", g.showGrid ? "1" : "0");
        db.Set("grid.guides", g.showGuides ? "1" : "0");
        db.Set("grid.snapgrid", g.snapGrid ? "1" : "0");
        db.Set("grid.snapguides", g.snapGuides ? "1" : "0");
        db.Set("grid.units", std::to_string(g.units));
        db.Set("grid.columns", std::to_string(g.columns));
        db.Set("grid.rows", std::to_string(g.rows));
        db.Set("grid.hspacing", std::format("{:g}", g.hSpacing));
        db.Set("grid.vspacing", std::format("{:g}", g.vSpacing));
        db.Set("grid.color", std::format("{:06x}", g.gridColor & 0xFFFFFF));
        db.Set("grid.guidecolor", std::format("{:06x}", g.guideColor & 0xFFFFFF));
        db.Set("grid.snappoint", std::to_string(g.snapPoint));
        db.Set("grid.influence", std::to_string(g.influence));
    }
    db.Set("colors.bg", std::format("{:06x}", bg_ & 0xFFFFFF));
    std::string custom;
    for (size_t i = 0; i < 16; ++i)
        custom += std::format("{}{:06x}", i ? "," : "", colors_->CustomColors()[i] & 0xFFFFFF);
    db.Set("colors.custom", custom);
    db.SetRecentFiles(recent_);
    windows_->SaveState();
    tools_->SaveState();
    for (const char* panel : {"toolstrip", "colorpanel"})
        db.Set(std::string("ui.") + panel + ".visible",
            doc_->GetElementById(panel)->GetComputedValues().display() == Rml::Style::Display::None ? "0" : "1");
    db.Commit();
}

void App::AddRecent(const std::string& path)
{
    recent_.erase(std::remove(recent_.begin(), recent_.end(), path), recent_.end());
    recent_.insert(recent_.begin(), path);
    if (recent_.size() > kMaxRecent)
        recent_.resize(kMaxRecent);
    lastDir_ = fs::path(path).parent_path().string();
    RebuildRecentMenu();
    SaveSettings();
}

void App::RebuildRecentMenu()
{
    Rml::Element* list = doc_->GetElementById("recent-list");
    if (!list)
        return;
    std::string rml;
    for (size_t i = 0; i < recent_.size(); ++i)
        rml += std::format(R"(<mi cmd="file.recent" index="{}" status="Open {}"><u>{}</u> {}</mi>)", i, Escape(recent_[i]), i + 1,
            Escape(FileName(recent_[i])));
    if (rml.empty())
        rml = R"(<div class="header">Recent File</div>)";
    list->SetInnerRML(rml);
    menus_->Refresh();
}

// Picture tubes: "<name>.tube" settings beside their image in resources/tubes.
void App::LoadTubes()
{
    tubeFiles_.clear();
    std::vector<TubeChoice> choices;
    std::error_code ec;
    // A GIMP image hose (.gih) is a tube too; a .tube beside it only overrides its settings. The user's folder first: a
    // tube there wins over Pictur's own of the same name.
    for (const std::string& dir : tubeDirs_)
    for (const auto& it : std::filesystem::directory_iterator(dir, ec)) {
        // A name already found in an earlier folder stays that folder's.
        if (const auto known = tubeFiles_.find(it.path().stem().string());
            known != tubeFiles_.end() && std::filesystem::path(known->second).parent_path() != it.path().parent_path())
            continue;
        const std::string ext = it.path().extension().string();
        const std::string stem = it.path().stem().string();
        if (ext == ".gih" || (ext == ".tube" && !tubeFiles_.contains(stem)))
            tubeFiles_[stem] = it.path().string();
    }
    for (auto it = tubeFiles_.begin(); it != tubeFiles_.end();) {
        std::filesystem::path gih = it->second;
        gih.replace_extension(".gih");
        if (it->second.ends_with(".tube") && std::filesystem::exists(gih))
            it->second = gih.string();
        doc::Tube t;
        if (!doc::LoadTube(it->second, t, false)) {
            it = tubeFiles_.erase(it);
            continue;
        }
        choices.push_back({it->first, t.step, int(t.placement), int(t.selection)});
        ++it;
    }
    std::sort(choices.begin(), choices.end(), [](const TubeChoice& a, const TubeChoice& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
            [](unsigned char x, unsigned char y) { return std::tolower(x) < std::tolower(y); });
    });
    tools_->SetTubes(std::move(choices));
}

void App::ImportTube()
{
    std::string dir = Db().Get("tube.importdir", "");
    if (dir.empty())
        dir = platform::HomeDir().string();
    files_->Prepare(FileDialog::Mode::Open, "Import Picture Tube", dir, "",
        [this](const std::string& path) {
            Db().Set("tube.importdir", std::filesystem::path(path).parent_path().string());
            std::string name, error;
            std::error_code ec;
            std::filesystem::create_directories(tubeDir_, ec); // imported tubes go into the user's folder
            if (!doc::ImportTub(path, tubeDir_, name, error)) {
                MessageBox("Import Picture Tube", Escape(error), "warning", {"OK"}, {});
                return;
            }
            LoadTubes();
            tools_->ChooseTube(name);
            SetStatus(std::format("Imported the picture tube \"{}\".", name));
        },
        {{"Paint Shop Pro Picture Tube (*.tub)", {"tub"}}, {"All Files (*.*)", {}}});
    ShowDialog("dlg-file");
}

bool App::OpenFile(const std::string& path)
{
    // Already open: just bring it forward.
    for (const auto& im : windows_->Images())
        if (im->doc->path == path) {
            windows_->Activate(im.get());
            return true;
        }
    std::string error;
    auto document = doc::Document::Load(path, error);
    if (!document) {
        MessageBox("Pictur", std::format("Unable to open {}:<br/>{}", Escape(FileName(path)), Escape(error)), "error", {"OK"}, {});
        return false;
    }
    windows_->CreateImage(std::move(document));
    AddRecent(path);
    return true;
}

void App::OpenDropped(const std::vector<std::string>& paths)
{
    glfwFocusWindow(window_);
    if (!dialogs_.empty()) {
        SetStatus("Close the dialog first to open the dropped files.");
        return;
    }
    std::string failed;
    for (const std::string& path : paths) {
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec))
            continue;
        const auto& images = windows_->Images();
        if (const auto open = std::find_if(images.begin(), images.end(), [&](const auto& im) { return im->doc->path == path; }); open != images.end()) {
            windows_->Activate(open->get());
            continue;
        }
        std::string error;
        auto document = doc::Document::Load(path, error);
        if (!document) {
            failed += std::format("<br/>{}: {}", Escape(FileName(path)), Escape(error));
            continue;
        }
        windows_->CreateImage(std::move(document));
        AddRecent(path);
    }
    if (!failed.empty())
        MessageBox("Pictur", "Unable to open:" + failed, "error", {"OK"}, {});
}

void App::ShowOpenDialog()
{
    std::string dir = lastDir_.empty() ? Conf().String("files.start_dir", "") : lastDir_;
    if (dir.empty())
        dir = platform::HomeDir().string();
    files_->Prepare(FileDialog::Mode::Open, "Open", dir, "", [this](const std::string& path) { OpenFile(path); });
    ShowDialog("dlg-file");
}

namespace {

// An SVG length in pixels (96 per inch); 0 when missing, a percentage or unreadable.
float SvgLength(const char* text)
{
    std::string v = text ? text : "";
    char* end = nullptr;
    const float n = std::strtof(v.c_str(), &end);
    if (end == v.c_str() || n <= 0)
        return 0;
    std::string unit = end;
    unit.erase(std::remove_if(unit.begin(), unit.end(), [](unsigned char c) { return std::isspace(c); }), unit.end());
    if (unit.empty() || unit == "px")
        return n;
    if (unit == "in")
        return n * 96;
    if (unit == "cm")
        return n * 96 / 2.54f;
    if (unit == "mm")
        return n * 96 / 25.4f;
    if (unit == "pt")
        return n * 96 / 72;
    if (unit == "pc")
        return n * 16;
    if (unit == "em")
        return n * 16;
    return 0;
}

} // namespace

void App::ImportSvg(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const std::string svg = text.str();
    pugi::xml_document xml;
    pugi::xml_node root;
    if (in && xml.load_string(svg.c_str()))
        root = xml.document_element();
    std::string name = root ? std::string(root.name()) : "";
    if (const size_t colon = name.find(':'); colon != std::string::npos)
        name = name.substr(colon + 1);
    if (name != "svg") {
        MessageBox("Import SVG", std::format("{} is not an SVG drawing.", Escape(FileName(path))), "warning", {"OK"}, {});
        return;
    }
    // The size: width and height, else the viewBox's, else 512.
    float w = SvgLength(root.attribute("width").value()), h = SvgLength(root.attribute("height").value());
    float vb[4]{};
    std::string box = root.attribute("viewBox").value();
    std::replace(box.begin(), box.end(), ',', ' ');
    std::istringstream boxIn(box);
    const bool hasBox = bool(boxIn >> vb[0] >> vb[1] >> vb[2] >> vb[3]) && vb[2] > 0 && vb[3] > 0;
    if (hasBox) {
        if (w <= 0 && h <= 0)
            w = vb[2], h = vb[3];
        else if (w <= 0)
            w = h * vb[2] / vb[3];
        else if (h <= 0)
            h = w * vb[3] / vb[2];
    }
    if (w <= 0)
        w = 512;
    if (h <= 0)
        h = 512;
    const int iw = std::clamp(int(std::lround(w)), 1, 20000), ih = std::clamp(int(std::lround(h)), 1, 20000);
    auto doc = std::make_unique<doc::Document>(iw, ih, true, 0xFFFFFF);
    doc->AddLayer("Vector1");
    doc->Current().kind = doc::LayerKind::Vector;
    doc->Current().markup = svg;
    doc->modified = false;
    if (WindowManager::Image* image = windows_->CreateImage(std::move(doc))) {
        image->name = std::filesystem::path(path).stem().string();
        windows_->UpdateTitle(image);
    }
    RefreshImageState();
}

bool App::WriteImage(WindowManager::Image* image, const std::string& path, bool copy)
{
    doc::Document& d = *image->doc;
    const std::string oldPath = d.path;
    const bool oldModified = d.modified;
    std::string error;
    if (!d.Save(path, error, std::clamp(Conf().Int("files.jpeg_quality", 90), 1, 100))) {
        MessageBox("Pictur", std::format("Unable to save {}:<br/>{}", Escape(FileName(path)), Escape(error)), "error", {"OK"}, {});
        return false;
    }
    if (copy) {
        d.path = oldPath;
        d.modified = oldModified;
    } else {
        image->name = FileName(path);
    }
    AddRecent(path);
    SetStatus(std::format("Saved {}", path));
    RefreshImageState();
    return true;
}

void App::Save(WindowManager::Image* image, std::function<void()> then)
{
    if (!image)
        return;
    if (!image->doc->path.empty() && doc::Document::CanSave(image->doc->path)) {
        if (WriteImage(image, image->doc->path, false) && then)
            then();
        return;
    }
    SaveAs(image, false, std::move(then));
}

void App::SaveAs(WindowManager::Image* image, bool copy, std::function<void()> then)
{
    if (!image)
        return;
    std::string dir = lastDir_, name = image->name;
    if (!image->doc->path.empty()) {
        dir = fs::path(image->doc->path).parent_path().string();
        name = FileName(image->doc->path);
    }
    if (!doc::Document::CanSave(name))
        name = fs::path(name).replace_extension("pictur").string();
    if (dir.empty())
        dir = Conf().String("files.start_dir", "");
    if (dir.empty())
        dir = platform::HomeDir().string();
    files_->Prepare(FileDialog::Mode::Save, copy ? "Save Copy As" : "Save As", dir, name,
        [this, image, copy, then = std::move(then)](const std::string& path) {
            if (WriteImage(image, path, copy) && then)
                then();
        });
    ShowDialog("dlg-file");
}

void App::CloseImage(WindowManager::Image* image, std::function<void()> then)
{
    if (!image)
        return;
    auto close = [this, image, then] {
        windows_->Close(image);
        if (then)
            then();
    };
    if (!image->doc->modified) {
        close();
        return;
    }
    windows_->Activate(image);
    MessageBox("Pictur", std::format("Save changes to {}?", Escape(image->name)), "warning", {"Yes", "No", "Cancel"},
        [this, image, close](int button) {
            if (button == 0)
                Save(image, close);
            else if (button == 1)
                close();
        });
}

void App::CloseAllImages(std::function<void()> then)
{
    if (windows_->Images().empty()) {
        if (then)
            then();
        return;
    }
    CloseImage(windows_->Images().back().get(), [this, then] { CloseAllImages(then); });
}

void App::RequestQuit()
{
    glfwSetWindowShouldClose(window_, GLFW_FALSE);
    // The splash screen (and Help > About, the same) goes with the window; other dialogs keep it open.
    if (TopDialog() == "dlg-splash")
        CloseDialog();
    if (!dialogs_.empty())
        return;
    CloseAllImages([this] {
        SaveSettings();
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
    });
}

void App::EditImage(const char* name, const std::function<doc::IRect(doc::Document&)>& op)
{
    WindowManager::Image* image = windows_->Active();
    if (!image || canvas_->Busy())
        return;
    doc::Document& d = *image->doc;
    d.BeginEdit();
    d.EndEdit(name, op(d));
    RefreshImageState();
}

// ---- commands ----------------------------------------------------------------

bool App::IsLayerAddingCommand(const std::string& cmd)
{
    static const char* const commands[] = {"layer.newraster", "layer.newvector", "layer.newhtml", "layer.newshader", "layer.newskin", "layer.duplicate",
        "layer.promote", "sel.promote", "paste.newlayer"};
    return cmd.starts_with("adjlayer.") || std::find(std::begin(commands), std::end(commands), cmd) != std::end(commands);
}

void App::Execute(const std::string& cmd, Rml::Element* source)
{
    if (cmd.starts_with("palette.") || cmd == "win.min" || cmd == "win.max") {
        windows_->Command(cmd, source);
        return;
    }
    if (cmd == "win.close" && source && ClosestClass(source, "mdi")) {
        CloseImage(windows_->FindByElement(source));
        return;
    }
    // Layers only in 16 million colour images (Increase Color Depth first).
    if (IsLayerAddingCommand(cmd))
        if (const doc::Document* d = ActiveDocument(); d && d->Paletted()) {
            SetStatus("Layers need a 16 million color image: use Colors > Increase Color Depth > 16 Million Colors first.");
            return;
        }
    if (cmd.starts_with("msg.")) {
        const int buttons = doc_->GetElementById("dlg-msg")->GetAttribute<int>("buttons", 1);
        const int index = cmd == "msg.cancel" ? buttons - 1 : std::atoi(cmd.c_str() + 4);
        Answer answer = std::move(messageAnswer_);
        messageAnswer_ = {};
        CloseDialog();
        if (answer)
            answer(index);
        return;
    }
    if (cmd.starts_with("dialog.")) {
        const std::string top = TopDialog();
        if (cmd == "dialog.ok" && top == "dlg-new") {
            // Width and Height in their units, made pixels by the resolution.
            const double k = NewImagePixelsPerUnit(newUnits_);
            const int w = int(std::clamp(std::lround(ToolOptions::NumEditNumber(doc_->GetElementById("new-width")) * k), 1L, 20000L));
            const int h = int(std::clamp(std::lround(ToolOptions::NumEditNumber(doc_->GetElementById("new-height")) * k), 1L, 20000L));
            std::string bg = "transparent";
            if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("new-bg")))
                bg = sel->GetValue();
            const unsigned color = bg == "white" ? 0xFFFFFF : bg == "black" ? 0x000000 : bg == "fg" ? fg_ : bg == "bg" ? bg_ : 0xFFFFFF;
            CloseDialog();
            windows_->CreateImage(std::make_unique<doc::Document>(w, h, bg == "transparent", color));
        } else if (cmd == "dialog.ok" && top == "dlg-color") {
            colors_->Update();
            CloseDialog();
            colors_->Accept();
            SaveSettings();
        } else if (cmd == "dialog.ok" && top == "dlg-palpick") {
            (pickBackground_ ? bg_ : fg_) = palettes_->Picked();
            RememberColor(palettes_->Picked());
            CloseDialog();
            UpdateColors();
        } else if (cmd == "dialog.ok" && top == "dlg-paledit") {
            if (doc::Document* d = ActiveDocument())
                palettes_->AcceptEdit(*d);
            CloseDialog();
            RefreshImageState();
        } else if (cmd == "dialog.ok" && AdjustDialogs::Handles(top)) {
            if (doc::Document* d = ActiveDocument(); d && !adjust_->Apply(top).empty())
                d->modified = true;
            CloseDialog();
            RefreshImageState();
        } else if (cmd == "dialog.ok" && ImageDialogs::Handles(top)) {
            WindowManager::Image* image = windows_->Active();
            std::string error;
            if (image && !imageDialogs_->Apply(top, *image->doc, doc::Rgba::FromRgb(bg_), error)) {
                MessageBox("Pictur", error, "warning", {"OK"}, {});
                return;
            }
            CloseDialog();
            RefreshImageState();
        } else if (cmd == "dialog.ok" && top == "dlg-tube") {
            AcceptTubeOptions();
        } else if (cmd == "dialog.ok" && top == "dlg-texture") {
            styles_->AcceptTextureDialog();
            CloseDialog();
            SaveSettings();
        } else if (cmd == "dialog.ok" && top == "dlg-gradient") {
            styles_->AcceptGradientDialog();
            CloseDialog();
            SaveSettings();
        } else if (cmd == "dialog.ok" && top == "dlg-text") {
            AcceptTextDialog();
            CloseDialog();
            RefreshImageState();
        } else if (cmd == "dialog.ok" && top == "dlg-colorscheme") {
            ApplyColorScheme();
            CloseDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-gifanim") {
            // Save...: where the animation goes, then written.
            const doc::GifAnimationOptions options = gifDialog_->Options();
            doc::Document* target = gifDialog_->Target();
            CloseDialog();
            std::string name = "animation";
            for (const auto& im : windows_->Images())
                if (im->doc.get() == target)
                    name = std::filesystem::path(im->name).stem().string();
            std::string dir = Db().Get("gifanim.dir", "");
            if (dir.empty())
                dir = lastDir_.empty() ? platform::HomeDir().string() : lastDir_;
            files_->Prepare(FileDialog::Mode::Save, "Export GIF Animation", dir, name + ".gif",
                [this, target, options](const std::string& path) {
                    Db().Set("gifanim.dir", std::filesystem::path(path).parent_path().string());
                    const auto& images = windows_->Images();
                    if (std::none_of(images.begin(), images.end(), [&](const auto& im) { return im->doc.get() == target; })) {
                        SetStatus("The image was closed.");
                        return;
                    }
                    std::string error;
                    if (!doc::SaveGifAnimation(*target, path, options, error)) {
                        MessageBox("Export GIF Animation", Escape(error), "warning", {"OK"}, {});
                        return;
                    }
                    std::error_code ec;
                    SetStatus(std::format("Saved {} ({})", path, std::format("{:.1f} KB", std::filesystem::file_size(path, ec) / 1024.0)));
                },
                {{"GIF - CompuServe Graphics Interchange (*.gif)", {"gif"}}});
            ShowDialog("dlg-file");
        } else if (cmd == "dialog.ok" && top == "dlg-model3d") {
            // The model painted onto the layer, as the preview shows it.
            if (!models_)
                models_ = std::make_unique<ModelRenderer>();
            std::string error;
            if (!modelDialog_->Apply(*models_, error)) {
                SetStatus(error);
                return;
            }
            CloseDialog();
            RefreshImageState();
        } else if (cmd == "dialog.ok" && top == "dlg-mergewith") {
            doc::Document* d = ActiveDocument();
            int other = -1, op = 0;
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("mw-layer")); list && !list->GetValue().empty())
                other = std::atoi(list->GetValue().c_str());
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("mw-op")))
                op = std::clamp(std::atoi(list->GetValue().c_str()), 0, 4);
            CloseDialog();
            if (!d || other < 0 || other >= d->LayerCount() || other == d->CurrentIndex())
                return;
            static const char* const names[] = {"Merge With (Union)", "Merge With (Difference)", "Merge With (Intersection)", "Merge With (Exclusion)",
                "Merge With (Division)"};
            d->PushStructureUndo(names[op]);
            if (d->MergeWith(other, doc::Document::MergeOp(op)))
                d->modified = true;
            RefreshImageState();
        } else if (cmd == "dialog.ok" && top == "dlg-name") {
            auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("name-value"));
            std::string name = input ? input->GetValue() : std::string();
            const size_t a = name.find_first_not_of(" \t"), z = name.find_last_not_of(" \t");
            name = a == std::string::npos ? std::string() : name.substr(a, z - a + 1);
            auto action = std::move(nameAction_);
            nameAction_ = {};
            CloseDialog();
            if (action)
                action(name);
        } else if (cmd == "dialog.ok" && top == "dlg-prefs") {
            AcceptTransparencyPrefs();
            CloseDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-grid") {
            AcceptGridDialog();
            CloseDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-guide") {
            AcceptGuideDialog();
            CloseDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-vector") {
            doc::Document* d = ActiveDocument();
            const bool changed = d && vector_->Apply(*d);
            CloseDialog();
            if (changed)
                RefreshImageState();
        } else if (cmd == "dialog.ok" && top == "dlg-pattern") {
            styles_->AcceptDialog();
            CloseDialog();
            SaveSettings();
        } else if (cmd == "dialog.ok" && top == "dlg-number") {
            const int value = ToolOptions::NumEditValue(doc_->GetElementById("num-value"));
            auto action = std::move(numberAction_);
            numberAction_ = {};
            CloseDialog();
            if (action)
                action(value);
        } else if (cmd == "dialog.ok" && top == "dlg-layer") {
            ApplyLayerDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-depth2") {
            ApplyDepth2Dialog();
        } else if (cmd == "dialog.ok" && top == "dlg-depthn") {
            ApplyDepthDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-depthk") {
            ApplyHighColorDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-depthx") {
            ApplyXColorsDialog();
        } else if (cmd == "dialog.ok" && top == "dlg-gradedit") {
            const std::string chosen = gradientEditor_->Accept();
            CloseDialog();
            styles_->ChooseEditedGradient(chosen);
        } else if (cmd == "dialog.ok" && top == "dlg-maskimg") {
            ApplyMaskFromImage();
        } else if (cmd == "dialog.ok" && top == "dlg-loadpal") {
            ApplyLoadedPalette();
        } else if (cmd == "dialog.ok" && top == "dlg-file") {
            std::string path;
            switch (files_->Accept(path)) {
            case FileDialog::Result::Done:
                CloseDialog();
                files_->Finish(path);
                break;
            case FileDialog::Result::AskOverwrite:
                MessageBox("Save As", std::format("{} already exists.<br/>Do you want to replace it?", Escape(path)), "warning", {"Yes", "No"},
                    [this, path](int button) {
                        if (button != 0)
                            return;
                        CloseDialog(); // the file dialog
                        files_->Finish(path);
                    });
                break;
            case FileDialog::Result::Stay: break;
            }
        } else {
            if (AdjustDialogs::Handles(top))
                adjust_->Cancel();
            if (top == "dlg-model3d")
                modelDialog_->Cancel();
            if (top == "dlg-vector")
                vector_->Cancel();
            if (top == "dlg-text")
                CancelTextDialog();
            CloseDialog();
        }
        return;
    }

    WindowManager::Image* active = windows_->Active();
    if (cmd.starts_with("oarr.")) {
        // Objects > Arrange, for the chosen vector object (among its siblings) or skin object.
        doc::Document* d = ActiveDocument();
        if (d && d->Current().kind == doc::LayerKind::Vector && !d->Current().selectedObject.empty()) {
            doc::Layer& layer = d->Current();
            const int steps = cmd == "oarr.top" ? 1 << 20 : cmd == "oarr.up" ? 1 : cmd == "oarr.down" ? -1 : -(1 << 20);
            std::string markup = layer.markup, path = layer.selectedObject;
            if (!MoveSvgObject(markup, path, steps))
                return;
            d->PushStructureUndo("Change Object Order");
            d->Current().markup = std::move(markup);
            d->Current().selectedObject = path; // still chosen, at its new place
            d->modified = true;
            RefreshImageState();
            return;
        }
        if (!d || d->Current().kind != doc::LayerKind::Skin)
            return;
        doc::Layer& layer = d->Current();
        const int sel = layer.selectedSkin, n = int(layer.skins.size());
        if (sel < 0 || sel >= n)
            return;
        const int to = cmd == "oarr.top" ? n - 1 : cmd == "oarr.up" ? sel + 1 : cmd == "oarr.down" ? sel - 1 : 0;
        if (to < 0 || to >= n || to == sel)
            return;
        d->PushStructureUndo("Change Object Order");
        doc::MoveSkinObject(d->Current(), sel, to);
        doc::RenderSkinLayer(*d, d->CurrentIndex());
        RefreshImageState();
        return;
    }
    if (cmd == "edit.clear") {
        // Delete (Edit > Clear) on a vector layer: the chosen object, or with none chosen every object in the layer.
        if (doc::Document* d = ActiveDocument(); d && d->Current().kind == doc::LayerKind::Vector) {
            if (!d->Current().selectedObject.empty()) {
                Execute("objctx.clear");
                return;
            }
            std::string markup = d->Current().markup;
            const std::vector<SvgObject> objects = SvgObjects(markup);
            for (auto it = objects.rbegin(); it != objects.rend(); ++it)
                if (it->depth == 0)
                    markup = SvgWithoutObject(markup, it->path);
            if (markup == d->Current().markup)
                return;
            d->PushStructureUndo("Clear");
            d->Current().markup = markup;
            d->modified = true;
            RefreshImageState();
            return;
        }
    }
    if (cmd == "objctx.clear") {
        // The Layer palette's object menu, Clear: the chosen object deleted from its layer.
        doc::Document* d = ActiveDocument();
        if (!d || d->Current().kind != doc::LayerKind::Vector || d->Current().selectedObject.empty())
            return;
        const std::string path = d->Current().selectedObject;
        const std::string without = SvgWithoutObject(d->Current().markup, path);
        if (without == d->Current().markup)
            return;
        d->PushStructureUndo("Clear");
        d->Current().markup = without;
        d->Current().selectedObject.clear();
        d->modified = true;
        RefreshImageState();
        return;
    }
    if (cmd == "objctx.properties") {
        // The chosen object in Vector Properties.
        if (doc::Document* d = ActiveDocument(); d && d->Current().kind == doc::LayerKind::Vector && !d->Current().selectedObject.empty())
            ShowVectorDialog(d->CurrentIndex(), d->Current().selectedObject);
        return;
    }
    if (cmd == "objctx.rename") {
        // The chosen object's name typed over in its row.
        layers_->StartRename();
        return;
    }
    if (cmd.starts_with("objctx.")) {
        // The Layer palette's object menu: laid out as PSP's, its other items not done yet.
        SetStatus("This object menu item is not done yet.");
        return;
    }
    if (cmd == "fd.favclear") {
        MessageBox("Favorites", "Remove all favorite places?", "question", {"Yes", "No"}, [this](int button) {
            if (button == 0) {
                files_->ClearFavorites();
                SetStatus("All favorite places removed.");
            }
        });
        return;
    }
    if (cmd == "fd.favgo" || cmd == "fd.favadd" || cmd == "fd.favremove") {
        // The file dialog's favourite folders (from the bookmark button's menu).
        const std::string dir = source ? Attr(source, "folder") : std::string();
        if (cmd == "fd.favgo" && !dir.empty()) {
            files_->GoTo(dir);
        } else if (cmd == "fd.favadd") {
            files_->AddFavorite(dir);
            SetStatus("Added to Favorites: " + dir);
        } else if (cmd == "fd.favremove") {
            files_->RemoveFavorite(dir);
            SetStatus("Removed from Favorites: " + dir);
        }
        return;
    }
    if (cmd == "export.gifanim") {
        doc::Document* d = ActiveDocument();
        if (!d) {
            SetStatus("Open or make an image first.");
            return;
        }
        gifDialog_->Open(d);
        ShowDialog("dlg-gifanim");
        return;
    }
    if (cmd == "ga.reset") {
        gifDialog_->Command(cmd);
        return;
    }
    if (cmd == "fx.3d.model") {
        doc::Document* d = ActiveDocument();
        if (!d) {
            SetStatus("Open or make an image first.");
            return;
        }
        if (RefuseHtmlLayer())
            return;
        modelDialog_->Open(d);
        ShowDialog("dlg-model3d");
        return;
    }
    if (cmd == "m3.proof" || cmd == "m3.autoproof" || cmd == "m3.reset") {
        modelDialog_->Command(cmd);
        return;
    }
    if (cmd == "m3.browse") {
        const std::string dir = Db().Get("model3d.dir", platform::UserResourceDir("objs"));
        files_->Prepare(FileDialog::Mode::Open, "Load 3D Object", dir, "",
            [this](const std::string& path) {
                Db().Set("model3d.dir", std::filesystem::path(path).parent_path().string());
                modelDialog_->Choose(path);
            },
            {{"Wavefront OBJ (*.obj)", {"obj"}}, {"All Files (*.*)", {}}});
        ShowDialog("dlg-file");
        return;
    }
    if (cmd.starts_with("skin.")) {
        // The Skin Object tool's buttons.
        if (cmd == "skin.paste") {
            if (clipboard_.Empty()) {
                SetStatus("The clipboard has no picture: copy one first.");
                return;
            }
            auto image = std::make_shared<doc::SkinImage>();
            image->width = clipboard_.width, image->height = clipboard_.height, image->px = clipboard_.px;
            canvas_->SkinSetSource(std::move(image));
        } else if (cmd == "skin.fromsel") {
            doc::Document* d = ActiveDocument();
            if (!d || !d->HasSelection()) {
                SetStatus("Select the part of the picture to use first.");
                return;
            }
            const doc::ClipImage clip = doc::CopySelection(*d, true);
            auto image = std::make_shared<doc::SkinImage>();
            image->width = clip.width, image->height = clip.height, image->px = clip.px;
            canvas_->SkinSetSource(std::move(image));
        } else if (cmd == "skin.apply" || cmd == "skin.add") {
            canvas_->SkinApply(cmd == "skin.add");
        } else if (cmd == "skin.delete") {
            canvas_->SkinDelete();
        } else if (cmd == "skin.save" || cmd == "skin.load") {
            // .skin files live in the user's skins folder (beside pictur.conf) by default.
            const std::string dir = Db().Get("skin.dir", platform::UserResourceDir("skins"));
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            const bool save = cmd == "skin.save";
            files_->Prepare(save ? FileDialog::Mode::Save : FileDialog::Mode::Open, save ? "Save Skin" : "Load Skin", dir, save ? "skin.skin" : "",
                [this, save](const std::string& path) {
                    Db().Set("skin.dir", std::filesystem::path(path).parent_path().string());
                    std::string error;
                    if (!(save ? canvas_->SkinSave(path, error) : canvas_->SkinLoad(path, error)))
                        MessageBox(save ? "Save Skin" : "Load Skin", Escape(error), "warning", {"OK"}, {});
                    else
                        SetStatus(save ? "Saved the skin." : "Loaded the skin: Apply puts it on the image.");
                },
                {{"Pictur Skin (*.skin)", {"skin"}}, {"Pictures (*.png)", {"png"}}, {"All Files (*.*)", {}}});
            ShowDialog("dlg-file");
        }
        return;
    }
    if (cmd == "new.swap") {
        // Portrait and landscape.
        Rml::Element* w = doc_->GetElementById("new-width");
        Rml::Element* h = doc_->GetElementById("new-height");
        if (w && h) {
            const double a = ToolOptions::NumEditNumber(w), b = ToolOptions::NumEditNumber(h);
            ToolOptions::SetNumEditNumber(w, b);
            ToolOptions::SetNumEditNumber(h, a);
            UpdateNewImageMemory();
        }
        return;
    }
    if (cmd == "file.new") {
        ShowDialog("dlg-new");
    } else if (cmd == "file.open") {
        ShowOpenDialog();
    } else if (cmd == "file.importsvg") {
        std::string dir = Db().Get("svg.importdir", "");
        if (dir.empty())
            dir = lastDir_.empty() ? platform::HomeDir().string() : lastDir_;
        files_->Prepare(FileDialog::Mode::Open, "Import SVG", dir, "",
            [this](const std::string& path) {
                Db().Set("svg.importdir", std::filesystem::path(path).parent_path().string());
                ImportSvg(path);
            },
            {{"SVG drawings (*.svg)", {"svg"}}});
        ShowDialog("dlg-file");
    } else if (cmd == "file.recent") {
        const int index = source ? source->GetAttribute<int>("index", -1) : -1;
        if (index >= 0 && index < int(recent_.size()))
            OpenFile(recent_[size_t(index)]);
    } else if (cmd == "file.save") {
        Save(active);
    } else if (cmd == "file.saveas") {
        SaveAs(active, false);
    } else if (cmd == "file.savecopy") {
        SaveAs(active, true);
    } else if (cmd == "file.close" || cmd == "win.close") {
        CloseImage(active);
    } else if (cmd == "file.exit") {
        RequestQuit();
    } else if (cmd == "help.about") {
        LoadSplashConf();
        ShowDialog("dlg-splash");
    } else if (cmd == "splash.sysinfo") {
        MessageBox("System Info", systemInfo_.empty() ? std::string("No information.") : systemInfo_, "info", {"OK"}, {});
    } else if (cmd == "edit.undo") {
        canvas_->Undo();
    } else if (cmd == "edit.redo") {
        canvas_->Redo();
    } else if (cmd == "edit.clear") {
        EditImage("Clear", [this](doc::Document& d) { return doc::ClearArea(d, doc::Rgba::FromRgb(bg_)); });
    } else if (cmd == "image.flip") {
        EditImage("Flip", [](doc::Document& d) { return doc::FlipArea(d, true); });
    } else if (cmd == "image.mirror") {
        EditImage("Mirror", [](doc::Document& d) { return doc::FlipArea(d, false); });
    } else if (cmd == "image.center") {
        // The layer's non-transparent pixels (or the floating selection) moved so they sit in the middle of the image.
        WindowManager::Image* image = windows_->Active();
        if (!image || canvas_->Busy())
            return;
        canvas_->ApplyDeform(); // a deformation in progress is kept first
        doc::Document& d = *image->doc;
        const int index = d.CurrentIndex();
        doc::Layer& layer = d.Current();
        if (layer.HasFloatContent()) {
            doc::IRect c = doc::ContentBounds(layer.floatPx, layer.floatW, layer.floatH);
            if (c.Empty())
                c = {0, 0, layer.floatW, layer.floatH};
            const int x = (d.Width() - c.W()) / 2 - c.x0, y = (d.Height() - c.H()) / 2 - c.y0;
            if (x == layer.floatX && y == layer.floatY)
                return;
            d.PushCanvasUndo("Center");
            d.PlaceFloating(index, x, y);
        } else {
            const doc::IRect c = doc::ContentBounds(layer.px, d.Width(), d.Height());
            if (c.Empty()) {
                SetStatus("The layer is empty: nothing to center.");
                return;
            }
            const int dx = (d.Width() - c.W()) / 2 - c.x0, dy = (d.Height() - c.H()) / 2 - c.y0;
            if (dx == 0 && dy == 0) {
                SetStatus(c == d.Bounds() ? "The layer has no transparent areas: nothing to center." : "Already centered.");
                return;
            }
            d.BeginEdit();
            const std::vector<doc::Rgba> from = layer.px;
            d.ShiftLayer(index, from, dx, dy);
            d.EndEdit("Center", d.Bounds());
        }
        RefreshImageState();
    } else if (cmd == "file.capture") {
        // Taken after the next frame is drawn, without the tooltip.
        if (Rml::Element* tip = doc_->GetElementById("tooltip"))
            tip->SetClass("shown", false);
        tipShown_ = false;
        captureRequested_ = true;
        SetStatus("Capturing...");
    } else if (cmd == "view.fullscreen") {
        SetFullScreen(!fullScreen_);
    } else if (cmd == "view.fullpreview") {
        StartPreview();
    } else if (cmd == "depth.inc16" || cmd == "depth.inc256") {
        doc::Document* d = ActiveDocument();
        const int colors = cmd == "depth.inc16" ? 16 : 256, from = cmd == "depth.inc16" ? 2 : 16;
        if (!d || d->colorMode != doc::ColorMode::Palette || int(d->palette.size()) > from)
            return;
        d->PushCanvasUndo("Increase Color Depth");
        doc::IncreasePalette(*d, colors);
        RefreshImageState();
    } else if (cmd == "col.grey" || cmd == "depth.inc24") {
        doc::Document* d = ActiveDocument();
        // Grey Scale: not on a greyscale image; 16 million colours: only from a Greyscale or Palette image.
        if (!d || (cmd == "col.grey" && d->colorMode == doc::ColorMode::Greyscale) || (cmd == "depth.inc24" && !d->Paletted()))
            return;
        d->PushCanvasUndo(cmd == "col.grey" ? "Grey Scale" : "Increase Color Depth");
        if (cmd == "col.grey")
            doc::ConvertToGreyscale(*d);
        else
            doc::ConvertToRgb(*d);
        RefreshImageState();
    } else if (cmd == "split.rgb" || cmd == "split.hsl" || cmd == "split.cmyk") {
        // One new greyscale image per channel, named after the image: "photo-red", "photo-green"...
        WindowManager::Image* source = windows_->Active();
        if (!source)
            return;
        const doc::ChannelSpace space = cmd == "split.rgb" ? doc::ChannelSpace::Rgb : cmd == "split.hsl" ? doc::ChannelSpace::Hsl : doc::ChannelSpace::Cmyk;
        const std::string base = std::filesystem::path(source->name).stem().string();
        for (doc::SplitChannel& channel : doc::SplitChannels(*source->doc, space)) {
            std::string suffix = channel.name;
            std::transform(suffix.begin(), suffix.end(), suffix.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (WindowManager::Image* image = windows_->CreateImage(std::move(channel.image))) {
                image->name = base + "-" + suffix;
                windows_->UpdateTitle(image);
            }
        }
        RefreshImageState();
    } else if (cmd == "depth.2") {
        if (ActiveDocument())
            ShowDepth2Dialog();
    } else if (cmd.starts_with("ui.scale.")) {
        // Applied from the next frame (main.cpp lays the interface out at the window's size over the scale).
        const int percent = std::clamp(std::atoi(cmd.c_str() + 9), 50, 300);
        // Open images keep their zoom as shown.
        const float before = UiScale();
        UiScale() = percent / 100.f;
        for (const auto& image : windows_->Images())
            windows_->SetZoom(image.get(), image->zoom * before / UiScale());
        Db().Set("ui.scale", std::to_string(percent));
        ShowUiScale();
    } else if (cmd == "mask.toggle" || cmd.starts_with("nmask.") || cmd == "mask.delete" || cmd == "mask.invert" || cmd == "mask.edit" ||
               cmd == "mask.merge") {
        MaskCommand(cmd);
    } else if (cmd == "grad.edit") {
        gradientEditor_->Prepare(styles_->EditedGradient());
        ShowDialog("dlg-gradedit");
    } else if (cmd == "col.loadpal") {
        if (ActiveDocument())
            ShowLoadPalette();
    } else if (cmd == "col.savepal") {
        if (const doc::Document* d = ActiveDocument(); d && d->Paletted())
            ShowSavePalette();
    } else if (cmd == "depth.x") {
        if (ActiveDocument())
            ShowXColorsDialog();
    } else if (cmd == "depth.32k" || cmd == "depth.64k") {
        if (ActiveDocument())
            ShowHighColorDialog(cmd == "depth.64k");
    } else if (cmd == "depth.16" || cmd == "depth.256") {
        if (ActiveDocument())
            ShowDepthDialog(cmd == "depth.16" ? 16 : 256);
    } else if (cmd == "col.count") {
        // As in PSP: the current layer's distinct RGB colours (fully clear pixels are not counted).
        doc::Document* d = ActiveDocument();
        if (!d)
            return;
        std::vector<bool> seen(size_t(1) << 24);
        size_t count = 0;
        for (const doc::Rgba& p : d->Current().px)
            if (p.a > 0) {
                const size_t i = p.Rgb() & 0xFFFFFF;
                if (!seen[i]) {
                    seen[i] = true;
                    ++count;
                }
            }
        MessageBox("Pictur", std::format("The number of unique colors in this layer is {}.", count), "info", {"OK"}, {});
    } else if (cmd == "col.negative") {
        doc::Document* d = ActiveDocument();
        if (!d)
            return;
        if (d->colorMode == doc::ColorMode::Palette) {
            // A palette image inverts its palette: every pixel keeps its entry.
            std::vector<doc::Rgba> inverted = d->palette;
            doc::ApplyOp(inverted, doc::NegativeOp());
            d->PushCanvasUndo("Negative Image");
            doc::ReplacePalette(*d, inverted);
            RefreshImageState();
        } else {
            EditImage("Negative Image", [](doc::Document& doc) {
                const std::vector<doc::Rgba> before = doc.Current().px;
                return doc::AdjustLayer(doc, before, doc::NegativeOp());
            });
        }
    } else if (cmd == "hist.equalize" || cmd == "hist.stretch") {
        doc::Document* d = ActiveDocument();
        if (!d || d->colorMode == doc::ColorMode::Palette || RefuseHtmlLayer())
            return;
        const bool equalize = cmd == "hist.equalize";
        EditImage(equalize ? "Equalize" : "Stretch", [equalize](doc::Document& doc) {
            const std::vector<doc::Rgba> before = doc.Current().px;
            return doc::AdjustLayer(doc, before, equalize ? doc::EqualizeOp(doc) : doc::StretchOp(doc));
        });
    } else if (cmd == "col.editpal") {
        if (doc::Document* d = ActiveDocument(); d && d->Paletted()) {
            palettes_->PrepareEdit(*d);
            ShowDialog("dlg-paledit");
        }
    } else if (cmd == "pal.revert") {
        palettes_->Revert();
    } else if (((cmd.starts_with("adj.") && !AdjustDialogs::DialogFor(cmd).empty()) || cmd == "col.colorize" || cmd == "col.posterize" || cmd == "fx.user" || cmd == "fx.qr" ||
                   cmd == "col.solarize" || cmd.starts_with("fx.art.") || cmd.starts_with("fx.illum.") || cmd.starts_with("fx.refl.") || cmd.starts_with("fx.tex.") || cmd.starts_with("fx.edge.") || (cmd.starts_with("fx.photo.") && !AdjustDialogs::DialogFor(cmd).empty()) || cmd == "fx.blur.gaussian" || cmd == "fx.blur.motion" || cmd == "fx.blur.average" || cmd == "fx.blur.blur" || cmd == "fx.blur.more" || cmd == "fx.blur.soften" || cmd == "fx.blur.softenmore" || cmd == "fx.sharpen.sharpen" || cmd == "fx.sharpen.more" || cmd == "fx.sharpen.unsharp" || cmd == "fx.sharpen.smart" || cmd == "fx.sharpen.deblur" || cmd == "fx.noise.add" || cmd == "fx.noise.edgesmooth" || cmd == "fx.geo.cylh" || cmd == "fx.geo.cylv" || cmd == "fx.geo.persph" || cmd == "fx.geo.perspv" || cmd == "fx.geo.pinch" || cmd == "fx.geo.punch" || cmd == "fx.geo.curlyqs" || cmd == "fx.geo.pixelate" || cmd == "fx.geo.pagecurl" || cmd == "fx.geo.ripple" || cmd == "fx.geo.skew" || cmd == "fx.geo.halo" || cmd == "fx.geo.twirl" || cmd == "fx.geo.warp" || cmd == "fx.geo.wave" || cmd == "fx.geo.wind" || cmd == "fx.noise.median" || cmd == "fx.noise.saltpepper" || cmd == "fx.noise.texturesmooth" || cmd == "fx.noise.colornoise" || cmd == "fx.noise.filmgrain" || cmd == "fx.noise.despeckle" || cmd == "fx.geo.circle" || cmd == "fx.geo.pentagon" || cmd == "fx.3d.shadow" || cmd == "fx.3d.buttonize" || cmd == "fx.3d.chisel" || cmd == "fx.3d.cutout" || cmd == "fx.3d.inner" || cmd == "fx.3d.outer" || cmd == "fx.3d.extrude" || cmd == "fx.3d.bevadv" || cmd == "fx.3d.glass" || cmd == "fx.3d.pshadow" || cmd == "fx.tex.pattern" || cmd == "col.dither" || cmd == "col.negative" || cmd == "image.flip" || cmd == "image.mirror" || cmd == "image.center" ||
                   cmd == "edit.clear") &&
               RefuseHtmlLayer()) {
        return;
    } else if (cmd == "fx.geo.circle" || cmd == "fx.geo.pentagon") {
        // Effects > Geometric > Circle and Pentagon, at once (as in PSP), inside the selection.
        const bool circle = cmd == "fx.geo.circle";
        EditImage(circle ? "Circle" : "Pentagon", [circle, backdrop = doc::Rgba::FromRgb(ImageColor(bg_))](doc::Document& d) {
            const std::vector<doc::Rgba> before = d.Current().px;
            return doc::FilterLayer(d, before, [circle](std::vector<doc::Rgba>& px, int w, int h) { circle ? doc::Circle(px, w, h) : doc::Pentagon(px, w, h); }, backdrop);
        });
    } else if (cmd == "fx.tex.emboss") {
        // Effects > Texture > Emboss, at once (as in PSP), inside the selection.
        EditImage("Emboss", [backdrop = doc::Rgba::FromRgb(ImageColor(bg_))](doc::Document& d) {
            const std::vector<doc::Rgba> before = d.Current().px;
            return doc::FilterLayer(d, before, [](std::vector<doc::Rgba>& px, int w, int h) { doc::Emboss(px, w, h); }, backdrop);
        });
    } else if (cmd == "fx.art.hotwax") {
        // Effects > Artistic > Hot Wax Coating, at once (as in PSP) in the foreground colour, inside the selection.
        EditImage("Hot Wax Coating", [wax = doc::Rgba::FromRgb(ImageColor(fg_)), backdrop = doc::Rgba::FromRgb(ImageColor(bg_))](doc::Document& d) {
            const std::vector<doc::Rgba> before = d.Current().px;
            return doc::FilterLayer(d, before, [wax](std::vector<doc::Rgba>& px, int w, int h) { doc::HotWaxCoating(px, w, h, wax); }, backdrop);
        });
    } else if (cmd.starts_with("fx.edge.")) {
        // Effects > Edge, at once (as in PSP), inside the selection.
        static const std::map<std::string, std::pair<const char*, doc::EdgeEffect>> edges{{"fx.edge.dilate", {"Dilate", doc::EdgeEffect::Dilate}},
            {"fx.edge.erode", {"Erode", doc::EdgeEffect::Erode}}, {"fx.edge.enhance", {"Enhance", doc::EdgeEffect::Enhance}},
            {"fx.edge.enhancemore", {"Enhance More", doc::EdgeEffect::EnhanceMore}}, {"fx.edge.findall", {"Find All", doc::EdgeEffect::FindAll}},
            {"fx.edge.findh", {"Find Horizontal", doc::EdgeEffect::FindHorizontal}}, {"fx.edge.findv", {"Find Vertical", doc::EdgeEffect::FindVertical}},
            {"fx.edge.trace", {"Trace Contour", doc::EdgeEffect::TraceContour}}};
        if (const auto it = edges.find(cmd); it != edges.end()) {
            const auto [name, effect] = it->second;
            EditImage(name, [effect, backdrop = doc::Rgba::FromRgb(ImageColor(bg_))](doc::Document& d) {
                const std::vector<doc::Rgba> before = d.Current().px;
                return doc::FilterLayer(d, before, [effect](std::vector<doc::Rgba>& px, int w, int h) { doc::ApplyEdgeEffect(px, w, h, effect); }, backdrop);
            });
        }
    } else if (cmd == "fx.noise.despeckle") {
        // Effects > Noise > Despeckle, at once (as in PSP), inside the selection.
        EditImage("Despeckle", [backdrop = doc::Rgba::FromRgb(ImageColor(bg_))](doc::Document& d) {
            const std::vector<doc::Rgba> before = d.Current().px;
            return doc::FilterLayer(d, before, [](std::vector<doc::Rgba>& px, int w, int h) { doc::Despeckle(px, w, h); }, backdrop);
        });
    } else if (cmd == "fx.sharpen.sharpen" || cmd == "fx.sharpen.more") {
        // Effects > Sharpen: Sharpen and Sharpen More, at once (as in PSP), inside the selection.
        const auto kind = cmd == "fx.sharpen.sharpen" ? doc::SmallSharpen::Sharpen : doc::SmallSharpen::SharpenMore;
        EditImage(cmd == "fx.sharpen.sharpen" ? "Sharpen" : "Sharpen More", [kind, backdrop = doc::Rgba::FromRgb(ImageColor(bg_))](doc::Document& d) {
            const std::vector<doc::Rgba> before = d.Current().px;
            return doc::FilterLayer(d, before, [kind](std::vector<doc::Rgba>& px, int w, int h) { doc::ApplySmallSharpen(px, w, h, kind); }, backdrop);
        });
    } else if (cmd == "fx.blur.blur" || cmd == "fx.blur.more" || cmd == "fx.blur.soften" || cmd == "fx.blur.softenmore") {
        // Effects > Blur: the fixed small blurs, at once (no dialog, as in PSP), inside the selection.
        static const std::map<std::string, std::pair<const char*, doc::SmallBlur>> blurs{{"fx.blur.blur", {"Blur", doc::SmallBlur::Blur}},
            {"fx.blur.more", {"Blur More", doc::SmallBlur::BlurMore}}, {"fx.blur.soften", {"Soften", doc::SmallBlur::Soften}},
            {"fx.blur.softenmore", {"Soften More", doc::SmallBlur::SoftenMore}}};
        const auto& [name, kind] = blurs.at(cmd);
        EditImage(name, [kind, backdrop = doc::Rgba::FromRgb(ImageColor(bg_))](doc::Document& d) {
            const std::vector<doc::Rgba> before = d.Current().px;
            return doc::FilterLayer(d, before, [kind](std::vector<doc::Rgba>& px, int w, int h) { doc::ApplySmallBlur(px, w, h, kind); }, backdrop);
        });
    } else if ((cmd.starts_with("adj.") && cmd != "adj.ussave" && !cmd.starts_with("adj.bevel.")) || cmd.starts_with("fx.art.") || cmd.starts_with("fx.illum.") || cmd.starts_with("fx.refl.") || (cmd.starts_with("fx.tex.") && cmd != "fx.tex.emboss") || (cmd.starts_with("fx.photo.") && !AdjustDialogs::DialogFor(cmd).empty()) || cmd == "col.colorize" || cmd == "col.posterize" || cmd == "fx.user" || cmd == "fx.qr" || cmd == "col.solarize" ||
               cmd == "fx.blur.gaussian" || cmd == "fx.blur.motion" || cmd == "fx.blur.average" || cmd == "fx.sharpen.unsharp" || cmd == "fx.sharpen.smart" || cmd == "fx.sharpen.deblur" || cmd == "fx.noise.add" || cmd == "fx.noise.edgesmooth" || cmd == "fx.geo.cylh" || cmd == "fx.geo.cylv" || cmd == "fx.geo.persph" || cmd == "fx.geo.perspv" || cmd == "fx.geo.pinch" || cmd == "fx.geo.punch" || cmd == "fx.geo.curlyqs" || cmd == "fx.geo.pixelate" || cmd == "fx.geo.pagecurl" || cmd == "fx.geo.ripple" || cmd == "fx.geo.skew" || cmd == "fx.geo.halo" || cmd == "fx.geo.twirl" || cmd == "fx.geo.warp" || cmd == "fx.geo.wave" || cmd == "fx.geo.wind" || cmd == "fx.noise.median" || cmd == "fx.noise.saltpepper" || cmd == "fx.noise.texturesmooth" || cmd == "fx.noise.colornoise" || cmd == "fx.noise.filmgrain" ||
               cmd == "fx.3d.shadow" || cmd == "fx.3d.buttonize" || cmd == "fx.3d.chisel" || cmd == "fx.3d.cutout" || cmd == "fx.3d.inner" || cmd == "fx.3d.outer" || cmd == "fx.3d.extrude" || cmd == "fx.3d.bevadv" || cmd == "fx.3d.glass" || cmd == "fx.3d.pshadow" || cmd == "fx.tex.pattern" || cmd == "col.dither") {
        doc::Document* d = ActiveDocument();
        const std::string dialog = AdjustDialogs::DialogFor(cmd);
        if (dialog.empty()) {
            // The dialog's own buttons: proof, auto proof, reset.
            if (AdjustDialogs::Handles(TopDialog()))
                adjust_->Command(TopDialog(), cmd);
            return;
        }
        if (!d)
            return;
        adjust_->SetBackgroundColor(bg_);
        adjust_->SetBevelOuter(cmd == "fx.3d.outer");
        adjust_->SetPaintColors(ImageColor(fg_), ImageColor(bg_));
        adjust_->Prepare(dialog, *d);
        ShowDialog(dialog);
    } else if (cmd == "image.info") {
        if (doc::Document* d = ActiveDocument()) {
            imageDialogs_->PrepareInfo(*d);
            ShowDialog("dlg-info");
        }
    } else if (cmd == "image.rotate" || cmd == "image.canvas" || cmd == "image.resize") {
        doc::Document* d = ActiveDocument();
        if (!d)
            return;
        if (cmd == "image.canvas")
            imageDialogs_->PrepareCanvas(*d);
        else if (cmd == "image.resize")
            imageDialogs_->PrepareResize(*d);
        ShowDialog(cmd == "image.rotate" ? "dlg-rotate" : cmd == "image.canvas" ? "dlg-canvas" : "dlg-resize");
    } else if (cmd.starts_with("layer.") || cmd.starts_with("arrange.") || cmd.starts_with("lview.") || cmd.starts_with("merge.")) {
        LayerCommand(cmd, source);
    } else if (cmd == "matte.black" || cmd == "matte.white" || cmd == "smatte.black" || cmd == "smatte.white") {
        // Layers > Matting (the whole layer) and Selections > Matting (inside the selection).
        const bool selection = cmd.starts_with("smatte.");
        EditImage(cmd.ends_with("black") ? "Remove Black Matte" : "Remove White Matte",
            [&](doc::Document& d) { return doc::RemoveMatte(d, cmd.ends_with("white"), selection); });
    } else if (cmd == "smatte.defringe") {
        doc::Document* d = ActiveDocument();
        if (!d || !d->HasSelection())
            return;
        AskNumber("Defringe", "Width:", defringeWidth_, 1, 100, [this, d](int width) {
            if (ActiveDocument() != d || !d->HasSelection())
                return;
            defringeWidth_ = width;
            EditImage("Defringe", [width](doc::Document& doc) { return doc::Defringe(doc, width); });
        });
    } else if (cmd.starts_with("sel.") || cmd.starts_with("smod.") || cmd.starts_with("paste.") || cmd == "edit.cut" || cmd == "edit.copy" ||
               cmd == "edit.copymerged" || cmd == "empty.clipboard" || cmd == "image.crop" || cmd == "tool.crop") {
        SelectionCommand(cmd);
    } else if (cmd == "view.zoomin1" || cmd == "view.zoomin5") {
        canvas_->ZoomBy(cmd == "view.zoomin1" ? 1 : 5);
    } else if (cmd == "view.zoomout1" || cmd == "view.zoomout5") {
        canvas_->ZoomBy(cmd == "view.zoomout1" ? -1 : -5);
    } else if (cmd == "view.normal") {
        canvas_->SetZoom(1.f);
    } else if (cmd == "toggle.tooloptions") {
        TogglePalette("pal-tooloptions");
    } else if (cmd == "toggle.layers") {
        TogglePalette("pal-layers");
    } else if (cmd == "toggle.overview") {
        TogglePalette("pal-overview");
    } else if (cmd == "toggle.histogram") {
        TogglePalette("pal-histogram");
    } else if (cmd == "toggle.swatches") {
        TogglePalette("pal-swatches");
    } else if (cmd == "toggle.htmledit") {
        TogglePalette("pal-html");
    } else if (cmd == "toggle.colorpanel" || cmd == "toggle.toolstrip") {
        const char* id = cmd == "toggle.colorpanel" ? "colorpanel" : "toolstrip";
        Rml::Element* el = doc_->GetElementById(id);
        const bool visible = el->GetComputedValues().display() == Rml::Style::Display::None;
        el->SetProperty("display", visible ? "block" : "none");
        if (Rml::Element* b = doc_->GetElementById(cmd == "toggle.colorpanel" ? "tb-colorpanel" : "tb-toolstrip"))
            b->SetClass("checked", visible);
    } else if (cmd == "view.grid" || cmd == "view.guides" || cmd == "view.snapgrid" || cmd == "view.snapguides") {
        CanvasController::GridGuides& g = canvas_->Grid();
        bool& flag = cmd == "view.grid" ? g.showGrid : cmd == "view.guides" ? g.showGuides : cmd == "view.snapgrid" ? g.snapGrid : g.snapGuides;
        flag = !flag;
        SyncGridMenu();
    } else if (cmd == "prefs.transparency") {
        ShowTransparencyPrefs();
    } else if (cmd == "adj.ussave") {
        // User Defined: the code kept in the user's filters folder.
        AskName("Save Shader As", "Save this shader as:", adjust_->UserShaderName(), [this](const std::string& name) {
            std::string error;
            if (!adjust_->SaveUserShader(name, error))
                MessageBox("Save Shader As", Escape(error), "error", {"OK"}, {});
        });
    } else if (cmd == "adj.bevel.saveas") {
        AskName("Save Preset As", "Save these settings as:", adjust_->BevelPresetName(), [this](const std::string& name) {
            std::string error;
            if (!adjust_->SaveBevelPreset(name, error))
                MessageBox("Save Preset As", Escape(error), "error", {"OK"}, {});
        });
    } else if (cmd == "adj.bevel.delete") {
        if (adjust_->CanDeleteBevelPreset())
            MessageBox("Delete Preset", std::format("Delete the preset \"{}\"?", Escape(adjust_->BevelPresetName())), "question", {"Yes", "No"},
                [this](int button) {
                    if (button == 0)
                        adjust_->DeleteBevelPreset();
                });
    } else if (cmd == "prefs.colorscheme") {
        colorScheme_->Prepare();
        ShowDialog("dlg-colorscheme");
    } else if (cmd == "ap.apply") {
        ApplyColorScheme();
    } else if (cmd == "ap.saveas") {
        AskName("Save Scheme As", "Save this color scheme as:", colorScheme_->Edited().name, [this](const std::string& name) {
            std::string error;
            if (!colorScheme_->SaveAs(name, error))
                MessageBox("Save Scheme As", Escape(error), "error", {"OK"}, {});
        });
    } else if (cmd == "ap.delete") {
        if (colorScheme_->CanDelete())
            MessageBox("Delete Scheme", std::format("Delete the scheme \"{}\"?", Escape(colorScheme_->Edited().name)), "question", {"Yes", "No"},
                [this](int button) {
                    if (button == 0)
                        colorScheme_->DeleteCurrent();
                });
    } else if (cmd == "view.gridprops") {
        ShowGridDialog();
    } else if (cmd == "view.mirror" || cmd == "view.wrap") {
        bool& on = cmd == "view.mirror" ? doc::Symmetry().mirror : doc::Symmetry().wrap;
        on = !on;
        menus_->SetChecked(cmd, on);
        Db().Set(cmd, on ? "1" : "0");
    } else if (cmd == "view.rulers") {
        windows_->SetRulers(!windows_->Rulers());
        menus_->SetChecked("view.rulers", windows_->Rulers());
    } else if (cmd == "win.cascade") {
        windows_->Cascade();
    } else if (cmd == "win.tileh" || cmd == "win.tilev") {
        windows_->Tile(cmd == "win.tilev");
    } else if (cmd == "win.closeall") {
        CloseAllImages({});
    } else if (cmd == "win.fit") {
        windows_->FitToImage(active);
    } else if (cmd == "win.new" || cmd == "win.duplicate") {
        if (active) {
            // A copy of the composite as a new image.
            auto copy = std::make_unique<doc::Document>(active->Width(), active->Height(), true, 0xFFFFFF);
            copy->Current().px = active->doc->Composite();
            copy->Invalidate(copy->Bounds());
            windows_->CreateImage(std::move(copy));
        }
    } else if (cmd == "win.activate") {
        const int index = source ? source->GetAttribute<int>("index", -1) : -1;
        if (index >= 0 && index < int(windows_->Images().size())) {
            WindowManager::Image* im = windows_->Images()[size_t(index)].get();
            if (im->minimized)
                windows_->Command("win.max", im->el);
            windows_->Activate(im);
        }
    } else if (cmd == "tube.options") {
        ShowTubeOptions();
    } else if (cmd == "tube.import") {
        ImportTube();
    } else if (cmd.starts_with("node.")) {
        canvas_->NodeCommand(cmd);
    } else if (cmd == "obj.nodeedit") {
        canvas_->ToggleNodeEdit();
    } else if (cmd == "obj.edittext") {
        // The selected text object in Text Entry.
        if (const std::string path = SelectedTextObject(); !path.empty())
            ShowTextDialog(windows_->Active(), {0, 0}, path);
        else
            SetStatus("Select a text object first (click it with the Object Selector, or in the Layer palette).");
    } else if (cmd == "obj.properties") {
        doc::Document* d = ActiveDocument();
        if (d && d->Current().kind == doc::LayerKind::Vector && !d->Current().selectedObject.empty())
            ShowVectorDialog(d->CurrentIndex(), d->Current().selectedObject);
        else
            SetStatus("Select a vector object first (click it with the Object Selector).");
    } else if (cmd == "deform.apply") {
        canvas_->ApplyDeform();
    } else if (cmd == "deform.cancel") {
        canvas_->CancelDeform();
    } else if (cmd == "texture.swap") {
        styles_->SwapTextures();
        SaveSettings();
    } else if (cmd == "color.other") {
        // Recent Colors' Other...: the Color dialog for the same swatch.
        if (TopDialog() == "dlg-recent")
            CloseDialog();
        styles_->UseSolidColor(recentBackground_, true);
        ShowColorDialog(recentBackground_);
    } else if (cmd == "color.swap") {
        std::swap(fg_, bg_);
        styles_->Swap();
        UpdateColors();
    } else {
        SetStatus(std::format("\"{}\" is not available yet.", source ? Attr(source, "tip", cmd) : cmd));
    }
}

// ---- layers ------------------------------------------------------------------

doc::Document* App::ActiveDocument() const
{
    WindowManager::Image* image = windows_->Active();
    return image ? image->doc.get() : nullptr;
}

void App::RebuildLayerMenu(doc::Document* d)
{
    Rml::Element* list = doc_->GetElementById("layer-menu-list");
    if (!list)
        return;
    std::string rml;
    if (d)
        for (int i = 0; i < d->LayerCount(); ++i)
            rml += std::format(R"(<mi cmd="layer.select" index="{}"{}{}>Layer <u>{}</u> - "{}"</mi>)", i, i == d->CurrentIndex() ? R"( checked="1")" : "",
                i < 9 ? std::format(R"( key="Ctrl+{}")", i + 1) : "", i + 1, Escape(d->Layers()[size_t(i)].name));
    if (list->GetAttribute<Rml::String>("built", "") != rml) {
        list->SetInnerRML(rml);
        list->SetAttribute("built", rml);
        menus_->Refresh();
    }
}

void App::ShowLayerDialog(int layer, bool create)
{
    doc::Document* d = ActiveDocument();
    if (!d)
        return;
    layerDialogLayer_ = create ? -1 : layer;
    const doc::Layer* l = create ? nullptr : &d->Layers()[size_t(layer)];
    if (auto* name = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ld-name")))
        name->SetValue(create ? d->NextLayerName() : l->name);
    if (auto* blend = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ld-blend")))
        blend->SetSelection(create ? 0 : int(l->blend));
    ToolOptions::BuildNumEdits(doc_->GetElementById("dlg-layer"));
    ToolOptions::SetNumEditValue(doc_->GetElementById("ld-opacity"), create ? 100 : int(std::lround(l->opacity * 100)));
    ToolOptions::SetNumEditValue(doc_->GetElementById("ld-group"), create ? 0 : l->group);
    auto check = [&](const char* id, bool on) {
        if (Rml::Element* e = doc_->GetElementById(id)) {
            if (on)
                e->SetAttribute("checked", "");
            else
                e->RemoveAttribute("checked");
        }
    };
    check("ld-visible", create || l->visible);
    check("ld-lock", !create && l->lockAlpha);
    ShowDialog("dlg-layer");
    if (auto* name = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ld-name"))) {
        name->Focus();
        name->SetSelectionRange(0, int(name->GetValue().size()));
    }
}

void App::ApplyLayerDialog()
{
    doc::Document* d = ActiveDocument();
    if (!d) {
        CloseDialog();
        return;
    }
    std::string name = "Layer";
    if (auto* n = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ld-name")))
        name = n->GetValue();
    int blend = 0;
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ld-blend")))
        blend = std::clamp(b->GetSelection(), 0, doc::kBlendModeCount - 1);
    const int opacity = ToolOptions::NumEditValue(doc_->GetElementById("ld-opacity"));
    const int group = ToolOptions::NumEditValue(doc_->GetElementById("ld-group"));
    const bool visible = doc_->GetElementById("ld-visible")->HasAttribute("checked");
    const bool lock = doc_->GetElementById("ld-lock")->HasAttribute("checked");
    CloseDialog();

    int index = layerDialogLayer_;
    if (index < 0) {
        d->PushStructureUndo("Layer Add");
        index = d->AddLayer(name);
    } else {
        d->PushPropertiesUndo("Layer Properties");
    }
    doc::Layer& l = d->Layers()[size_t(index)];
    l.name = name.empty() ? l.name : name;
    l.blend = doc::BlendMode(blend);
    l.opacity = float(opacity) / 100.f;
    l.group = group;
    l.visible = visible;
    l.lockAlpha = lock;
    d->LayersChanged();
    d->modified = true;
    RefreshImageState();
}

bool App::CopyVectorObject(doc::Document& d, bool cut)
{
    // The chosen object of a vector layer, when no pixels are selected.
    doc::Layer& layer = d.Current();
    if (layer.kind != doc::LayerKind::Vector || layer.selectedObject.empty() || d.HasSelection())
        return false;
    const std::string path = layer.selectedObject;
    const float w = float(d.Width()), h = float(d.Height());
    std::array<float, 4> box{};
    if (!SvgObjectBox(layer.markup, w, h, path, box))
        return false;
    // Room round its box for the stroke and arrowheads (the box is the shapes' geometry).
    SvgObjectStyle style;
    float sx = 1, sy = 1, ox = 0, oy = 0;
    SvgUnitsOnImage(layer.markup, w, h, sx, sy, ox, oy);
    const float stroke = GetSvgObjectStyle(layer.markup, path, style) && style.stroke != "none" ? style.strokeWidth * (sx + sy) / 2 : 0.f;
    const float pad = std::ceil(stroke * (style.lineStyle >= 1 && style.lineStyle <= 3 ? 3.f : 0.5f)) + 1;
    const int x0 = int(std::floor(box[0] - pad)), y0 = int(std::floor(box[1] - pad));
    const int x1 = int(std::ceil(box[2] + pad)), y1 = int(std::ceil(box[3] + pad));
    const int cw = std::max(1, x1 - x0), ch = std::max(1, y1 - y0);
    // The object alone (its groups' transforms and styles, the definitions it uses), in image pixels from its box.
    const std::string only = SvgOnlyObject(layer.markup, path);
    const size_t open = only.find('>', only.find("<svg")), close = only.rfind("</svg>");
    if (open == std::string::npos || close == std::string::npos || close < open)
        return false;
    doc::ClipImage clip;
    clip.svg = std::format(R"X(<g transform="translate({} {}) matrix({} 0 0 {} {} {})">{}</g>)X", -x0, -y0, sx, sy, ox, oy, only.substr(open + 1, close - open - 1));
    clip.width = cw, clip.height = ch;
    clip.x = x0, clip.y = y0, clip.hasOrigin = true;
    // Drawn, for pasting as pixels.
    if (!vg_)
        return false;
    if (!html_)
        html_ = std::make_unique<HtmlLayerRenderer>(vg_, *renderer_);
    std::string error;
    if (!html_->RenderSvg(std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)", clip.svg), cw, ch, clip.px, error) || clip.px.empty())
        return false;
    clipboard_ = std::move(clip);
    if (cut) {
        d.PushStructureUndo("Cut");
        d.Current().markup = SvgWithoutObject(d.Current().markup, path);
        d.Current().selectedObject.clear();
        d.modified = true;
    }
    SetStatus(std::format("{} the vector object ({} x {}).", cut ? "Cut" : "Copied", cw, ch));
    return true;
}

void App::ShowFavoritesMenu(const std::string& dir, bool addOnly, float x, float y)
{
    Rml::Element* menu = doc_->GetElementById("m-fd-fav");
    if (!menu)
        return;
    menu->SetInnerRML(files_->FavoritesMenu(dir, addOnly));
    // Measured again (its items change each time), once they have their styles: opened, laid out, then opened
    // again with the right width.
    menu->RemoveAttribute("sized");
    menus_->Refresh();
    menus_->OpenPopup("m-fd-fav", x, y);
    menu->RemoveAttribute("sized");
    menus_->OpenPopup("m-fd-fav", x, y);
}

void App::SyncMergeWithInfo()
{
    // What the chosen merge type does (the lower layer is the bottom shape, the upper the top one).
    static const char* const info[] = {
        "Union: both layers, the upper over the lower.",
        "Difference: the lower layer, without where the upper one is.",
        "Intersection: only where both layers are.",
        "Exclusion: where either layer is, but not both.",
        "Division: the lower layer cut along the upper one's outline, into two layers (inside and outside).",
    };
    int op = 0;
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("mw-op")))
        op = std::clamp(std::atoi(sel->GetValue().c_str()), 0, 4);
    if (Rml::Element* el = doc_->GetElementById("mw-info"))
        el->SetInnerRML(std::string(info[op]) + " Any kind of layer becomes a raster layer.");
}

void App::LayerCommand(const std::string& cmd, Rml::Element* source)
{
    doc::Document* d = ActiveDocument();
    if (!d)
        return;
    const int cur = d->CurrentIndex();
    bool changed = true;
    if (cmd == "layer.newraster") {
        ShowLayerDialog(-1, true);
        return;
    } else if (cmd == "layer.newhtml") {
        // A transparent layer drawn from markup; the Editor opens on it.
        d->PushStructureUndo("New HTML Layer");
        int n = 1;
        auto taken = [&](const std::string& name) {
            return std::any_of(d->Layers().begin(), d->Layers().end(), [&](const doc::Layer& l) { return l.name == name; });
        };
        while (taken("HTML" + std::to_string(n)))
            ++n;
        const int index = d->AddLayer("HTML" + std::to_string(n));
        doc::Layer& layer = d->Layers()[size_t(index)];
        layer.kind = doc::LayerKind::Html;
        layer.markup = "<html>\n<head>\n<style>\n"
                     "body { padding: 20px; }\n"
                     "h1 { color: #ffffff; font-size: 40px; text-align: center; }\n"
                     "</style>\n</head>\n<body>\n<h1>Hello</h1>\n</body>\n</html>\n";
        windows_->SetPaletteVisible("pal-html", true, false);
    } else if (cmd == "layer.newvector") {
        // An empty transparent layer drawn from SVG; the editor opens on it.
        d->PushStructureUndo("New Vector Layer");
        int n = 1;
        auto taken = [&](const std::string& name) {
            return std::any_of(d->Layers().begin(), d->Layers().end(), [&](const doc::Layer& l) { return l.name == name; });
        };
        while (taken("Vector" + std::to_string(n)))
            ++n;
        const int index = d->AddLayer("Vector" + std::to_string(n));
        doc::Layer& layer = d->Layers()[size_t(index)];
        layer.kind = doc::LayerKind::Vector;
        layer.markup = "<svg xmlns=\"http://www.w3.org/2000/svg\">\n</svg>\n"; // empty: drawn into with the tools or the editor
        windows_->SetPaletteVisible("pal-html", true, false);
    } else if (cmd == "layer.newskin") {
        // A layer of nine-slice objects; the Skin Object tool makes and changes them.
        d->PushStructureUndo("New Skin Layer");
        int n = 1;
        while (std::any_of(d->Layers().begin(), d->Layers().end(), [&](const doc::Layer& l) { return l.name == "Skin" + std::to_string(n); }))
            ++n;
        d->AddLayer("Skin" + std::to_string(n));
        d->Current().kind = doc::LayerKind::Skin;
        tools_->Select("skin");
        canvas_->ToolChanged();
    } else if (cmd == "layer.newshader") {
        // A layer drawn by a GLSL fragment shader (Shadertoy's mainImage); the editor opens on it.
        d->PushStructureUndo("New Shader Layer");
        int n = 1;
        auto taken = [&](const std::string& name) {
            return std::any_of(d->Layers().begin(), d->Layers().end(), [&](const doc::Layer& l) { return l.name == name; });
        };
        while (taken("Shader" + std::to_string(n)))
            ++n;
        const int index = d->AddLayer("Shader" + std::to_string(n));
        doc::Layer& layer = d->Layers()[size_t(index)];
        layer.kind = doc::LayerKind::Shader;
        layer.markup = "// GLSL ES 3.00, as on Shadertoy: fragCoord counts from the bottom left.\n"
                       "// Uniforms: iResolution, iTime, iTimeDelta, iFrame, iMouse, iDate.\n"
                       "void mainImage(out vec4 fragColor, in vec2 fragCoord)\n"
                       "{\n"
                       "    vec2 uv = fragCoord / iResolution.xy;\n"
                       "    vec2 p = (fragCoord - 0.5 * iResolution.xy) / iResolution.y;\n"
                       "    vec3 col = 0.5 + 0.5 * cos(6.2831 * (uv.xyx + vec3(0.0, 0.33, 0.67)));\n"
                       "    float ring = smoothstep(0.02, 0.0, abs(length(p) - 0.3));\n"
                       "    fragColor = vec4(mix(col, vec3(1.0), ring), 1.0);\n"
                       "}\n";
        windows_->SetPaletteVisible("pal-html", true, false);
    } else if (cmd == "layer.toraster") {
        // An HTML layer keeps its pixels and becomes paintable; the markup is gone.
        doc::Layer& layer = d->Layers()[size_t(cur)];
        if (layer.kind == doc::LayerKind::Raster)
            return;
        d->PushStructureUndo("Convert to Raster Layer");
        layer.kind = doc::LayerKind::Raster;
        layer.markup.clear();
        layer.markupShown.clear();
        layer.skins.clear();
    } else if (cmd == "layer.props" || cmd == "layer.rename") {
        ShowLayerDialog(cur, false);
        return;
    } else if (cmd == "layer.promote") {
        // The Background layer becomes an ordinary layer (it can then be moved, deformed, made transparent).
        doc::Layer& layer = d->Layers()[size_t(cur)];
        if (!layer.background)
            return;
        d->PushStructureUndo("Promote to Layer");
        layer.background = false;
        if (layer.name == "Background") {
            int n = 1;
            auto taken = [&](const std::string& name) {
                for (const doc::Layer& l : d->Layers())
                    if (l.name == name)
                        return true;
                return false;
            };
            while (taken("Layer" + std::to_string(n)))
                ++n;
            layer.name = "Layer" + std::to_string(n);
        }
        d->LayersChanged();
    } else if (cmd == "layer.duplicate") {
        d->PushStructureUndo("Layer Duplicate");
        d->DuplicateLayer(cur);
    } else if (cmd == "layer.delete") {
        if (d->LayerCount() <= 1)
            return;
        MessageBox("Pictur", "Are you sure you want to delete the current layer?", "question", {"Yes", "No"}, [this, d](int button) {
            if (button != 0 || ActiveDocument() != d)
                return;
            d->PushStructureUndo("Layer Delete");
            d->DeleteLayer(d->CurrentIndex());
            RefreshImageState();
        });
        return;
    } else if (cmd == "layer.select") {
        d->SetCurrent(source ? source->GetAttribute<int>("index", cur) : cur);
    } else if (cmd == "layer.setblend") {
        const int layer = layers_->PopupLayer() >= 0 && layers_->PopupLayer() < d->LayerCount() ? layers_->PopupLayer() : cur;
        const int mode = source ? source->GetAttribute<int>("mode", 0) : 0;
        d->PushPropertiesUndo("Layer Blend Mode");
        d->Layers()[size_t(layer)].blend = doc::BlendMode(std::clamp(mode, 0, doc::kBlendModeCount - 1));
        d->LayersChanged();
    } else if (cmd == "arrange.top" || cmd == "arrange.up" || cmd == "arrange.down" || cmd == "arrange.bottom") {
        const int to = cmd == "arrange.top" ? d->LayerCount() - 1 : cmd == "arrange.up" ? cur + 1 : cmd == "arrange.down" ? cur - 1 : 0;
        d->PushStructureUndo("Change Layer Order");
        d->MoveLayer(cur, to);
    } else if (cmd.starts_with("lview.")) {
        d->PushPropertiesUndo("Layer View");
        for (int i = 0; i < d->LayerCount(); ++i) {
            doc::Layer& l = d->Layers()[size_t(i)];
            l.visible = cmd == "lview.all" ? true : cmd == "lview.none" ? false : cmd == "lview.current" ? i == cur : !l.visible;
        }
        d->LayersChanged();
    } else if (cmd == "merge.with") {
        // Merge With: the other layers to choose from (numbered from 1 at the bottom), the one below the current first.
        if (d->LayerCount() < 2)
            return;
        auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("mw-layer"));
        if (!list)
            return;
        list->RemoveAll();
        for (int i = d->LayerCount() - 1; i >= 0; --i)
            if (i != cur)
                list->Add(Escape(std::format("{}. {}", i + 1, d->Layers()[size_t(i)].name)), std::to_string(i)); // as the Layers menu counts
        list->SetValue(std::to_string(cur > 0 ? cur - 1 : cur + 1));
        SyncMergeWithInfo();
        ShowDialog("dlg-mergewith");
        return;
    } else if (cmd == "merge.visible") {
        d->PushStructureUndo("Merge Visible");
        d->MergeVisible();
    } else if (cmd == "merge.all") {
        d->PushStructureUndo("Merge All");
        d->MergeAll(bg_);
    } else {
        changed = false;
        SetStatus(std::format("\"{}\" is not available yet.", cmd));
    }
    if (changed) {
        d->modified = true;
        RefreshImageState();
    }
}

// ---- selections and clipboard ----------------------------------------------------

void App::AskNumber(const std::string& title, const std::string& label, int value, int min, int max, std::function<void(int)> action)
{
    if (Rml::Element* t = doc_->GetElementById("num-title"))
        t->SetInnerRML(Escape(title));
    if (Rml::Element* l = doc_->GetElementById("num-label"))
        l->SetInnerRML(Escape(label));
    ToolOptions::BuildNumEdits(doc_->GetElementById("dlg-number"));
    if (Rml::Element* n = doc_->GetElementById("num-value")) {
        n->SetAttribute("min", min);
        n->SetAttribute("max", max);
        ToolOptions::SetNumEditValue(n, value);
    }
    numberAction_ = std::move(action);
    ShowDialog("dlg-number");
}

void App::AskName(const std::string& title, const std::string& label, const std::string& value, std::function<void(const std::string&)> action)
{
    if (Rml::Element* t = doc_->GetElementById("name-title"))
        t->SetInnerRML(Escape(title));
    if (Rml::Element* l = doc_->GetElementById("name-label"))
        l->SetInnerRML(Escape(label));
    nameAction_ = std::move(action);
    ShowDialog("dlg-name");
    // The name selected, so typing replaces it.
    if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("name-value"))) {
        input->SetValue(value);
        input->Focus();
        input->SetSelectionRange(0, int(value.size()));
    }
}

void App::ApplyColorScheme()
{
    const scheme::Scheme& s = colorScheme_->Edited();
    scheme::SetCurrent(s);
    Db().Set("colorscheme.name", s.name);
    Db().Set("colorscheme.colors", scheme::Serialize(s));
    ApplyScheme();
}

void App::SelectionCommand(const std::string& cmd)
{
    WindowManager::Image* image = windows_->Active();
    doc::Document* d = image ? image->doc.get() : nullptr;
    auto done = [this] { RefreshImageState(); };
    const int tolerance = [this] {
        Rml::Element* t = doc_->GetElementById("opt-tolerance");
        return t ? ToolOptions::NumEditValue(t) : 10;
    }();

    if (cmd == "paste.newimage") {
        if (clipboard_.Empty())
            return;
        if (!clipboard_.svg.empty()) {
            // A vector object: an image its size with a vector layer holding it (still editable).
            auto doc = std::make_unique<doc::Document>(clipboard_.width, clipboard_.height, true, 0xFFFFFF);
            doc->AddLayer("Vector1");
            doc->Current().kind = doc::LayerKind::Vector;
            doc->Current().markup = std::format("<svg xmlns=\"http://www.w3.org/2000/svg\">\n{}\n</svg>\n", clipboard_.svg);
            doc->modified = false;
            windows_->CreateImage(std::move(doc));
            return;
        }
        windows_->CreateImage(doc::DocumentFromClip(clipboard_));
        return;
    }
    if (!d)
        return;
    const auto& sample = d->Current().px;

    if (cmd == "sel.all") {
        d->PushSelectionUndo("Select All");
        d->SelectAll();
    } else if (cmd == "sel.none") {
        if (d->FloatingIndex() >= 0) {
            d->PushCanvasUndo("Defloat");
            d->Defloat();
        }
        if (d->HasSelection()) {
            d->PushSelectionUndo("Select None");
            d->SelectNone();
        }
    } else if (cmd == "sel.invert") {
        d->PushSelectionUndo("Invert Selection");
        doc::InvertSelection(*d);
    } else if (cmd == "sel.hide") {
        d->marqueeHidden = !d->marqueeHidden;
    } else if (cmd == "sel.promote") {
        d->PushStructureUndo("Promote To Layer");
        d->PromoteSelection();
    } else if (cmd == "sel.float") {
        d->PushCanvasUndo("Float");
        d->Float();
    } else if (cmd == "sel.defloat") {
        d->PushCanvasUndo("Defloat");
        d->Defloat();
    } else if (cmd == "smod.expand" || cmd == "smod.contract" || cmd == "smod.feather") {
        const bool feather = cmd == "smod.feather", expand = cmd == "smod.expand";
        AskNumber(feather ? "Feather Selection" : expand ? "Expand Selection" : "Contract Selection", feather ? "Feather value:" : "Number of pixels:",
            1, 1, 200, [this, d, feather, expand](int n) {
                if (ActiveDocument() != d || !d->HasSelection())
                    return;
                d->PushSelectionUndo(feather ? "Feather" : expand ? "Expand Selection" : "Contract Selection");
                doc::Mask m = d->SelectionMask();
                if (feather)
                    doc::Feather(m, d->Width(), d->Height(), n);
                else
                    doc::ExpandContract(m, d->Width(), d->Height(), expand ? n : -n);
                d->SetSelection(std::move(m));
                RefreshImageState();
            });
        return;
    } else if (cmd == "smod.grow") {
        d->PushSelectionUndo("Grow Selection");
        doc::GrowSelection(*d, sample, tolerance);
    } else if (cmd == "smod.similar") {
        d->PushSelectionUndo("Select Similar");
        doc::SelectSimilar(*d, sample, tolerance);
    } else if (cmd == "image.crop") {
        if (!d->HasSelection())
            return;
        d->PushCanvasUndo("Crop to Selection");
        d->Crop(d->SelectionBounds());
    } else if (cmd == "tool.crop") {
        canvas_->ApplyCrop();
    } else if ((cmd == "edit.copy" || cmd == "edit.cut") && CopyVectorObject(*d, cmd == "edit.cut")) {
        // A chosen vector object (and no selection): the object itself.
    } else if (cmd == "edit.copy" || cmd == "edit.copymerged") {
        clipboard_ = doc::CopySelection(*d, cmd == "edit.copymerged");
        SetStatus(std::format("Copied {} x {}", clipboard_.width, clipboard_.height));
    } else if (cmd == "edit.cut") {
        // Pixels; on a markup layer they are drawn from the markup, so only a raster layer's can be cut.
        if (RefuseHtmlLayer())
            return;
        clipboard_ = doc::CopySelection(*d, false);
        d->BeginEdit();
        d->EndEdit("Cut", doc::ClearArea(*d, doc::Rgba::FromRgb(bg_)));
    } else if (cmd == "empty.clipboard") {
        clipboard_ = {};
    } else if (cmd.starts_with("paste.")) {
        if (clipboard_.Empty())
            return;
        if (cmd == "paste.newlayer" && !clipboard_.svg.empty() && !d->Paletted()) {
            // A vector object: on a new vector layer, where it was copied from (else in the middle).
            d->PushStructureUndo("Paste as New Layer");
            const int x = clipboard_.hasOrigin ? clipboard_.x : (d->Width() - clipboard_.width) / 2;
            const int y = clipboard_.hasOrigin ? clipboard_.y : (d->Height() - clipboard_.height) / 2;
            int n = 1;
            while (std::any_of(d->Layers().begin(), d->Layers().end(), [&](const doc::Layer& l) { return l.name == "Vector" + std::to_string(n); }))
                ++n;
            d->AddLayer("Vector" + std::to_string(n));
            d->Current().kind = doc::LayerKind::Vector;
            d->Current().markup = std::format("<svg xmlns=\"http://www.w3.org/2000/svg\">\n<g transform=\"translate({} {})\">{}</g>\n</svg>\n", x, y, clipboard_.svg);
        } else if (cmd == "paste.newlayer") {
            d->PushStructureUndo("Paste as New Layer");
            doc::PasteAsLayer(*d, clipboard_, d->NextLayerName());
        } else {
            d->PushCanvasUndo("Paste");
            if (cmd == "paste.into")
                doc::PasteIntoSelection(*d, clipboard_);
            else
                doc::PasteAsSelection(*d, clipboard_, cmd == "paste.transparent", doc::Rgba::FromRgb(bg_));
            // Pasted selections are moved with the Mover, as in PSP.
            tools_->Select("mover");
            canvas_->ToolChanged();
            // As a new selection: it follows the mouse until a click places it.
            if (cmd != "paste.into")
                canvas_->StartPasteFollow(windows_->Active(), mouse_);
        }
    } else {
        SetStatus(std::format("\"{}\" is not available yet.", cmd));
        return;
    }
    d->modified = cmd != "edit.copy" && cmd != "edit.copymerged" && cmd != "empty.clipboard" && cmd != "sel.hide" ? true : d->modified;
    done();
}

void App::ShowTextureDialog(bool background)
{
    styles_->PrepareTextureDialog(background);
    ShowDialog("dlg-texture");
}

doc::Tube* App::GetTube(const std::string& name)
{
    auto& slot = tubes_[name];
    if (!slot) {
        slot = std::make_unique<doc::Tube>();
        const auto file = tubeFiles_.find(name);
        if (file == tubeFiles_.end() || !doc::LoadTube(file->second, *slot))
            slot->sheet = {};
    }
    return slot.get();
}

void App::ShowTubeOptions()
{
    Rml::Element* box = doc_->GetElementById("opt-tube");
    tubeDialogName_ = box ? Attr(box, "value") : std::string();
    doc::Tube* t = tubeDialogName_.empty() ? nullptr : GetTube(tubeDialogName_);
    if (!t || t->sheet.Empty()) {
        SetStatus("No picture tube: add tubes to resources/tubes.");
        return;
    }
    auto num = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    auto text = [&](const char* id, const std::string& v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            el->SetInnerRML(Escape(v));
    };
    text("tb-name", tubeDialogName_);
    text("tb-file", tubeFiles_.contains(tubeDialogName_) ? tubeFiles_[tubeDialogName_] : tubeDir_ + "/" + tubeDialogName_ + ".tube");
    num("tb-across", t->across);
    num("tb-down", t->down);
    num("tb-total", t->count);
    // Placement options start from the Tool Options values, as in PSP.
    auto select = [&](const char* from, const char* to) {
        auto* a = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(from));
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(to));
        if (a && b)
            b->SetValue(a->GetValue());
    };
    select("opt-place", "tb-place");
    select("opt-selmode", "tb-select");
    if (Rml::Element* step = doc_->GetElementById("opt-step"))
        num("tb-step", ToolOptions::NumEditValue(step));
    if (Rml::Element* def = doc_->GetElementById("tb-default"))
        def->RemoveAttribute("checked");
    ShowDialog("dlg-tube");
}

void App::AcceptTubeOptions()
{
    doc::Tube* t = GetTube(tubeDialogName_);
    auto num = [&](const char* id, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? ToolOptions::NumEditValue(el) : fallback;
    };
    auto select = [&](const char* id) {
        auto* s = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id));
        return s ? std::atoi(s->GetValue().c_str()) : 0;
    };
    t->across = std::max(1, num("tb-across", t->across));
    t->down = std::max(1, num("tb-down", t->down));
    t->count = std::clamp(num("tb-total", t->count), 1, t->across * t->down);
    const int step = num("tb-step", t->step), placement = std::clamp(select("tb-place"), 0, 1), selection = std::clamp(select("tb-select"), 0, 4);
    // The Tool Options take the placement options.
    if (Rml::Element* el = doc_->GetElementById("opt-step"))
        ToolOptions::SetNumEditValue(el, step);
    if (auto* s = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("opt-place")))
        s->SetValue(std::to_string(placement));
    if (auto* s = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("opt-selmode")))
        s->SetValue(std::to_string(selection));
    Rml::Element* def = doc_->GetElementById("tb-default");
    if (def && def->HasAttribute("checked")) {
        t->step = step;
        t->placement = doc::TubePlacement(placement);
        t->selection = doc::TubeSelection(selection);
        // Beside the tube; where that cannot be written (Pictur's own folder in an AppImage), the tube is copied into the
        // user's folder and saved there (that copy then wins over Pictur's).
        std::filesystem::path at = tubeFiles_.contains(tubeDialogName_) ? std::filesystem::path(tubeFiles_[tubeDialogName_]) : std::filesystem::path(tubeDir_) / tubeDialogName_;
        at.replace_extension(".tube");
        bool saved = doc::SaveTubeSettings(at.string(), *t);
        if (!saved) {
            std::error_code ec;
            std::filesystem::create_directories(tubeDir_, ec);
            for (const auto& it : std::filesystem::directory_iterator(at.parent_path(), ec))
                if (it.path().stem() == at.stem())
                    std::filesystem::copy_file(it.path(), std::filesystem::path(tubeDir_) / it.path().filename(),
                        std::filesystem::copy_options::overwrite_existing, ec);
            saved = doc::SaveTubeSettings((std::filesystem::path(tubeDir_) / (tubeDialogName_ + ".tube")).string(), *t);
            if (saved)
                LoadTubes();
        }
        if (!saved)
            SetStatus("Could not save the picture tube's settings.");
        std::vector<TubeChoice> list = tools_->Tubes();
        for (TubeChoice& c : list)
            if (c.name == tubeDialogName_)
                c = {c.name, step, placement, selection};
        tools_->SetTubes(std::move(list));
    }
    tubeThumbs_.clear(); // the first cell may have changed
    CloseDialog();
}

void App::ShowGradientDialog(bool background)
{
    styles_->PrepareGradientDialog(background);
    ShowDialog("dlg-gradient");
}

// ---- grid and guides ----------------------------------------------------------------

void App::SyncGridMenu()
{
    const CanvasController::GridGuides& g = canvas_->Grid();
    menus_->SetChecked("view.grid", g.showGrid);
    menus_->SetChecked("view.guides", g.showGuides);
    menus_->SetChecked("view.snapgrid", g.snapGrid);
    menus_->SetChecked("view.snapguides", g.snapGuides);
}

namespace {

void SetSwatch(Rml::ElementDocument* doc, const char* id, unsigned rgb)
{
    if (Rml::Element* swatch = doc->GetElementById(id))
        swatch->SetProperty("background-color", std::format("#{:06x}", rgb & 0xFFFFFF));
}

void SetChecked(Rml::ElementDocument* doc, const std::string& id, bool on)
{
    if (Rml::Element* el = doc->GetElementById(id)) {
        if (on)
            el->SetAttribute("checked", "");
        else
            el->RemoveAttribute("checked");
    }
}

bool IsChecked(Rml::ElementDocument* doc, const std::string& id)
{
    Rml::Element* el = doc->GetElementById(id);
    return el && el->HasAttribute("checked");
}

std::string InputValue(Rml::ElementDocument* doc, const char* id)
{
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc->GetElementById(id));
    return input ? input->GetValue() : std::string();
}

void SetInputValue(Rml::ElementDocument* doc, const char* id, const std::string& value)
{
    if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc->GetElementById(id)))
        input->SetValue(value);
}

} // namespace

namespace {

// Decrease Color Depth - 2 Colors: each radio group's buttons, in the order of their values.
const std::array<std::vector<const char*>, 4> kDepth2Groups{{{"dd2-grey", "dd2-red", "dd2-green", "dd2-blue"},
    {"dd2-nearest", "dd2-ordered", "dd2-error"}, {"dd2-floyd", "dd2-burkes", "dd2-stucki"}, {"dd2-nonweighted", "dd2-weighted"}}};
const char* const kDepth2Keys[] = {"depth2.component", "depth2.method", "depth2.diffusion", "depth2.weighted"};

} // namespace

void App::ShowDepth2Dialog()
{
    // As PSP: the choices made last time.
    static const char* const defaults[] = {"0", "0", "0", "1"};
    for (size_t g = 0; g < kDepth2Groups.size(); ++g) {
        const int chosen = std::clamp(std::atoi(Db().Get(kDepth2Keys[g], defaults[g]).c_str()), 0, int(kDepth2Groups[g].size()) - 1);
        for (size_t i = 0; i < kDepth2Groups[g].size(); ++i)
            SetChecked(doc_, kDepth2Groups[g][i], int(i) == chosen);
    }
    SyncDepth2Dialog();
    ShowDialog("dlg-depth2");
}

void App::SyncDepth2Dialog()
{
    // The error diffusion kinds only with Error diffusion.
    const bool diffusion = IsChecked(doc_, "dd2-error");
    for (const char* id : kDepth2Groups[2]) {
        if (Rml::Element* radio = doc_->GetElementById(id)) {
            if (diffusion)
                radio->RemoveAttribute("disabled");
            else
                radio->SetAttribute("disabled", "");
        }
        if (Rml::Element* row = doc_->GetElementById(std::string(id) + "-row"))
            row->SetClass("disabled", !diffusion);
    }
}

namespace {

void EnableControl(Rml::ElementDocument* doc, const std::string& id, bool on)
{
    if (Rml::Element* el = doc->GetElementById(id)) {
        if (on)
            el->RemoveAttribute("disabled");
        else
            el->SetAttribute("disabled", "");
    }
    if (Rml::Element* row = doc->GetElementById(id + "-row"))
        row->SetClass("disabled", !on);
}

const char* const kDepthPalettes[] = {"dn-median", "dn-octree", "dn-standard"};
const char* const kDepthMethods[] = {"dn-nearest", "dn-ordered", "dn-error"};

} // namespace

void App::ShowDepthDialog(int colors)
{
    depthColors_ = colors;
    const std::string key = std::format("depth{}.", colors);
    if (Rml::Element* title = doc_->GetElementById("dn-title"))
        title->SetInnerRML(std::format("Decrease Color Depth - {} Colors", colors));
    if (Rml::Element* label = doc_->GetElementById("dn-standard-label"))
        label->SetInnerRML(colors == 16 ? "<u>W</u>indows'" : "<u>S</u>tandard / Web-safe");
    // At 16 colours PSP has no Include Windows' colors; Reduce color bleeding takes its place.
    if (Rml::Element* row = doc_->GetElementById("dn-windows-row")) {
        if (colors == 16)
            row->SetProperty("display", "none");
        else
            row->RemoveProperty("display");
    }
    if (Rml::Element* row = doc_->GetElementById("dn-bleed-row"))
        row->SetProperty("top", colors == 16 ? "72px" : "93px");
    // As PSP: the choices made last time at this depth.
    const int palette = std::clamp(std::atoi(Db().Get(key + "palette", "0").c_str()), 0, 2);
    const int method = std::clamp(std::atoi(Db().Get(key + "method", "0").c_str()), 0, 2);
    for (int i = 0; i < 3; ++i) {
        SetChecked(doc_, kDepthPalettes[i], i == palette);
        SetChecked(doc_, kDepthMethods[i], i == method);
    }
    SetChecked(doc_, "dn-windows", colors == 256 && Db().Get(key + "windows", "0") == "1");
    SetChecked(doc_, "dn-bleed", Db().Get(key + "bleed", "0") == "1");
    SetChecked(doc_, "dn-boost", false);
    if (auto* boost = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("dn-boostby")))
        boost->SetValue(Db().Get(key + "boost", "1"));
    SyncDepthDialog();
    ShowDialog("dlg-depthn");
}

void App::SyncDepthDialog()
{
    const doc::Document* d = ActiveDocument();
    const bool standard = IsChecked(doc_, "dn-standard");
    // Ordered dither only with the fixed palette; an optimized one falls back to Nearest color.
    EnableControl(doc_, "dn-ordered", standard);
    if (!standard && IsChecked(doc_, "dn-ordered")) {
        SetChecked(doc_, "dn-ordered", false);
        SetChecked(doc_, "dn-nearest", true);
    }
    EnableControl(doc_, "dn-windows", !standard);
    EnableControl(doc_, "dn-bleed", IsChecked(doc_, "dn-error"));
    // Marked colors are the selection's.
    const bool boost = !standard && d && d->HasSelection();
    EnableControl(doc_, "dn-boost", boost);
    EnableControl(doc_, "dn-boostby", boost && IsChecked(doc_, "dn-boost"));
    if (Rml::Element* range = doc_->GetElementById("dn-boost-range"))
        range->SetClass("disabled-text", !boost);
}

void App::ApplyDepthDialog()
{
    doc::DepthOptions o;
    o.colors = depthColors_;
    for (int i = 0; i < 3; ++i) {
        if (IsChecked(doc_, kDepthPalettes[i]))
            o.palette = doc::DepthPalette(i);
        if (IsChecked(doc_, kDepthMethods[i]))
            o.method = doc::DepthMethod(i);
    }
    o.windowsColors = IsChecked(doc_, "dn-windows") && o.palette != doc::DepthPalette::Standard;
    o.reduceBleeding = IsChecked(doc_, "dn-bleed") && o.method == doc::DepthMethod::ErrorDiffusion;
    o.boost = std::clamp(std::atoi(InputValue(doc_, "dn-boostby").c_str()), 1, 10);
    const std::string key = std::format("depth{}.", depthColors_);
    Db().Set(key + "palette", std::to_string(int(o.palette)));
    Db().Set(key + "method", std::to_string(int(o.method)));
    Db().Set(key + "windows", IsChecked(doc_, "dn-windows") ? "1" : "0");
    Db().Set(key + "bleed", IsChecked(doc_, "dn-bleed") ? "1" : "0");
    Db().Set(key + "boost", std::to_string(o.boost));
    CloseDialog();
    doc::Document* d = ActiveDocument();
    if (!d)
        return;
    const bool boost = IsChecked(doc_, "dn-boost") && d->HasSelection() && o.palette != doc::DepthPalette::Standard;
    if (!boost)
        o.boost = 1;
    o.selection = boost ? &d->SelectionMask() : nullptr;
    d->PushCanvasUndo("Decrease Color Depth");
    doc::DecreaseColors(*d, o);
    RefreshImageState();
}

std::string App::PaletteFolder() const
{
    const std::string last = Db().Get("palette.dir", "");
    std::error_code ec;
    return !last.empty() && std::filesystem::is_directory(last, ec) ? last : resourceDir_ + "/palettes";
}

void App::ShowLoadPalette()
{
    files_->Prepare(FileDialog::Mode::Open, "Load Palette", PaletteFolder(), "",
        [this](const std::string& path) {
            Db().Set("palette.dir", std::filesystem::path(path).parent_path().string());
            std::string error;
            if (!doc::ReadPaletteFile(path, loadedPalette_, error)) {
                MessageBox("Load Palette", std::format("Unable to load {}:<br/>{}", Escape(FileName(path)), Escape(error)), "warning", {"OK"}, {});
                return;
            }
            if (Rml::Element* file = doc_->GetElementById("lp-file"))
                file->SetInnerRML(std::format("{} ({} colors)", Escape(std::filesystem::path(path).stem().string()), loadedPalette_.size()));
            // Maintain indexes: only an image that has palette entries to keep.
            const doc::Document* d = ActiveDocument();
            const bool indexed = d && d->Paletted();
            const int mode = std::clamp(std::atoi(Db().Get("palette.apply", "0").c_str()), 0, indexed ? 2 : 1);
            SetChecked(doc_, "lp-nearest", mode == 0);
            SetChecked(doc_, "lp-error", mode == 1);
            SetChecked(doc_, "lp-maintain", mode == 2);
            EnableControl(doc_, "lp-maintain", indexed);
            ShowDialog("dlg-loadpal");
        },
        {{"Palette Files (*.gpl, *.pal)", {"gpl", "pal"}}, {"GIMP Palette (*.gpl)", {"gpl"}}, {"PAL - Jasc or Microsoft Palette (*.pal)", {"pal"}},
            {"All Files (*.*)", {}}});
    ShowDialog("dlg-file");
}

void App::ApplyLoadedPalette()
{
    const int mode = IsChecked(doc_, "lp-maintain") ? 2 : IsChecked(doc_, "lp-error") ? 1 : 0;
    Db().Set("palette.apply", std::to_string(mode));
    CloseDialog();
    doc::Document* d = ActiveDocument();
    if (!d || loadedPalette_.empty())
        return;
    d->PushCanvasUndo("Load Palette");
    doc::ApplyPalette(*d, loadedPalette_, doc::ApplyPaletteMode(mode));
    RefreshImageState();
}

void App::ShowSavePalette()
{
    const doc::Document* d = ActiveDocument();
    const std::string name = d && !d->path.empty() ? std::filesystem::path(d->path).stem().string() : std::string("Palette");
    files_->Prepare(FileDialog::Mode::Save, "Save Palette As", PaletteFolder(), name + ".gpl",
        [this](const std::string& path) {
            doc::Document* d = ActiveDocument();
            if (!d)
                return;
            Db().Set("palette.dir", std::filesystem::path(path).parent_path().string());
            std::string error;
            if (!doc::WritePaletteFile(path, d->palette, std::filesystem::path(path).stem().string(), error)) {
                MessageBox("Save Palette", std::format("Unable to save {}:<br/>{}", Escape(FileName(path)), Escape(error)), "error", {"OK"}, {});
                return;
            }
            swatches_->Load(); // a palette saved to resources/palettes is in the Color Palette window's list
            SetStatus(std::format("Saved the palette to {}.", FileName(path)));
        },
        {{"GIMP Palette (*.gpl)", {"gpl"}}, {"PAL - Jasc Palette (*.pal)", {"pal"}}});
    ShowDialog("dlg-file");
}

void App::MaskCommand(const std::string& cmd)
{
    doc::Document* d = ActiveDocument();
    if (!d)
        return;
    doc::Layer& layer = d->Current();
    auto add = [&](const char* undo, auto values) {
        d->PushStructureUndo(undo);
        d->AddMask(std::move(values));
        RefreshImageState();
    };
    if (cmd == "mask.toggle") {
        // The Layer palette's mask button: a black mask to paint white on, or the mask removed.
        if (!layer.HasMask()) {
            add("New Mask", uint8_t(0));
            return;
        }
        MessageBox("Pictur", std::format("Delete the mask of {}?", Escape(layer.name)), "question", {"Yes", "No"}, [this](int button) {
            if (button == 0)
                MaskCommand("mask.delete");
        });
    } else if (cmd == "nmask.fromimage") {
        // Every open image can be the source (a different size is stretched to fit).
        if (auto* source = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("mi-source"))) {
            source->RemoveAll();
            const auto& images = windows_->Images();
            for (size_t i = 0; i < images.size(); ++i)
                source->Add(Escape(images[i]->name), std::to_string(i));
            for (size_t i = 0; i < images.size(); ++i)
                if (images[i].get() == windows_->Active())
                    source->SetSelection(int(i));
        }
        ShowDialog("dlg-maskimg");
    } else if (cmd == "mask.merge" && layer.HasMask() && layer.kind == doc::LayerKind::Raster) {
        d->PushStructureUndo("Merge Mask");
        d->MergeMask();
        RefreshImageState();
    } else if (cmd == "mask.delete" && layer.HasMask()) {
        d->PushStructureUndo("Delete Mask");
        d->DeleteMask();
        RefreshImageState();
    } else if (cmd == "mask.invert" && layer.HasMask()) {
        d->PushStructureUndo("Invert Mask");
        layer.maskInverted = !layer.maskInverted;
        d->LayersChanged();
        d->modified = true;
        RefreshImageState();
    } else if (cmd == "mask.edit" && layer.HasMask()) {
        d->SetEditMask(!d->EditingMask());
        RefreshImageState();
    }
}

void App::ApplyMaskFromImage()
{
    int from = 0;
    if (IsChecked(doc_, "mi-nonzero"))
        from = 1;
    else if (IsChecked(doc_, "mi-opacity"))
        from = 2;
    const bool invert = IsChecked(doc_, "mi-invert");
    auto* source = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("mi-source"));
    const size_t index = source ? size_t(std::max(0, std::atoi(source->GetValue().c_str()))) : 0;
    CloseDialog();
    doc::Document* d = ActiveDocument();
    const auto& images = windows_->Images();
    if (!d || index >= images.size())
        return;
    doc::Document& src = *images[index]->doc;
    const std::vector<doc::Rgba>& px = src.Composite();
    const int w = d->Width(), h = d->Height(), sw = src.Width(), sh = src.Height();
    // PSP's choices: the source's lightness, any colour at all (white) against black, or its opacity.
    std::vector<uint8_t> values(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const doc::Rgba p = px[size_t(y * sh / h) * sw + size_t(x * sw / w)];
            int v = from == 0   ? (p.r * 299 + p.g * 587 + p.b * 114) / 1000 * p.a / 255
                  : from == 1 ? (p.a > 0 && (p.r | p.g | p.b) ? 255 : 0)
                              : p.a;
            values[size_t(y) * w + x] = uint8_t(invert ? 255 - v : v);
        }
    d->PushStructureUndo("New Mask");
    d->AddMask(std::move(values));
    RefreshImageState();
}

void App::ShowUiScale()
{
    for (int percent : {100, 125, 150, 175, 200})
        menus_->SetChecked(std::format("ui.scale.{}", percent), std::lround(UiScale() * 100) == percent);
}

void App::ShowXColorsDialog()
{
    // As PSP: the choices made last time.
    Rml::Element* dialog = doc_->GetElementById("dlg-depthx");
    ToolOptions::BuildNumEdits(dialog);
    if (Rml::Element* count = doc_->GetElementById("dx-count"))
        ToolOptions::SetNumEditValue(count, std::atoi(Db().Get("depthx.colors", "256").c_str()));
    const bool standard = Db().Get("depthx.palette", "0") == "2";
    SetChecked(doc_, "dx-median", !standard);
    SetChecked(doc_, "dx-standard", standard);
    const bool diffusion = Db().Get("depthx.method", "0") == "2";
    SetChecked(doc_, "dx-nearest", !diffusion);
    SetChecked(doc_, "dx-error", diffusion);
    SetChecked(doc_, "dx-windows", Db().Get("depthx.windows", "0") == "1");
    SetChecked(doc_, "dx-bleed", Db().Get("depthx.bleed", "0") == "1");
    SetChecked(doc_, "dx-boost", false);
    if (auto* boost = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("dx-boostby")))
        boost->SetValue(Db().Get("depthx.boost", "1"));
    SyncXColorsDialog();
    ShowDialog("dlg-depthx");
}

void App::SyncXColorsDialog()
{
    const doc::Document* d = ActiveDocument();
    const bool standard = IsChecked(doc_, "dx-standard");
    EnableControl(doc_, "dx-windows", !standard);
    EnableControl(doc_, "dx-bleed", IsChecked(doc_, "dx-error"));
    const bool boost = !standard && d && d->HasSelection();
    EnableControl(doc_, "dx-boost", boost);
    EnableControl(doc_, "dx-boostby", boost && IsChecked(doc_, "dx-boost"));
    if (Rml::Element* range = doc_->GetElementById("dx-boost-range"))
        range->SetClass("disabled-text", !boost);
}

void App::ApplyXColorsDialog()
{
    doc::DepthOptions o;
    if (Rml::Element* count = doc_->GetElementById("dx-count"))
        o.colors = std::clamp(ToolOptions::NumEditValue(count), 2, 256);
    o.palette = IsChecked(doc_, "dx-standard") ? doc::DepthPalette::Standard : doc::DepthPalette::MedianCut;
    o.method = IsChecked(doc_, "dx-error") ? doc::DepthMethod::ErrorDiffusion : doc::DepthMethod::Nearest;
    o.windowsColors = IsChecked(doc_, "dx-windows") && o.palette != doc::DepthPalette::Standard;
    o.reduceBleeding = IsChecked(doc_, "dx-bleed") && o.method == doc::DepthMethod::ErrorDiffusion;
    o.boost = std::clamp(std::atoi(InputValue(doc_, "dx-boostby").c_str()), 1, 10);
    Db().Set("depthx.colors", std::to_string(o.colors));
    Db().Set("depthx.palette", std::to_string(int(o.palette)));
    Db().Set("depthx.method", std::to_string(int(o.method)));
    Db().Set("depthx.windows", IsChecked(doc_, "dx-windows") ? "1" : "0");
    Db().Set("depthx.bleed", IsChecked(doc_, "dx-bleed") ? "1" : "0");
    Db().Set("depthx.boost", std::to_string(o.boost));
    CloseDialog();
    doc::Document* d = ActiveDocument();
    if (!d)
        return;
    const bool boost = IsChecked(doc_, "dx-boost") && d->HasSelection() && o.palette != doc::DepthPalette::Standard;
    if (!boost)
        o.boost = 1;
    o.selection = boost ? &d->SelectionMask() : nullptr;
    d->PushCanvasUndo("Decrease Color Depth");
    doc::DecreaseColors(*d, o);
    RefreshImageState();
}

void App::ShowHighColorDialog(bool sixtyFourK)
{
    highColor64_ = sixtyFourK;
    if (Rml::Element* title = doc_->GetElementById("dk-title"))
        title->SetInnerRML(sixtyFourK ? "Decrease Color Depth-64K Colors" : "Decrease Color Depth-32K Colors");
    const bool diffusion = Db().Get(sixtyFourK ? "depth64k.method" : "depth32k.method", "0") == "1";
    SetChecked(doc_, "dk-nearest", !diffusion);
    SetChecked(doc_, "dk-error", diffusion);
    ShowDialog("dlg-depthk");
}

void App::ApplyHighColorDialog()
{
    const bool diffusion = IsChecked(doc_, "dk-error");
    Db().Set(highColor64_ ? "depth64k.method" : "depth32k.method", diffusion ? "1" : "0");
    CloseDialog();
    doc::Document* d = ActiveDocument();
    if (!d)
        return;
    d->PushCanvasUndo("Decrease Color Depth");
    doc::DecreaseToHighColor(*d, highColor64_, diffusion);
    RefreshImageState();
}

void App::ApplyDepth2Dialog()
{
    int chosen[4] = {};
    for (size_t g = 0; g < kDepth2Groups.size(); ++g) {
        for (size_t i = 0; i < kDepth2Groups[g].size(); ++i)
            if (IsChecked(doc_, kDepth2Groups[g][i]))
                chosen[g] = int(i);
        Db().Set(kDepth2Keys[g], std::to_string(chosen[g]));
    }
    CloseDialog();
    doc::Document* d = ActiveDocument();
    if (!d)
        return;
    d->PushCanvasUndo("Decrease Color Depth");
    doc::DecreaseTo2Colors(*d, doc::TwoColorComponent(chosen[0]), doc::TwoColorMethod(chosen[1]), doc::TwoColorDiffusion(chosen[2]), chosen[3] == 1);
    RefreshImageState();
}

void App::ShowPrefsColors()
{
    SetSwatch(doc_, "pr-color1", prefsLight_);
    SetSwatch(doc_, "pr-color2", prefsDark_);
    SetSwatch(doc_, "pr-stripe1", prefsStripe1_);
    SetSwatch(doc_, "pr-stripe2", prefsStripe2_);
    // The scheme these colours are, else Custom.
    static const std::pair<const char*, std::pair<unsigned, unsigned>> schemes[] = {{"none", {0xFFFFFF, 0xFFFFFF}},
        {"light", {0xFFFFFF, 0xE0E0E0}}, {"medium", {0xFFFFFF, 0xC0C0C0}}, {"dark", {0xFFFFFF, 0x666666}}, {"red", {0xFFFFFF, 0xFF9090}},
        {"green", {0xFFFFFF, 0x90E090}}, {"blue", {0xFFFFFF, 0x9090FF}}};
    std::string scheme = "custom";
    for (const auto& [name, colors] : schemes)
        if (colors.first == prefsLight_ && colors.second == prefsDark_)
            scheme = name;
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-scheme")); sel && sel->GetValue() != scheme)
        sel->SetValue(scheme);
}

void App::ShowTransparencyPrefs()
{
    const CheckerSettings& c = Checker();
    prefsLight_ = c.light & 0xFFFFFF;
    prefsDark_ = c.dark & 0xFFFFFF;
    // The size nearest the one there is.
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-size"))) {
        int best = 8;
        for (int s : {4, 6, 8, 16})
            if (std::abs(s - c.size) < std::abs(best - c.size))
                best = s;
        sel->SetValue(std::to_string(best));
    }
    prefsStripe1_ = c.stripe1 & 0xFFFFFF;
    prefsStripe2_ = c.stripe2 & 0xFFFFFF;
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-outside")))
        sel->SetValue(c.stripes ? "stripes" : "plain");
    ShowPrefsColors();
    ToolOptions::SetNumEditValue(doc_->GetElementById("pr-wire"), c.wireOpacity);
    ShowDialog("dlg-prefs");
}

void App::AcceptTransparencyPrefs()
{
    CheckerSettings& c = Checker();
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-size")))
        c.size = std::clamp(std::atoi(sel->GetValue().c_str()), 1, 64);
    c.light = prefsLight_;
    c.dark = prefsDark_;
    c.wireOpacity = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("pr-wire")), 0, 100);
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-outside")))
        c.stripes = sel->GetValue() != "plain";
    c.stripe1 = prefsStripe1_;
    c.stripe2 = prefsStripe2_;
    CheckerChanged();
    SaveSettings();
}

void App::ShowGridUnits(int units)
{
    // What the fields show now is kept: spacing for the measured units, counts for columns and rows.
    if (gridUnitsShown_ >= 0) {
        const float h = std::strtof(InputValue(doc_, "gg-hspacing").c_str(), nullptr), v = std::strtof(InputValue(doc_, "gg-vspacing").c_str(), nullptr);
        if (gridUnitsShown_ == 3) {
            if (h >= 1)
                gridColumnsEdit_ = std::clamp(int(std::lround(h)), 1, 1000);
            if (v >= 1)
                gridRowsEdit_ = std::clamp(int(std::lround(v)), 1, 1000);
        } else {
            if (h > 0)
                gridHSpacingEdit_ = h;
            if (v > 0)
                gridVSpacingEdit_ = v;
        }
    }
    if (units == gridUnitsShown_)
        return;
    gridUnitsShown_ = units;
    const bool counts = units == 3;
    if (Rml::Element* l = doc_->GetElementById("gg-hlabel"))
        l->SetInnerRML(counts ? "Columns:" : "Horizontal spacing:");
    if (Rml::Element* l = doc_->GetElementById("gg-vlabel"))
        l->SetInnerRML(counts ? "Rows:" : "Vertical spacing:");
    SetInputValue(doc_, "gg-hspacing", counts ? std::to_string(gridColumnsEdit_) : std::format("{:g}", gridHSpacingEdit_));
    SetInputValue(doc_, "gg-vspacing", counts ? std::to_string(gridRowsEdit_) : std::format("{:g}", gridVSpacingEdit_));
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gg-units")); sel && sel->GetValue() != std::to_string(units))
        sel->SetValue(std::to_string(units));
}

void App::ShowGridDialog()
{
    const CanvasController::GridGuides& g = canvas_->Grid();
    if (auto* units = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gg-units")))
        units->SetValue(std::to_string(g.units));
    gridHSpacingEdit_ = g.hSpacing;
    gridVSpacingEdit_ = g.vSpacing;
    gridColumnsEdit_ = g.columns;
    gridRowsEdit_ = g.rows;
    gridUnitsShown_ = -1;
    ShowGridUnits(g.units);
    gridColorEdit_ = g.gridColor;
    guideColorEdit_ = g.guideColor;
    SetSwatch(doc_, "gg-gridcolor", gridColorEdit_);
    SetSwatch(doc_, "gg-guidecolor", guideColorEdit_);
    for (int i = 0; i < 9; ++i)
        SetChecked(doc_, std::format("gg-snap{}", i), i == g.snapPoint);
    if (Rml::Element* influence = doc_->GetElementById("gg-influence"))
        ToolOptions::SetNumEditValue(influence, g.influence);
    SetChecked(doc_, "gg-snapgrid", g.snapGrid);
    SetChecked(doc_, "gg-snapguides", g.snapGuides);
    SetChecked(doc_, "gg-removeguides", false);
    SetChecked(doc_, "gg-setguidecolor", false);
    ShowDialog("dlg-grid");
}

void App::AcceptGridDialog()
{
    CanvasController::GridGuides& g = canvas_->Grid();
    if (auto* units = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gg-units")))
        g.units = std::clamp(std::atoi(units->GetValue().c_str()), 0, 3);
    ShowGridUnits(g.units); // takes in the fields
    g.hSpacing = gridHSpacingEdit_;
    g.vSpacing = gridVSpacingEdit_;
    g.columns = gridColumnsEdit_;
    g.rows = gridRowsEdit_;
    g.gridColor = gridColorEdit_;
    g.guideColor = guideColorEdit_;
    for (int i = 0; i < 9; ++i)
        if (IsChecked(doc_, std::format("gg-snap{}", i)))
            g.snapPoint = i;
    if (Rml::Element* influence = doc_->GetElementById("gg-influence"))
        g.influence = std::clamp(ToolOptions::NumEditValue(influence), 1, 100);
    g.snapGrid = IsChecked(doc_, "gg-snapgrid");
    g.snapGuides = IsChecked(doc_, "gg-snapguides");
    // The active image's guides: all removed, or all in the guide colour.
    if (doc::Document* d = ActiveDocument()) {
        if (IsChecked(doc_, "gg-removeguides") && !d->guides.empty()) {
            d->guides.clear();
            d->modified = true;
        } else if (IsChecked(doc_, "gg-setguidecolor")) {
            for (doc::Guide& guide : d->guides)
                guide.color = g.guideColor;
            d->modified = d->modified || !d->guides.empty();
        }
    }
    SyncGridMenu();
    SaveSettings();
    RefreshImageState();
}

void App::ShowGuideDialog(WindowManager::Image* image, int guide)
{
    if (!image || guide < 0 || guide >= int(image->doc->guides.size()))
        return;
    guideImage_ = image;
    guideIndex_ = guide;
    const doc::Guide& g = image->doc->guides[size_t(guide)];
    guidePropColor_ = g.color;
    SetSwatch(doc_, "gp-color", g.color);
    SetInputValue(doc_, "gp-position", std::to_string(g.position));
    SetChecked(doc_, "gp-delete", false);
    ShowDialog("dlg-guide");
}

void App::AcceptGuideDialog()
{
    // The image may have closed meanwhile.
    const auto& images = windows_->Images();
    if (std::none_of(images.begin(), images.end(), [&](const auto& im) { return im.get() == guideImage_; }))
        return;
    doc::Document& d = *guideImage_->doc;
    if (guideIndex_ < 0 || guideIndex_ >= int(d.guides.size()))
        return;
    if (IsChecked(doc_, "gp-delete")) {
        d.guides.erase(d.guides.begin() + guideIndex_);
    } else {
        doc::Guide& g = d.guides[size_t(guideIndex_)];
        g.color = guidePropColor_;
        const std::string pos = InputValue(doc_, "gp-position");
        if (!pos.empty())
            g.position = std::clamp(std::atoi(pos.c_str()), 0, g.horizontal ? d.Height() : d.Width());
    }
    d.modified = true;
    RefreshImageState();
}

// ---- Text tool ------------------------------------------------------------------------

void App::ShowTextDialog(WindowManager::Image* image, Rml::Vector2f at, const std::string& editPath)
{
    doc::Document& d = *image->doc;
    textImage_ = image;
    textLayer_ = -1;
    textPath_.clear();
    textMarkupBefore_.clear();
    std::string element;
    float scale = 1;
    Rml::Vector2f offset{0, 0};
    // Object Selector > Edit Text: the selected text object.
    doc::Layer& layer = d.Current();
    if (layer.kind == doc::LayerKind::Vector && !editPath.empty()) {
        const float w = float(d.Width()), h = float(d.Height());
        const std::string path = editPath;
        if (SvgElementName(layer.markup, path) == "text") {
            float sx = 1, sy = 1, ox = 0, oy = 0;
            SvgUnitsOnImage(layer.markup, w, h, sx, sy, ox, oy);
            element = SvgElementMarkup(layer.markup, path);
            scale = (sx + sy) / 2;
            offset = {ox, oy};
            textLayer_ = d.CurrentIndex();
            textPath_ = path;
            // Hidden while it is typed over (the preview shows it), back on Cancel.
            textMarkupBefore_ = layer.markup;
            SetSvgObjectVisible(layer.markup, path, false);
        }
    }
    text_->Prepare(at, element, scale, offset, ImageColor(bg_));
    // Text being changed: its gradients and patterns shown as they are (they live in the layer's <defs>).
    if (!element.empty() && !textMarkupBefore_.empty())
        text_->ShowPaints(vector_->StyleOfPaint(text_->OriginalStroke(), textMarkupBefore_), vector_->StyleOfPaint(text_->OriginalFill(), textMarkupBefore_));
    // New text: its outline as the Text tool's options set it.
    if (element.empty()) {
        Rml::Element* width = doc_->GetElementById("opt-width");
        auto* style = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("opt-linestyle"));
        if (tools_->Current().kind == ToolKind::Text && width)
            text_->SetOutline(float(ToolOptions::NumEditValue(width)), style && !style->GetValue().empty() ? std::atoi(style->GetValue().c_str()) : 0);
        else
            text_->SetOutline(1, 0);
    }
    ShowDialog("dlg-text");
    if (Rml::Element* box = doc_->GetElementById("te-text"))
        box->Focus();
}

std::string App::SelectedTextObject()
{
    doc::Document* d = ActiveDocument();
    if (!d || d->Current().kind != doc::LayerKind::Vector || d->Current().selectedObject.empty())
        return {};
    const doc::Layer& l = d->Current();
    if (l.markup != editTextMarkup_ || l.selectedObject != editTextPath_) {
        editTextMarkup_ = l.markup;
        editTextPath_ = l.selectedObject;
        editTextIsText_ = SvgElementName(l.markup, l.selectedObject) == "text";
    }
    return editTextIsText_ ? editTextPath_ : std::string();
}

void App::UpdateTextPreview()
{
    const bool open = std::find(dialogs_.begin(), dialogs_.end(), std::string("dlg-text")) != dialogs_.end();
    if (!open || !text_->Preview() || !textImage_) {
        canvas_->SetTextPreview(nullptr, "");
        return;
    }
    const TextSettings s = text_->Settings();
    const std::string element = TextDialog::Element(s, text_->At().x, text_->At().y, 1, text_->FillPaint(), text_->StrokePaint(), "preview");
    // Gradients and patterns as OK will make them: those the text has (in its layer's <defs>), and new ones from the
    // swatches. Worked out again only when the text or a style changes.
    using Kind = StylePalette::Kind;
    const auto& fill = text_->FillStyle();
    const auto& stroke = text_->StrokeStyle();
    const bool editing = textLayer_ >= 0;
    auto special = [](const StylePalette::Style& st) { return st.kind == Kind::Gradient || st.kind == Kind::Pattern; };
    const bool paints = ((!editing || text_->FillChanged()) && special(fill)) || ((!editing || text_->StrokeChanged()) && special(stroke));
    auto key = [](const StylePalette::Style& st) {
        const auto& g = st.gradientSettings;
        return std::format("{};{:06x};{};{};{};{};{};{};{};{};{};{}|", int(st.kind), st.color, st.gradient, st.pattern, st.scale, st.angle, int(g.style),
            g.angle, g.repeats, g.centerX, g.centerY, g.invert ? 1 : 0);
    };
    const std::string cacheKey = element + "\n" + (paints ? key(fill) + key(stroke) : std::string()) + std::to_string(textMarkupBefore_.size());
    if (cacheKey != textPreviewKey_) {
        textPreviewKey_ = cacheKey;
        std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}{}</svg>)", element, SvgDefsMarkup(textMarkupBefore_));
        if (paints)
            vector_->SetPaints(svg, textImage_->doc->Width(), textImage_->doc->Height(), "0", stroke, fill);
        const size_t open = svg.find('>'), close = svg.rfind("</svg>");
        textPreviewMarkup_ = open != std::string::npos && close != std::string::npos && close > open ? svg.substr(open + 1, close - open - 1) : element;
    }
    canvas_->SetTextPreview(textImage_, textPreviewMarkup_);
}

void App::CancelTextDialog()
{
    canvas_->SetTextPreview(nullptr, "");
    text_->Cancel();
    // The text being changed shows again, as it was.
    const auto& images = windows_->Images();
    const bool alive = std::any_of(images.begin(), images.end(), [&](const auto& im) { return im.get() == textImage_; });
    if (alive && textLayer_ >= 0 && textLayer_ < textImage_->doc->LayerCount() && !textMarkupBefore_.empty())
        textImage_->doc->Layers()[size_t(textLayer_)].markup = textMarkupBefore_;
    textImage_ = nullptr;
}

void App::AcceptTextDialog()
{
    canvas_->SetTextPreview(nullptr, "");
    const auto& images = windows_->Images();
    WindowManager::Image* image = textImage_;
    if (!image || std::none_of(images.begin(), images.end(), [&](const auto& im) { return im.get() == image; })) {
        text_->Cancel();
        return;
    }
    doc::Document& d = *image->doc;
    TextSettings s = text_->Settings();
    text_->Remember(s);
    // A palette or greyscale image has no vector layers: the text floats instead.
    if (s.createAs == 0 && d.Paletted() && !(textLayer_ >= 0 && textLayer_ < d.LayerCount()))
        s.createAs = 2;
    const bool editing = textLayer_ >= 0 && textLayer_ < d.LayerCount();
    if (editing)
        d.Layers()[size_t(textLayer_)].markup = textMarkupBefore_; // as it was, so the undo step holds it
    const bool empty = s.text.find_first_not_of(" \t\r\n") == std::string::npos;
    const float w = float(d.Width()), h = float(d.Height());
    const Rml::Vector2f at = text_->At();

    if (s.createAs == 0 && !empty) {
        // A vector object: SVG <text>, in the layer's own units.
        int layerIndex = d.CurrentIndex();
        std::string path;
        if (editing) {
            layerIndex = textLayer_;
            doc::Layer& layer = d.Layers()[size_t(layerIndex)];
            float sx = 1, sy = 1, ox = 0, oy = 0;
            SvgUnitsOnImage(layer.markup, w, h, sx, sy, ox, oy);
            d.PushStructureUndo("Edit Text");
            const std::string id = text_->OriginalId().empty() ? UniqueSvgId(layer.markup, "Text") : text_->OriginalId();
            ReplaceSvgElement(layer.markup, textPath_,
                TextDialog::Element(s, (at.x - ox) / sx, (at.y - oy) / sy, (sx + sy) / 2, text_->FillPaint(), text_->StrokePaint(), id));
            path = textPath_;
        } else {
            doc::Layer& layer = canvas_->ObjectLayer(d, "Text");
            layerIndex = d.CurrentIndex();
            float sx = 1, sy = 1, ox = 0, oy = 0;
            SvgUnitsOnImage(layer.markup, w, h, sx, sy, ox, oy);
            AppendSvgObject(layer.markup,
                TextDialog::Element(s, (at.x - ox) / sx, (at.y - oy) / sy, (sx + sy) / 2, text_->FillPaint(), text_->StrokePaint(),
                    UniqueSvgId(layer.markup, "Text")),
                path);
        }
        doc::Layer& layer = d.Layers()[size_t(layerIndex)];
        layer.selectedObject = path;
        // Gradients and patterns, as Vector Properties makes them: new text always takes the styles shown; edited
        // text only those changed (its own gradients stay as they are otherwise).
        using Kind = StylePalette::Kind;
        const auto& fill = text_->FillStyle();
        const auto& stroke = text_->StrokeStyle();
        const bool special = ((!editing || text_->FillChanged()) && (fill.kind == Kind::Gradient || fill.kind == Kind::Pattern)) ||
            ((!editing || text_->StrokeChanged()) && (stroke.kind == Kind::Gradient || stroke.kind == Kind::Pattern));
        if (special)
            vector_->SetPaints(d, layerIndex, path, stroke, fill);
        d.modified = true;
    } else if (s.createAs == 0 && editing) {
        // All the text deleted: the object goes.
        d.PushStructureUndo("Delete Text");
        doc::Layer& layer = d.Layers()[size_t(textLayer_)];
        ReplaceSvgElement(layer.markup, textPath_, "<g/>");
        layer.selectedObject.clear();
        d.modified = true;
    } else if (!empty) {
        // A selection in the text's shape, or the text as a floating selection.
        if (!vg_)
            return;
        if (!html_)
            html_ = std::make_unique<HtmlLayerRenderer>(vg_, *renderer_);
        const std::string fillPaint = s.createAs == 1 ? std::string("#ffffff") : text_->FillPaint();
        const std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)",
            TextDialog::Element(s, at.x, at.y, 1, fillPaint, "none", "text"));
        std::vector<doc::Rgba> px;
        std::string error;
        if (html_->RenderSvg(svg, d.Width(), d.Height(), px, error)) {
            std::vector<uint8_t> mask(px.size());
            for (size_t i = 0; i < px.size(); ++i)
                mask[i] = s.antialias ? px[i].a : (px[i].a >= 128 ? 255 : 0);
            if (s.createAs == 1) {
                d.PushSelectionUndo("Text Selection");
                d.SetSelection(std::move(mask));
            } else {
                d.PushCanvasUndo("Floating Text");
                if (d.FloatingIndex() >= 0)
                    d.Defloat();
                const int index = d.AddLayer("Floating Selection");
                doc::Layer& layer = d.Layers()[size_t(index)];
                for (size_t i = 0; i < px.size(); ++i)
                    if (!s.antialias)
                        px[i].a = mask[i];
                layer.px = std::move(px);
                layer.floating = true;
                d.SetSelection(std::move(mask));
                d.LayersChanged();
            }
            d.modified = true;
        }
    }
    text_->Cancel();
    textImage_ = nullptr;
}

void App::ShowVectorDialog(int layer, const std::string& path)
{
    doc::Document* d = ActiveDocument();
    if (!d || !vector_->Prepare(*d, layer, path))
        return;
    ShowDialog("dlg-vector");
}

void App::ShowPatternDialog(bool background)
{
    // Open images can be used as patterns too, as in PSP.
    std::vector<StylePalette::OpenImage> images;
    for (const auto& image : windows_->Images()) {
        auto pattern = std::make_shared<doc::PatternImage>();
        pattern->width = image->doc->Width();
        pattern->height = image->doc->Height();
        pattern->px = image->doc->Composite();
        images.push_back({image->name, std::move(pattern)});
    }
    styles_->PrepareDialog(background, std::move(images));
    ShowDialog("dlg-pattern");
}

void App::LoadSplashConf()
{
    const std::string dir = resourceDir_ + "/splash";
    std::ifstream in(dir + "/splash.conf");
    if (!in)
        return; // the built-in texts and image.jpg
    std::map<std::string, std::string> conf;
    for (std::string line; std::getline(in, line);) {
        const size_t a = line.find_first_not_of(" \t");
        if (a == std::string::npos || line[a] == ';' || line[a] == '#')
            continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        auto trim = [](std::string s) {
            const size_t b = s.find_first_not_of(" \t\r"), e = s.find_last_not_of(" \t\r");
            return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
        };
        conf[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    // Texts: escaped, \n as a line break.
    auto text = [](const std::string& value) {
        std::string out = Escape(value);
        for (size_t p; (p = out.find("\\n")) != std::string::npos;)
            out.replace(p, 2, "<br/>");
        return out;
    };
    static const std::pair<const char*, const char*> fields[] = {{"logo", "sp-logo"}, {"version", "sp-version"}, {"edition", "sp-edition"},
        {"registered", "sp-registered"}, {"brand", "sp-brand"}, {"brand_mark", "sp-brand-mark"}, {"product", "sp-product"},
        {"product_mark", "sp-product-mark"}, {"footer", "sp-footer"}};
    for (const auto& [key, id] : fields)
        if (const auto it = conf.find(key); it != conf.end())
            if (Rml::Element* el = doc_->GetElementById(id))
                el->SetInnerRML(text(it->second));
    if (Rml::Element* user = doc_->GetElementById("sp-user")) {
        const auto show = conf.find("show_user");
        const bool on = show == conf.end() || show->second == "true" || show->second == "1" || show->second == "yes";
        user->SetInnerRML(on ? Escape(platform::UserName()) : std::string());
    }
    if (const auto it = conf.find("image"); it != conf.end()) {
        const std::string& f = it->second;
        splashImageFile_ = f.empty() ? std::string() : f.front() == '/' ? f : dir + "/" + f;
    }
}

void App::ShowSplash()
{
    // As Help > About: stays until OK (or Esc / Enter).
    Execute("help.about");
}

// ---- HTML layers ----------------------------------------------------------------

void App::RenderHtmlLayers(NVGcontext* vg)
{
    vg_ = vg;
    if (TopDialog() == "dlg-gifanim")
        gifDialog_->Update();
    if (TopDialog() == "dlg-model3d") {
        if (!models_)
            models_ = std::make_unique<ModelRenderer>();
        modelDialog_->Update(*models_);
    }
    for (const auto& im : windows_->Images()) {
        doc::Document& d = *im->doc;
        for (doc::Layer& layer : d.Layers()) {
            if (layer.kind == doc::LayerKind::Raster || layer.kind == doc::LayerKind::Skin)
                continue; // skin layers are drawn by doc::RenderSkinLayer when they change
            // A vector object being dragged: the layer drawn once without it (the canvas draws it meanwhile).
            std::string dragBase, dragPath;
            const int layerIndex = int(&layer - d.Layers().data());
            const bool dragging = layer.kind == doc::LayerKind::Vector && canvas_->ObjectDragFor(&d, layerIndex, dragBase, dragPath);
            const std::string key = dragging ? std::format("{}x{}\ndrag {}\n{}", d.Width(), d.Height(), dragPath, dragBase)
                                             : std::format("{}x{}\n{}", d.Width(), d.Height(), layer.markup);
            if (layer.markupShown == key)
                continue;
            layer.markupShown = key;
            const std::string& source = dragging ? (dragBase = SvgWithoutObject(dragBase, dragPath)) : layer.markup;
            if (!html_)
                html_ = std::make_unique<HtmlLayerRenderer>(vg, *renderer_);
            std::vector<doc::Rgba> px;
            std::string error;
            const bool ok = layer.kind == doc::LayerKind::Html     ? html_->Render(layer.markup, d.Width(), d.Height(), px, error)
                          : layer.kind == doc::LayerKind::Shader ? html_->RenderShader(layer.markup, d.Width(), d.Height(), px, error)
                                                                 : html_->RenderSvg(source, d.Width(), d.Height(), px, error);
            if (!ok) {
                if (Rml::Element* status = doc_->GetElementById("html-status"))
                    status->SetInnerRML(Escape(error));
                continue;
            }
            (layer.maskSwapped ? layer.mask : layer.px) = std::move(px); // its colours, wherever they are
            if (Rml::Element* status = doc_->GetElementById("html-status"))
                status->SetInnerRML(Escape(std::format("{} - drawn at {} x {}", layer.name, d.Width(), d.Height())));
            d.Invalidate(d.Bounds());
            if (d.Paletted()) {
                const int current = d.CurrentIndex();
                for (int i = 0; i < d.LayerCount(); ++i)
                    if (&d.Layers()[size_t(i)] == &layer) {
                        d.SetCurrent(i);
                        d.SnapToPalette(d.Bounds());
                    }
                d.SetCurrent(current);
            }
        }
    }
}

void App::SyncHtmlEdit()
{
    auto* box = rmlui_dynamic_cast<Rml::ElementFormControlTextArea*>(doc_->GetElementById("html-text"));
    if (!box)
        return;
    doc::Document* d = ActiveDocument();
    doc::Layer* layer = d && d->Current().kind != doc::LayerKind::Raster && d->Current().kind != doc::LayerKind::Skin ? &d->Current() : nullptr;
    // The palette names what it edits: HTML, SVG or GLSL.
    if (Rml::Element* title = doc_->GetElementById("html-title")) {
        const char* text = !layer                                  ? "Editor"
                         : layer->kind == doc::LayerKind::Vector ? "Editor - SVG"
                         : layer->kind == doc::LayerKind::Shader ? "Editor - GLSL"
                                                                 : "Editor - HTML";
        if (title->GetInnerRML() != text)
            title->SetInnerRML(text);
    }
    // Syntax colours for what it edits.
    if (const char* syntax = !layer ? "" : layer->kind == doc::LayerKind::Shader ? "glsl" : "markup";
        box->GetAttribute<Rml::String>("syntax", "") != syntax)
        box->SetAttribute("syntax", syntax);
    const int index = d ? d->CurrentIndex() : -1;
    if (!layer) {
        // Nothing to edit.
        if (htmlDoc_ || htmlLayer_ != -1 || !box->HasAttribute("disabled")) {
            htmlDoc_ = nullptr;
            htmlLayer_ = -1;
            box->SetValue("");
            box->SetAttribute("disabled", "");
            if (Rml::Element* status = doc_->GetElementById("html-status"))
                status->SetInnerRML("Select an HTML, vector or shader layer (Layers &gt; New ... Layer).");
        }
        return;
    }
    if (d != htmlDoc_ || index != htmlLayer_) {
        // Another layer: show its markup.
        htmlDoc_ = d;
        htmlLayer_ = index;
        box->RemoveAttribute("disabled");
        box->SetValue(layer->markup);
        htmlSynced_ = htmlTyped_ = layer->markup;
        if (Rml::Element* status = doc_->GetElementById("html-status"))
            status->SetInnerRML(Escape(layer->name));
        return;
    }
    if (layer->markup != htmlSynced_) {
        // Changed from outside (undo, redo): the box follows.
        box->SetValue(layer->markup);
        htmlSynced_ = htmlTyped_ = layer->markup;
        return;
    }
    const std::string text = box->GetValue();
    if (text == htmlSynced_)
        return;
    if (text != htmlTyped_) {
        htmlTyped_ = text;
        htmlTypedAt_ = now_;
        return;
    }
    // A short pause in typing: the layer takes the markup (one undo step per pause).
    if (now_ - htmlTypedAt_ >= 0.35) {
        const doc::LayerKind kind = d->Current().kind;
        d->PushStructureUndo(kind == doc::LayerKind::Vector ? "Edit SVG" : kind == doc::LayerKind::Shader ? "Edit GLSL" : "Edit HTML");
        d->Current().markup = text;
        htmlSynced_ = text;
        d->modified = true;
        RefreshImageState();
    }
}

bool App::RefuseHtmlLayer()
{
    doc::Document* d = ActiveDocument();
    if (!d || d->Current().kind == doc::LayerKind::Raster)
        return false;
    const doc::LayerKind kind = d->Current().kind;
    SetStatus(kind == doc::LayerKind::Skin
            ? std::string("This is a skin layer: change it with the Skin Object tool, or use Layers > Convert to Raster Layer to paint on it.")
            : std::format("This is {} layer: change it in the Editor, or use Layers > Convert to Raster Layer to paint on it.",
                  kind == doc::LayerKind::Vector ? "a vector" : kind == doc::LayerKind::Shader ? "a shader" : "an HTML"));
    return true;
}

void App::FinishCapture(const std::vector<unsigned char>& rgba, int width, int height)
{
    captureRequested_ = false;
    if (width <= 0 || height <= 0 || rgba.size() < size_t(width) * height * 4)
        return;
    auto document = std::make_unique<doc::Document>(width, height, false, 0xFFFFFF);
    std::vector<doc::Rgba>& px = document->Current().px;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const unsigned char* s = &rgba[(size_t(height - 1 - y) * width + x) * 4];
            px[size_t(y) * width + x] = {s[0], s[1], s[2], 255};
        }
    document->Invalidate(document->Bounds());
    document->modified = true;
    windows_->CreateImage(std::move(document));
    SetStatus(std::format("Captured {} x {}", width, height));
    RefreshImageState();
}

// ---- full screen ------------------------------------------------------------

namespace {

// The monitor holding most of the window (the primary one when unsure).
GLFWmonitor* MonitorFor(GLFWwindow* window)
{
    int wx = 0, wy = 0, ww = 0, wh = 0;
    glfwGetWindowPos(window, &wx, &wy);
    glfwGetWindowSize(window, &ww, &wh);
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    GLFWmonitor* best = glfwGetPrimaryMonitor();
    int bestArea = 0;
    for (int i = 0; i < count; ++i) {
        int mx = 0, my = 0;
        glfwGetMonitorPos(monitors[i], &mx, &my);
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        if (!mode)
            continue;
        const int w = std::min(wx + ww, mx + mode->width) - std::max(wx, mx), h = std::min(wy + wh, my + mode->height) - std::max(wy, my);
        if (w > 0 && h > 0 && w * h > bestArea) {
            bestArea = w * h;
            best = monitors[i];
        }
    }
    return best;
}

} // namespace

void App::SetFullScreen(bool on)
{
    if (on == fullScreen_)
        return;
    if (on) {
        glfwGetWindowPos(window_, &windowedX_, &windowedY_);
        glfwGetWindowSize(window_, &windowedW_, &windowedH_);
        GLFWmonitor* monitor = MonitorFor(window_);
        const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
        if (!mode)
            return;
        glfwSetWindowMonitor(window_, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
    } else {
        glfwSetWindowMonitor(window_, nullptr, windowedX_, windowedY_, windowedW_, windowedH_, 0);
        // Some window managers (GNOME) count the title bar into that size: put the size and place right once
        // the window is back (Update).
        restoreFrames_ = 30;
    }
    fullScreen_ = on;
    menus_->SetChecked("view.fullscreen", on);
}

void App::StartPreview()
{
    WindowManager::Image* image = windows_->Active();
    if (!image || previewOn_)
        return;
    previewWasFull_ = fullScreen_;
    SetFullScreen(true);
    previewOn_ = true;
    previewDrag_ = false;
    const doc::Document& d = *image->doc;
    previewCenter_ = {d.Width() / 2.f, d.Height() / 2.f};
    // 1:1, or smaller to fit the screen.
    // The interface's size (the window's over the UI scale).
    const int sw = doc_->GetContext()->GetDimensions().x, sh = doc_->GetContext()->GetDimensions().y;
    const float fit = std::min(float(sw) / float(d.Width()), float(sh) / float(d.Height()));
    previewZoom_ = std::min(fit, WindowManager::LayoutZoom(1));
    if (Rml::Element* el = doc_->GetElementById("fullpreview"))
        el->SetClass("shown", true);
    ZoomPreview(previewZoom_, mouse_);
}

void App::EndPreview()
{
    previewOn_ = false;
    previewDrag_ = false;
    if (Rml::Element* el = doc_->GetElementById("fullpreview"))
        el->SetClass("shown", false);
    if (!previewWasFull_)
        SetFullScreen(false);
}

void App::ZoomPreview(float zoom, Rml::Vector2f around)
{
    // The image point under 'around' stays put.
    // The interface's size (the window's over the UI scale).
    const int sw = doc_->GetContext()->GetDimensions().x, sh = doc_->GetContext()->GetDimensions().y;
    const Rml::Vector2f middle{sw / 2.f, sh / 2.f};
    zoom = std::clamp(zoom, 0.01f, 32.f);
    const Rml::Vector2f under = previewCenter_ + (around - middle) / previewZoom_;
    previewZoom_ = zoom;
    previewCenter_ = under - (around - middle) / previewZoom_;
    if (Rml::Element* info = doc_->GetElementById("fp-info"))
        info->SetInnerRML(std::format("{:.0f}%  -  wheel or + / - to zoom, 1 for 1:1, 0 to fit, drag to pan, Esc to return",
            WindowManager::ShownZoom(zoom) * 100));
}

bool App::PreviewKey(int key, int mods)
{
    WindowManager::Image* image = windows_->Active();
    // The interface's size (the window's over the UI scale).
    const int sw = doc_->GetContext()->GetDimensions().x, sh = doc_->GetContext()->GetDimensions().y;
    const Rml::Vector2f middle{sw / 2.f, sh / 2.f};
    switch (key) {
    case GLFW_KEY_ESCAPE: EndPreview(); break;
    case GLFW_KEY_A:
        if ((mods & GLFW_MOD_SHIFT) && (mods & GLFW_MOD_CONTROL))
            EndPreview();
        break;
    case GLFW_KEY_EQUAL:
    case GLFW_KEY_KP_ADD: ZoomPreview(WindowManager::StepZoom(previewZoom_, 1), middle); break;
    case GLFW_KEY_MINUS:
    case GLFW_KEY_KP_SUBTRACT: ZoomPreview(WindowManager::StepZoom(previewZoom_, -1), middle); break;
    case GLFW_KEY_1:
    case GLFW_KEY_KP_1: ZoomPreview(WindowManager::LayoutZoom(1), middle); break;
    case GLFW_KEY_0:
    case GLFW_KEY_KP_0:
        if (image) {
            previewCenter_ = {image->doc->Width() / 2.f, image->doc->Height() / 2.f};
            ZoomPreview(std::min(float(sw) / float(image->doc->Width()), float(sh) / float(image->doc->Height())), middle);
        }
        break;
    default: break;
    }
    return true; // nothing else takes keys while previewing
}

void App::DrawPreview(NVGcontext* vg, const Rect& r)
{
    WindowManager::Image* image = windows_->Active();
    if (!image)
        return;
    const int texture = WindowManager::ShownZoom(previewZoom_) < 0.999f && image->smoothTexture >= 0 ? image->smoothTexture : image->texture;
    if (texture < 0)
        return;
    const doc::Document& d = *image->doc;
    const float w = d.Width() * previewZoom_, h = d.Height() * previewZoom_;
    const float x = std::round(r.x + r.w / 2 - previewCenter_.x * previewZoom_), y = std::round(r.y + r.h / 2 - previewCenter_.y * previewZoom_);
    // Transparent parts on the checkerboard, as in the image window.
    FillChecker(vg, x, y, w, h, 8, x, y);
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, x, y, w, h, 0, texture, 1));
    nvgFill(vg);
}

unsigned App::ImageColor(unsigned rgb)
{
    doc::Document* d = ActiveDocument();
    return d && d->Paletted() ? doc::SnapColor(d->colorMode, d->palette, doc::Rgba::FromRgb(rgb)).Rgb() : rgb;
}

void App::ShowColorDialog(bool background)
{
    // Greyscale and Palette images choose from their palette.
    if (doc::Document* d = ActiveDocument(); d && d->Paletted()) {
        pickBackground_ = background;
        palettes_->PreparePick(d->palette, background ? bg_ : fg_);
        ShowDialog("dlg-palpick");
        return;
    }
    colors_->Prepare("Color", background ? bg_ : fg_, [this, background](unsigned rgb) {
        (background ? bg_ : fg_) = rgb;
        RememberColor(rgb);
        UpdateColors();
    });
    ShowDialog("dlg-color");
}

void App::RememberColor(unsigned rgb)
{
    rgb &= 0xFFFFFF;
    recentColors_.erase(std::remove(recentColors_.begin(), recentColors_.end(), rgb), recentColors_.end());
    recentColors_.insert(recentColors_.begin(), rgb);
    if (recentColors_.size() > 10)
        recentColors_.resize(10);
}

void App::ShowRecentColors(bool background)
{
    recentBackground_ = background;
    for (size_t i = 0; i < 10; ++i)
        if (Rml::Element* swatch = doc_->GetElementById(std::format("rc-{}", i))) {
            const bool used = i < recentColors_.size();
            swatch->SetClass("rc-empty", !used);
            if (used) {
                swatch->SetAttribute("rgb", std::format("{:06x}", recentColors_[i]));
                swatch->SetProperty("background-color", Hex(recentColors_[i]));
            } else {
                swatch->RemoveAttribute("rgb");
                swatch->RemoveProperty("background-color");
            }
        }
    ShowDialog("dlg-recent");
    // Beside the pointer (as PSP's), inside the window.
    if (Rml::Element* dlg = doc_->GetElementById("dlg-recent")) {
        const Rml::Vector2i dim = context_->GetDimensions();
        const Rml::Vector2f s = Size(dlg);
        SetPx(dlg, "left", std::round(std::clamp(mouse_.x - s.x - 4, 0.f, std::max(0.f, float(dim.x) - s.x))));
        SetPx(dlg, "top", std::round(std::clamp(mouse_.y - 10, 0.f, std::max(0.f, float(dim.y) - s.y))));
    }
}

// ---- events ------------------------------------------------------------------

void App::OnMouseDown(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    // Node Edit: a press anywhere outside the image (and its menus) leaves no node chosen.
    if (canvas_->NodeEditing() && !ClosestClass(target, "menu") && !ClosestClass(target, "canvas"))
        canvas_->ClearNodeSelection();
    if (previewOn_) {
        previewDrag_ = true;
        previewDragFrom_ = mouse_;
        event.StopPropagation();
        return;
    }
    tipTarget_ = nullptr;
    if (tipShown_) {
        doc_->GetElementById("tooltip")->SetClass("shown", false);
        tipShown_ = false;
    }
    if (histogram_->OnMouseDown(target, mouse_)) {
        event.StopPropagation();
        return;
    }
    // The file dialog: a folder in the list right-clicked: Add to Favorites (the bookmark button itself: nothing).
    if (TopDialog() == "dlg-file" && event.GetParameter<int>("button", 0) == 1) {
        if (WithId(target, "fd-fav")) {
            event.StopPropagation();
            return;
        }
        if (const std::string folder = files_->FolderAt(target); !folder.empty()) {
            ShowFavoritesMenu(folder, true, mouse_.x, mouse_.y);
            event.StopPropagation();
            return;
        }
    }
    // A toolbar group's button right-clicked: its row of tools, as from its corner triangle.
    if (event.GetParameter<int>("button", 0) == 1)
        if (Rml::Element* btn = ClosestClass(target, "tool"); btn && btn->HasAttribute("group")) {
            const bool open = tools_->ToolFlyoutOpen();
            tools_->CloseToolFlyout();
            if (!open)
                tools_->OpenToolFlyout(btn);
            event.StopPropagation();
            return;
        }
    // Recent Colors: a colour chosen for the swatch it was opened from, as a solid colour.
    if (TopDialog() == "dlg-recent") {
        if (Rml::Element* swatch = ClosestClass(target, "rc-swatch"); swatch && swatch->HasAttribute("rgb")) {
            const unsigned rgb = unsigned(std::strtoul(Attr(swatch, "rgb").c_str(), nullptr, 16));
            CloseDialog();
            (recentBackground_ ? bg_ : fg_) = rgb;
            styles_->UseSolidColor(recentBackground_, true);
            RememberColor(rgb);
            UpdateColors();
            event.StopPropagation();
            return;
        }
    }
    // Right-clicking the foreground or background swatch: Recent Colors.
    if (event.GetParameter<int>("button", 0) == 1 && dialogs_.empty() && !ClosestClass(target, "arrow"))
        for (Rml::Element* e = target; e; e = e->GetParentNode())
            if (const std::string id = e->GetId(); id == "cp-fg-style" || id == "cp-fg-small" || id == "cp-bg-style" || id == "cp-bg-small") {
                ShowRecentColors(id == "cp-bg-style" || id == "cp-bg-small");
                event.StopPropagation();
                return;
            }
    // Color Palette: left click picks the foreground, right click the background.
    if (const int c = swatches_->ColorAt(target, mouse_); c >= 0) {
        (event.GetParameter<int>("button", 0) == 1 ? bg_ : fg_) = unsigned(c);
        RememberColor(unsigned(c));
        UpdateColors();
        event.StopPropagation();
        return;
    }
    if (TopDialog() == "dlg-color" && colors_->OnMouseDown(event, mouse_.x, mouse_.y)) {
        event.StopPropagation();
        return;
    }
    if (TopDialog() == "dlg-gradedit" && gradientEditor_->OnMouseDown(event, mouse_.x, mouse_.y)) {
        event.StopPropagation();
        return;
    }
    if ((dialogs_.empty() || TopDialog() == "dlg-pattern" || TopDialog() == "dlg-gradient" || TopDialog() == "dlg-texture" || TopDialog() == "dlg-vector" ||
            TopDialog() == "dlg-text") &&
        styles_->OnMouseDown(event, mouse_.x, mouse_.y)) {
        event.StopPropagation();
        return;
    }
    if (AdjustDialogs::Handles(TopDialog()) && adjust_->OnMouseDown(event, mouse_.x, mouse_.y)) {
        event.StopPropagation();
        return;
    }
    // The Skin Object tool's preview: its guides dragged.
    if (TopDialog() == "dlg-model3d" && modelDialog_->OnMouseDown(target, mouse_.x, mouse_.y, event.GetParameter<int>("button", 0) == 1)) {
        event.StopPropagation();
        return;
    }
    if (canvas_->SkinPreviewPress(target, mouse_)) {
        event.StopPropagation();
        return;
    }
    if (menus_->OnMouseDown(event) || tools_->OnMouseDown(event)) {
        event.StopPropagation();
        return;
    }
    // The Layer palette's presses keep propagating: RmlUi only counts a double click (Layer and Vector Properties) when the
    // press was not stopped.
    if (layers_->OnMouseDown(event, mouse_))
        return;
    if (windows_->OnMouseDown(event, mouse_) || ((!remote_ || !remote_->Stroking()) && canvas_->OnMouseDown(event, mouse_))) {
        event.StopPropagation();
        return;
    }
    // Colour field: left click picks the foreground, right click the background.
    if (target->GetId() == "cp-field-inner" && ActiveDocument() && ActiveDocument()->Paletted()) {
        if (const int i = palettes_->FieldCell(target, mouse_.x, mouse_.y); i >= 0) {
            (event.GetParameter<int>("button", 0) == 1 ? bg_ : fg_) = ActiveDocument()->palette[size_t(i)].Rgb();
            UpdateColors();
        }
    } else if (target->GetId() == "cp-field-inner") {
        const Rml::Vector2f p = Pos(target), s = Size(target);
        unsigned char rgb[3];
        HslFieldColor((mouse_.x - p.x) / std::max(1.f, s.x - 1), (mouse_.y - p.y) / std::max(1.f, s.y), rgb);
        const unsigned c = unsigned(rgb[0]) << 16 | unsigned(rgb[1]) << 8 | rgb[2];
        (event.GetParameter<int>("button", 0) == 1 ? bg_ : fg_) = c;
        RememberColor(c);
        UpdateColors();
    }
}

void App::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (menus_->OnClick(event)) {
        event.StopPropagation();
        return;
    }
    if ((TopDialog() == "dlg-palpick" || TopDialog() == "dlg-paledit") && palettes_->OnClick(event, mouse_.x, mouse_.y)) {
        event.StopPropagation();
        return;
    }
    if (TopDialog() == "dlg-gradedit" && gradientEditor_->OnClick(event)) {
        event.StopPropagation();
        return;
    }
    // Dialog tabs: <tab page="id"> shows that page and hides its sibling pages.
    if (target->GetTagName() == "tab" && target->HasAttribute("page") && !target->HasAttribute("disabled")) {
        for (int i = 0; i < target->GetParentNode()->GetNumChildren(); ++i) {
            Rml::Element* tab = target->GetParentNode()->GetChild(i);
            if (!tab->HasAttribute("page"))
                continue;
            tab->SetClass("sel", tab == target);
            if (Rml::Element* page = doc_->GetElementById(Attr(tab, "page")))
                page->SetProperty("display", tab == target ? "block" : "none");
        }
        event.StopPropagation();
        return;
    }
    // A check box or radio button's label clicks it.
    if (Rml::Element* row = ClosestClass(target, "checkrow"); row && target->GetTagName() != "input" && !row->IsClassSet("off") &&
        !row->IsClassSet("disabled")) {
        if (Rml::Element* input = row->QuerySelector("input"); input && !input->HasAttribute("disabled")) {
            input->Click();
            event.StopPropagation();
            return;
        }
    }
    if ((dialogs_.empty() || TopDialog() == "dlg-pattern" || TopDialog() == "dlg-gradient" || TopDialog() == "dlg-texture" || TopDialog() == "dlg-vector" ||
            TopDialog() == "dlg-text") &&
        styles_->OnClick(event)) {
        event.StopPropagation();
        return;
    }
    if (tools_->OnClick(event)) {
        event.StopPropagation();
        if (TopDialog() == "dlg-new")
            UpdateNewImageMemory();
        return;
    }
    if (TopDialog() == "dlg-color" && colors_->OnClick(event)) {
        event.StopPropagation();
        return;
    }
    // Effect dialogs' colour boxes (Cutout's shadow and interior).
    if (AdjustDialogs::Handles(TopDialog()) && adjust_->IsColorBox(target->GetId())) {
        const std::string id = target->GetId();
        colors_->Prepare("Color", adjust_->BoxColor(id), [this, id](unsigned rgb) { adjust_->SetBoxColor(id, rgb); });
        ShowDialog("dlg-color");
        event.StopPropagation();
        return;
    }
    // Export GIF Animation's background colour.
    if (TopDialog() == "dlg-gifanim" && target->GetId() == "ga-bg") {
        colors_->Prepare("Color", gifDialog_->Background(), [this](unsigned rgb) { gifDialog_->SetBackground(rgb); });
        ShowDialog("dlg-color");
        event.StopPropagation();
        return;
    }
    // Drop Shadow's colour box.
    if (TopDialog() == "dlg-fx-shadow" && target->GetId() == "sh-color") {
        colors_->Prepare("Color", adjust_->ShadowColor(), [this](unsigned rgb) { adjust_->SetShadowColor(rgb); });
        ShowDialog("dlg-color");
        event.StopPropagation();
        return;
    }
    // Color Scheme: a colour slot opens the Color dialog; rows and the preview choose an item.
    if (TopDialog() == "dlg-colorscheme") {
        if (const std::string key = colorScheme_->OnClick(target, mouse_); !key.empty()) {
            colors_->Prepare("Color", colorScheme_->Edited().Get(key), [this, key](unsigned rgb) { colorScheme_->SetColor(key, rgb); });
            ShowDialog("dlg-color");
            event.StopPropagation();
            return;
        }
    }
    // Transparency Preferences: its colour boxes (a colour chosen there makes the scheme Custom), and the stripes'.
    if (const std::string box = target->GetId();
        TopDialog() == "dlg-prefs" && (box == "pr-color1" || box == "pr-color2" || box == "pr-stripe1" || box == "pr-stripe2")) {
        unsigned* edit = box == "pr-color1" ? &prefsLight_ : box == "pr-color2" ? &prefsDark_ : box == "pr-stripe1" ? &prefsStripe1_ : &prefsStripe2_;
        colors_->Prepare("Color", *edit, [this, edit](unsigned rgb) {
            *edit = rgb & 0xFFFFFF;
            ShowPrefsColors();
        });
        ShowDialog("dlg-color");
        event.StopPropagation();
        return;
    }
    // Grid and Guide Properties, Guide Properties: the colour boxes open the Color dialog.
    if (TopDialog() == "dlg-grid" || TopDialog() == "dlg-guide") {
        const std::string id = target->GetId();
        unsigned* edit = id == "gg-gridcolor" ? &gridColorEdit_ : id == "gg-guidecolor" ? &guideColorEdit_ : id == "gp-color" ? &guidePropColor_ : nullptr;
        if (edit) {
            colors_->Prepare("Color", *edit, [this, edit, id](unsigned rgb) {
                *edit = rgb;
                if (Rml::Element* swatch = doc_->GetElementById(id))
                    swatch->SetProperty("background-color", std::format("#{:06x}", rgb & 0xFFFFFF));
            });
            ShowDialog("dlg-color");
            event.StopPropagation();
            return;
        }
    }
    if (TopDialog() == "dlg-text" && text_->OnClick(event)) {
        event.StopPropagation();
        return;
    }
    // Vector Properties and Text Entry: their Stroke and Fill swatches edit their colour, gradient or pattern.
    if ((TopDialog() == "dlg-vector" || TopDialog() == "dlg-text") && !ClosestClass(target, "arrow"))
        for (Rml::Element* e = target; e; e = e->GetParentNode())
            if (e->GetId() == "vp-stroke" || e->GetId() == "vp-fill" || e->GetId() == "te-stroke" || e->GetId() == "te-fill") {
                const bool fill = e->GetId() == "vp-fill" || e->GetId() == "te-fill";
                StylePalette::Style& s = styles_->VectorStyle(fill);
                if (s.kind == StylePalette::Kind::Pattern) {
                    ShowPatternDialog(fill);
                } else if (s.kind == StylePalette::Kind::Gradient) {
                    ShowGradientDialog(fill);
                } else if (s.kind == StylePalette::Kind::Color) {
                    colors_->Prepare("Color", s.color, [this, fill](unsigned rgb) { styles_->VectorStyle(fill).color = rgb; });
                    ShowDialog("dlg-color");
                }
                event.StopPropagation();
                return;
            }
    // Clicking the colour swatches (not their style arrows) opens the Color dialog.
    if (dialogs_.empty() && !ClosestClass(target, "arrow")) {
        for (Rml::Element* e = target; e; e = e->GetParentNode()) {
            const std::string id = e->GetId();
            if (id == "cp-fgtex-style" || id == "cp-bgtex-style") {
                // A Textures swatch edits its texture; the null texture has nothing to edit.
                const bool background = id == "cp-bgtex-style";
                if (styles_->GetTexture(background).on)
                    ShowTextureDialog(background);
                event.StopPropagation();
                return;
            }
            if (id == "cp-fg-style" || id == "cp-fg-small" || id == "cp-bg-style" || id == "cp-bg-small") {
                // The Styles swatches edit their style (colour or pattern); the small swatches always the colour.
                const bool background = id == "cp-bg-style" || id == "cp-bg-small";
                const auto kind = styles_->Get(background).kind;
                if (id.ends_with("-style") && kind == StylePalette::Kind::Pattern)
                    ShowPatternDialog(background);
                else if (id.ends_with("-style") && kind == StylePalette::Kind::Gradient)
                    ShowGradientDialog(background);
                else if (!id.ends_with("-style") || kind == StylePalette::Kind::Color)
                    ShowColorDialog(background);
                event.StopPropagation();
                return;
            }
        }
    }
    // The file dialog's bookmark button: the favourite folders.
    if (TopDialog() == "dlg-file")
        if (Rml::Element* fav = WithId(target, "fd-fav")) {
            const Rml::Vector2f at = fav->GetAbsoluteOffset(Rml::BoxArea::Border);
            ShowFavoritesMenu("", false, at.x, at.y + fav->GetBox().GetSize(Rml::BoxArea::Border).y);
            event.StopPropagation();
            return;
        }
    if (TopDialog() == "dlg-file" && files_->OnClick(event)) {
        event.StopPropagation();
        return;
    }
    // Tool groups: a tool chosen from the row, the row opened from a button's corner triangle (or closed again).
    if (tools_->ToolFlyoutOpen()) {
        if (Rml::Element* fly = ClosestClass(target, "tool-fly")) {
            tools_->CloseToolFlyout();
            tools_->Select(Attr(fly, "tool"));
            canvas_->ToolChanged();
            return;
        }
        tools_->CloseToolFlyout();
        if (ClosestClass(target, "tool-arrow"))
            return;
    }
    if (Rml::Element* arrow = ClosestClass(target, "tool-arrow")) {
        tools_->OpenToolFlyout(ClosestClass(arrow, "tool"));
        return;
    }
    if (Rml::Element* toolBtn = ClosestClass(target, "tool")) {
        tools_->Select(Attr(toolBtn, "tool"));
        canvas_->ToolChanged();
        return;
    }
    if (Rml::Element* cmdEl = Closest(target, "cmd")) {
        if (cmdEl->HasAttribute("disabled"))
            return;
        Execute(Attr(cmdEl, "cmd"), cmdEl);
        event.StopPropagation();
    }
}

void App::OnDoubleClick(Rml::Event& event)
{
    if (windows_->OnDoubleClick(event) || layers_->OnDoubleClick(event) || canvas_->OnDoubleClick(event, mouse_)) {
        event.StopPropagation();
        return;
    }
    // Palette grids: double click picks (Select Color) or edits the entry in the Color dialog (Edit Palette).
    if (const std::string top = TopDialog(); (top == "dlg-palpick" || top == "dlg-paledit") && event.GetTargetElement()->GetId().ends_with("-grid")) {
        if (top == "dlg-palpick") {
            Execute("dialog.ok");
        } else if (const int i = palettes_->GridCell(event.GetTargetElement(), mouse_.x, mouse_.y); i >= 0) {
            colors_->Prepare("Color", palettes_->Entry(i), [this, i](unsigned rgb) { palettes_->SetEntry(i, rgb); });
            ShowDialog("dlg-color");
        }
        event.StopPropagation();
        return;
    }
    if (TopDialog() == "dlg-file") {
        if (!files_->OnDoubleClick(event) && ClosestClass(event.GetTargetElement(), "fd-row"))
            Execute("dialog.ok"); // double click on a file opens it
        event.StopPropagation();
    }
}

void App::OnMouseMove(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (target && target->GetId() == "cp-field-inner") {
        UpdateColorReadout(target, mouse_);
        return;
    }
    if (const std::string swatch = swatches_->Hover(target, mouse_); !swatch.empty()) {
        if (!menus_->IsOpen())
            SetStatus(swatch);
        return;
    }
    int x = 0, y = 0;
    if (auto px = canvas_->PixelAt(mouse_, &x, &y)) {
        ShowPixelReadout(&*px);
        if (!menus_->IsOpen())
            SetStatus(std::format("({}, {})  R: {}  G: {}  B: {}  A: {}", x, y, px->r, px->g, px->b, px->a));
    } else {
        ShowPixelReadout(nullptr);
    }
}

void App::OnMouseOver(Rml::Event& event)
{
    if (menus_->OnMouseOver(event))
        return;
    Rml::Element* target = event.GetTargetElement();
    if (!menus_->IsOpen()) {
        Rml::Element* s = Closest(target, "status");
        SetStatus(s ? Attr(s, "status") : std::string());
    }
    Rml::Element* tip = Closest(target, "tip");
    if (tip != tipTarget_) {
        tipTarget_ = tip;
        tipSince_ = now_;
        if (tipShown_) {
            doc_->GetElementById("tooltip")->SetClass("shown", false);
            tipShown_ = false;
            // Moving between toolbar buttons keeps tooltips coming without the delay.
            tipSince_ = now_ - TooltipDelay() + 0.05;
        }
    }
}

void App::OnChange(Rml::Event& event)
{
    if (TopDialog() == "dlg-file" && files_->OnChange(event))
        return;
    if (TopDialog() == "dlg-color" && colors_->OnChange(event))
        return;
    if ((TopDialog() == "dlg-pattern" || TopDialog() == "dlg-gradient") && styles_->OnChange(event))
        return;
    Rml::Element* target = event.GetTargetElement();
    if (swatches_->OnChange(target))
        return;
    if (TopDialog() == "dlg-colorscheme" && colorScheme_->OnChange(target))
        return;
    if (TopDialog() == "dlg-mergewith" && target->GetId() == "mw-op") {
        SyncMergeWithInfo();
        return;
    }
    if (TopDialog() == "dlg-depth2" && target->GetAttribute<Rml::String>("name", "") == "dd2-method") {
        SyncDepth2Dialog();
        return;
    }
    if (TopDialog() == "dlg-depthx" && target->GetId().starts_with("dx-")) {
        SyncXColorsDialog();
        return;
    }
    if (TopDialog() == "dlg-depthn" && target->GetId().starts_with("dn-")) {
        SyncDepthDialog();
        return;
    }
    if (target->GetId() == "opt-deformtype") {
        canvas_->RedrawDeform(); // the preview in the new Resize type
        return;
    }
    if (target->GetId() == "pr-scheme") {
        // A scheme: its colours (Custom keeps the colours there are).
        static const std::map<std::string, std::pair<unsigned, unsigned>> schemes{{"none", {0xFFFFFF, 0xFFFFFF}},
            {"light", {0xFFFFFF, 0xE0E0E0}}, {"medium", {0xFFFFFF, 0xC0C0C0}}, {"dark", {0xFFFFFF, 0x666666}},
            {"red", {0xFFFFFF, 0xFF9090}}, {"green", {0xFFFFFF, 0x90E090}}, {"blue", {0xFFFFFF, 0x9090FF}}};
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target))
            if (const auto it = schemes.find(sel->GetValue()); it != schemes.end()) {
                prefsLight_ = it->second.first;
                prefsDark_ = it->second.second;
                ShowPrefsColors();
            }
        return;
    }
    if (target->GetId() == "gg-units") {
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target))
            ShowGridUnits(std::clamp(std::atoi(sel->GetValue().c_str()), 0, 3));
        return;
    }
    if (target->GetId() == "opt-zoom") {
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target)) {
            const float z = std::strtof(sel->GetValue().c_str(), nullptr);
            if (z > 0)
                canvas_->SetZoom(z);
        }
        return;
    }
    if (target->GetId() == "new-preset") {
        // A size from the list: its units ("mm:210x297"; pixels without), then Width and Height.
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target)) {
            const std::string value = sel->GetValue();
            const auto colon = value.find(':');
            double w = 0, h = 0;
            if (std::sscanf(value.c_str() + (colon == std::string::npos ? 0 : colon + 1), "%lfx%lf", &w, &h) == 2) {
                SetNewImageUnits(colon == std::string::npos ? "px" : value.substr(0, colon));
                ToolOptions::SetNumEditNumber(doc_->GetElementById("new-width"), w);
                ToolOptions::SetNumEditNumber(doc_->GetElementById("new-height"), h);
                UpdateNewImageMemory();
            }
        }
        return;
    }
    if (target->GetId() == "new-units") {
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target); sel && sel->GetValue() != newUnits_) {
            SetNewImageUnits(sel->GetValue());
            UpdateNewImageMemory();
        }
        return;
    }
    if (target->GetId() == "new-resunit") {
        // The same resolution in the other unit.
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target); sel && sel->GetValue() != newResUnit_) {
            Rml::Element* res = doc_->GetElementById("new-res");
            const double v = ToolOptions::NumEditNumber(res);
            newResUnit_ = sel->GetValue();
            ToolOptions::SetNumEditNumber(res, newResUnit_ == "ppcm" ? v / 2.54 : v * 2.54);
            UpdateNewImageMemory();
        }
        return;
    }
    if (tools_->OnChange(event) && TopDialog() == "dlg-new")
        UpdateNewImageMemory();
}

void App::ProcessEvent(Rml::Event& event)
{
    switch (event.GetId()) {
    case Rml::EventId::Mousedown: OnMouseDown(event); break;
    case Rml::EventId::Click: OnClick(event); break;
    case Rml::EventId::Dblclick: OnDoubleClick(event); break;
    case Rml::EventId::Mousemove: OnMouseMove(event); break;
    case Rml::EventId::Mouseover: OnMouseOver(event); break;
    case Rml::EventId::Change: OnChange(event); break;
    default: break;
    }
}

void App::OnRawMouseMove(float x, float y)
{
    mouse_ = {x, y};
    if (previewOn_) {
        // Dragging pans the preview.
        if (previewDrag_) {
            previewCenter_ -= (mouse_ - previewDragFrom_) / previewZoom_;
            previewDragFrom_ = mouse_;
        }
        return;
    }
    windows_->OnMouseMove(mouse_);
    tools_->OnMouseMove(x);
    if (!remote_ || !remote_->Stroking()) // a remote stroke has the canvas
        canvas_->OnMouseMove(mouse_);
    layers_->OnMouseMove(mouse_);
    histogram_->OnMouseMove(mouse_);
    colors_->OnMouseMove(x, y);
    styles_->OnMouseMove(x, y);
    adjust_->OnMouseMove(x, y);
    gradientEditor_->OnMouseMove(x, y);
    modelDialog_->OnMouseMove(x, y);
}

bool App::OnWheel(double steps)
{
    if (previewOn_) {
        wheel_ += steps;
        if (const int whole = int(wheel_); whole != 0) {
            wheel_ -= whole;
            ZoomPreview(WindowManager::StepZoom(previewZoom_, whole), mouse_);
        }
        return true;
    }
    // An effect dialog's preview: the wheel zooms its view.
    if (Rml::Element* hover = context_->GetHoverElement();
        !dialogs_.empty() && AdjustDialogs::Handles(TopDialog()) && hover && hover->IsClassSet("adj-preview")) {
        wheel_ += steps;
        const int whole = int(wheel_);
        wheel_ -= whole;
        adjust_->ZoomView(whole);
        return true;
    }
    if (!dialogs_.empty() || menus_->IsOpen() || canvas_->Busy())
        return false;
    WindowManager::Image* image = windows_->FindByElement(context_->GetHoverElement());
    if (!image || image->minimized)
        return false;
    wheel_ += steps;
    const int whole = int(wheel_); // towards zero
    if (whole == 0)
        return true;
    wheel_ -= whole;
    if (windows_->Active() != image)
        windows_->Activate(image);
    // Zoom around the mouse when it is over the image area, else around the view centre.
    Rml::Element* viewport = windows_->Viewport(image);
    const bool overView = viewport && Contains(viewport, mouse_);
    windows_->SetZoom(image, WindowManager::StepZoom(image->zoom, whole), overView ? &mouse_ : nullptr);
    return true;
}

void App::OnRawMouseUp()
{
    previewDrag_ = false;
    windows_->OnMouseUp();
    tools_->OnMouseUp();
    if (!remote_ || !remote_->Stroking())
        canvas_->OnMouseUp();
    layers_->OnMouseUp();
    histogram_->OnMouseUp();
    colors_->OnMouseUp();
    styles_->OnMouseUp();
    adjust_->OnMouseUp();
    gradientEditor_->OnMouseUp();
    modelDialog_->OnMouseUp();
}

void App::UpdateTooltip(double now)
{
    Rml::Element* tooltip = doc_->GetElementById("tooltip");
    if (!tipTarget_ || menus_->IsOpen() || windows_->Dragging() || canvas_->Busy()) {
        if (tipShown_) {
            tooltip->SetClass("shown", false);
            tipShown_ = false;
        }
        return;
    }
    if (!tipShown_ && now - tipSince_ > TooltipDelay() && now - tipSince_ < TooltipDuration()) {
        tooltip->SetInnerRML(Escape(Attr(tipTarget_, "tip")));
        SetPx(tooltip, "left", mouse_.x);
        SetPx(tooltip, "top", mouse_.y + 20);
        tooltip->SetClass("shown", true);
        doc_->UpdateDocument();
        // Keep it inside the window.
        const Rml::Vector2i dim = context_->GetDimensions();
        const Rml::Vector2f s = Size(tooltip);
        if (mouse_.x + s.x > float(dim.x))
            SetPx(tooltip, "left", float(dim.x) - s.x - 1);
        if (mouse_.y + 20 + s.y > float(dim.y))
            SetPx(tooltip, "top", mouse_.y - s.y - 4);
        tipShown_ = true;
    } else if (tipShown_ && now - tipSince_ > TooltipDuration()) {
        tooltip->SetClass("shown", false);
        tipShown_ = false;
    }
}

double App::FrameDue(double now, double lastFrame) const
{
    if (refreshPending_ || restoreFrames_ > 0 || (remote_ && remote_->Busy()))
        return 0;
    double due = canvas_->FrameDue(now, lastFrame);
    // Export GIF Animation's preview plays.
    if (TopDialog() == "dlg-gifanim")
        due = std::min(due, gifDialog_->FrameDue(now));
    // The tooltip shows after its delay and goes after its time.
    // (Past those times, nothing is waited for.)
    if (const double at = tipSince_ + (tipShown_ ? TooltipDuration() : TooltipDelay()); tipTarget_ && at > now)
        due = std::min(due, at - now);
    return due;
}

void App::EnableRemote(std::function<void(const std::string& line)> send)
{
    remote_ = std::make_unique<RemoteControl>(*this, std::move(send));
}

void App::RemoteRequest(const std::string& line)
{
    if (remote_)
        remote_->Request(line);
}

void App::Update(double now)
{
    now_ = now;
    if (remote_)
        remote_->Update();
    // The app title names the active image; a maximized one gives its whole caption, in brackets, and its
    // icon and buttons to the menu bar.
    {
        WindowManager::Image* active = windows_->Active();
        const bool maximized = active && active->maximized && !active->minimized;
        const std::string title = !active ? "Pictur" : maximized ? std::format("Pictur - [{}]", active->Title()) : std::format("Pictur - {}", active->name);
        if (title != windowTitle_) {
            windowTitle_ = title;
            glfwSetWindowTitle(window_, title.c_str());
        }
        if (Rml::Element* bar = doc_->GetElementById("menubar"); bar && bar->IsClassSet("doc-max") != maximized)
            bar->SetClass("doc-max", maximized);
    }
    if (restoreFrames_ > 0 && !fullScreen_) {
        --restoreFrames_;
        int x = 0, y = 0, w = 0, h = 0;
        glfwGetWindowPos(window_, &x, &y);
        glfwGetWindowSize(window_, &w, &h);
        if (w != windowedW_ || h != windowedH_)
            glfwSetWindowSize(window_, windowedW_, windowedH_);
        if ((x != windowedX_ || y != windowedY_) && (windowedX_ || windowedY_))
            glfwSetWindowPos(window_, windowedX_, windowedY_);
    }
    if (refreshPending_) {
        refreshPending_ = false;
        RefreshImageState();
    }
    layers_->Update();
    // A number box just focused: all its text selected (once the click is over, which puts the caret).
    if (Rml::Element* focus = context_->GetFocusElement(); focus != lastFocus_) {
        lastFocus_ = focus;
        selectOnFocus_ = focus && focus->GetTagName() == "input" && ClosestClass(focus, "numedit") ? focus : nullptr;
    }
    if (selectOnFocus_ && selectOnFocus_ == lastFocus_ && glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT) != GLFW_PRESS) {
        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(selectOnFocus_))
            input->SetSelectionRange(0, int(input->GetValue().size()));
        selectOnFocus_ = nullptr;
    }
    swatches_->Update();
    histogram_->Update(ActiveDocument(), now);
    // Edit Text is there for a selected text object.
    if (Rml::Element* b = doc_->GetElementById("opt-edittext")) {
        const bool text = !SelectedTextObject().empty();
        if (b->HasAttribute("disabled") == text) {
            if (text)
                b->RemoveAttribute("disabled");
            else
                b->SetAttribute("disabled", "");
        }
    }
    // Node Edit ends with Esc, another object or tool: the button follows.
    if (Rml::Element* b = doc_->GetElementById("opt-nodeedit"); b && b->IsClassSet("on") != canvas_->NodeEditing())
        b->SetClass("on", canvas_->NodeEditing());
    if (TopDialog() == "dlg-color")
        colors_->Update();
    if (TopDialog() == "dlg-pattern" || TopDialog() == "dlg-gradient" || TopDialog() == "dlg-texture")
        styles_->Update();
    if (TopDialog() == "dlg-vector")
        vector_->Update();
    UpdateTextPreview();
    if (ImageDialogs::Handles(TopDialog()))
        imageDialogs_->Update(TopDialog());
    if (AdjustDialogs::Handles(TopDialog()))
        adjust_->Update(TopDialog());
    if (TopDialog() == "dlg-palpick" || TopDialog() == "dlg-paledit")
        palettes_->Update(TopDialog());
    if (TopDialog() == "dlg-gradedit")
        gradientEditor_->Update();
    SyncHtmlEdit();
    if (TopDialog() == "dlg-tube") {
        // Cell size follows the arrangement being edited.
        const doc::Tube* t = GetTube(tubeDialogName_);
        auto value = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el ? std::max(1, ToolOptions::NumEditValue(el)) : 1; };
        auto set = [&](const char* id, int v) {
            if (Rml::Element* el = doc_->GetElementById(id); el && el->GetInnerRML() != std::to_string(v))
                el->SetInnerRML(std::to_string(v));
        };
        set("tb-cellw", t->sheet.width / value("tb-across"));
        set("tb-cellh", t->sheet.height / value("tb-down"));
    }
    menus_->Update(now);
    windows_->Update(now, mouse_);
    canvas_->Update(now);
    UpdateTooltip(now);
    doc_->SetClass("alt-keys", altDown_ || menus_->InKeyboardMode());
}

bool App::OnKey(int key, int action, int mods)
{
    const bool press = action == GLFW_PRESS || action == GLFW_REPEAT;
    const bool isAlt = key == GLFW_KEY_LEFT_ALT || key == GLFW_KEY_RIGHT_ALT;

    if (isAlt) {
        if (action == GLFW_PRESS) {
            altDown_ = true;
            altUsed_ = false;
        } else if (action == GLFW_RELEASE) {
            if (altDown_ && !altUsed_ && dialogs_.empty())
                menus_->EnterKeyboardMode();
            altDown_ = false;
        }
        return true;
    }
    // Letting go of I puts the colours back (see below).
    if (key == GLFW_KEY_I && action == GLFW_RELEASE && negativeHeld_) {
        negativeHeld_ = false;
        fg_ = heldColors_[0];
        bg_ = heldColors_[1];
        UpdateColors();
        return true;
    }
    if (!press)
        return false;
    if (altDown_)
        altUsed_ = true;
    if (previewOn_)
        return PreviewKey(key, mods);

    if (!dialogs_.empty()) {
        const std::string top = TopDialog();
        Rml::Element* focus = context_->GetFocusElement();
        // An open drop-down list handles its own keys.
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(focus); sel && sel->IsSelectBoxVisible())
            return false;
        if (key == GLFW_KEY_ESCAPE) {
            Execute(top == "dlg-msg" ? "msg.cancel" : "dialog.cancel");
            return true;
        }
        if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) {
            // In a text box (Text Entry) Enter starts a new line.
            if (Rml::Element* focus = context_->GetFocusElement(); focus && focus->GetTagName() == "textarea")
                return false;
            Execute(top == "dlg-msg" ? "msg.0" : "dialog.ok");
            return true;
        }
        if (top == "dlg-file") {
            const bool textFocused = focus && focus->GetTagName() == "input";
            return files_->OnKey(key, textFocused);
        }
        return false;
    }

    if (menus_->IsOpen() || menus_->InKeyboardMode())
        return menus_->OnKey(key, mods);
    // Esc leaves Full Screen Edit.
    if (key == GLFW_KEY_ESCAPE && fullScreen_) {
        SetFullScreen(false);
        return true;
    }

    if (key == GLFW_KEY_F10) {
        menus_->EnterKeyboardMode();
        return true;
    }
    if ((mods & GLFW_MOD_ALT) && !(mods & GLFW_MOD_CONTROL) && key >= GLFW_KEY_A && key <= GLFW_KEY_Z)
        return menus_->OpenByMnemonic(char('a' + (key - GLFW_KEY_A)));

    // An object's name being typed in the Layer palette: Enter keeps it, Esc does not.
    if (layers_->Renaming() && (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER || key == GLFW_KEY_ESCAPE)) {
        layers_->RenameKey(key != GLFW_KEY_ESCAPE);
        RefreshImageState();
        return true;
    }
    // Text fields keep their own keys.
    if (Rml::Element* focus = context_->GetFocusElement();
        focus && (focus->GetTagName() == "input" || focus->GetTagName() == "textarea") && !(mods & GLFW_MOD_CONTROL) && key < GLFW_KEY_F1)
        return false;
    // In the Editor box Ctrl+A/C/V/X/Z are the text's own.
    if (Rml::Element* focus = context_->GetFocusElement(); focus && focus->GetTagName() == "textarea" && (mods & GLFW_MOD_CONTROL) &&
        (key == GLFW_KEY_A || key == GLFW_KEY_C || key == GLFW_KEY_V || key == GLFW_KEY_X || key == GLFW_KEY_Z || key == GLFW_KEY_Y))
        return false;

    // Holding I turns the foreground and background colours into their negatives until it is let go.
    if (key == GLFW_KEY_I && !(mods & (GLFW_MOD_CONTROL | GLFW_MOD_SHIFT | GLFW_MOD_ALT))) {
        if (action == GLFW_PRESS && !negativeHeld_) {
            negativeHeld_ = true;
            heldColors_ = {fg_, bg_};
            fg_ = ~fg_ & 0xFFFFFF;
            bg_ = ~bg_ & 0xFFFFFF;
            UpdateColors();
        }
        return true;
    }
    // Accelerators, as in PSP.
    const bool ctrl = mods & GLFW_MOD_CONTROL, shift = mods & GLFW_MOD_SHIFT, alt = mods & GLFW_MOD_ALT;
    const bool image = windows_->Active() != nullptr;
    struct Accel {
        bool ctrl, shift, alt;
        int key;
        const char* cmd;
        bool needsImage;
    };
    // Node Edit has its own keys, as in PSP (Ctrl+S makes a node symmetric there).
    if (image && canvas_->NodeEditing() && dialogs_.empty())
        if (const char* cmd = CanvasController::NodeKeyCommand(key, ctrl, shift, alt)) {
            Execute(cmd);
            return true;
        }
    static const Accel accels[] = {
        {true, false, false, GLFW_KEY_N, "file.new", false},
        {true, false, false, GLFW_KEY_O, "file.open", false},
        {true, false, false, GLFW_KEY_S, "file.save", true},
        {false, false, false, GLFW_KEY_F12, "file.saveas", true},
        {true, false, false, GLFW_KEY_F12, "file.savecopy", true},
        {true, false, false, GLFW_KEY_F4, "file.close", true},
        {true, false, false, GLFW_KEY_Z, "edit.undo", true},
        {true, false, true, GLFW_KEY_Z, "edit.redo", true},
        {true, false, false, GLFW_KEY_Y, "edit.redo", true},
        {false, false, false, GLFW_KEY_DELETE, "edit.clear", true},
        {true, false, false, GLFW_KEY_A, "sel.all", true},
        {false, true, false, GLFW_KEY_A, "view.fullscreen", true},
        {true, true, false, GLFW_KEY_A, "view.fullpreview", true},
        {true, false, false, GLFW_KEY_D, "sel.none", true},
        {true, true, false, GLFW_KEY_I, "sel.invert", true},
        {true, true, false, GLFW_KEY_M, "sel.hide", true},
        {true, true, false, GLFW_KEY_P, "sel.promote", true},
        {true, false, false, GLFW_KEY_F, "sel.float", true},
        {true, true, false, GLFW_KEY_F, "sel.defloat", true},
        {true, false, false, GLFW_KEY_X, "edit.cut", true},
        {true, false, false, GLFW_KEY_C, "edit.copy", true},
        {true, true, false, GLFW_KEY_C, "edit.copymerged", true},
        {true, false, false, GLFW_KEY_V, "paste.newimage", false},
        {true, false, false, GLFW_KEY_L, "paste.newlayer", true},
        {false, true, false, GLFW_KEY_L, "col.colorize", true},
        {false, true, false, GLFW_KEY_P, "col.editpal", true},
        {false, true, false, GLFW_KEY_Z, "col.posterize", true},
        {true, false, false, GLFW_KEY_E, "paste.newselection", true},
        {true, true, false, GLFW_KEY_E, "paste.transparent", true},
        {true, true, false, GLFW_KEY_L, "paste.into", true},
        {false, true, false, GLFW_KEY_R, "image.crop", true},
        {true, false, false, GLFW_KEY_I, "image.flip", true},
        {true, false, false, GLFW_KEY_R, "image.rotate", true},
        {false, true, false, GLFW_KEY_I, "image.info", true},
        {false, true, false, GLFW_KEY_S, "image.resize", true},
        {true, false, false, GLFW_KEY_M, "image.mirror", true},
        {true, false, true, GLFW_KEY_R, "view.rulers", false},
        {true, false, true, GLFW_KEY_G, "view.grid", true},
        {true, false, true, GLFW_KEY_N, "view.normal", true},
        {false, false, false, GLFW_KEY_KP_ADD, "view.zoomin1", true},
        {false, false, false, GLFW_KEY_KP_SUBTRACT, "view.zoomout1", true},
        {true, false, false, GLFW_KEY_W, "win.fit", true},
        {false, true, false, GLFW_KEY_W, "win.new", true},
    };
    if (ctrl && !shift && !alt && key >= GLFW_KEY_1 && key <= GLFW_KEY_9 && image) {
        doc::Document* d = ActiveDocument();
        if (key - GLFW_KEY_1 < d->LayerCount()) {
            d->SetCurrent(key - GLFW_KEY_1);
            RefreshImageState();
        }
        return true;
    }
    for (const Accel& a : accels)
        if (a.key == key && a.ctrl == ctrl && a.shift == shift && a.alt == alt && (!a.needsImage || image)) {
            Execute(a.cmd);
            return true;
        }
    if (key == GLFW_KEY_ESCAPE && image) {
        if (!canvas_->Cancel() && windows_->Active()->doc->HasSelection())
            Execute("sel.none");
        return true;
    }
    return false;
}

} // namespace pictur::ui
