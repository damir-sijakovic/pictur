// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The main window: wires the RmlUi document to the menu, window, tool, canvas and file controllers.

#include "ui/CanvasController.hpp"
#include "doc/EditOps.hpp"
#include "ui/ColorDialog.hpp"
#include "ui/FileDialog.hpp"
#include "ui/LayerPalette.hpp"
#include "ui/MenuController.hpp"
#include "gfx/HtmlLayer.hpp"
#include "gfx/ModelRenderer.hpp"
#include "ui/GifDialog.hpp"
#include "ui/ModelDialog.hpp"
#include "gfx/ShapeLibrary.hpp"
#include "ui/AdjustDialogs.hpp"
#include "ui/ImageDialogs.hpp"
#include "ui/PaletteDialogs.hpp"
#include "ui/GradientEditor.hpp"
#include "ui/SwatchPalette.hpp"
#include "ui/HistogramPalette.hpp"
#include "ui/ColorSchemeDialog.hpp"
#include "ui/StylePalette.hpp"
#include "ui/VectorDialog.hpp"
#include "ui/TextDialog.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/WindowManager.hpp"

#include <RmlUi/Core/EventListener.h>

#include <functional>
#include <map>
#include <array>
#include <memory>
#include <string>
#include <vector>

struct GLFWwindow;

namespace Rml {
class Context;
class ElementDocument;
} // namespace Rml

namespace pictur {
class NvgRenderer;
}

namespace pictur::ui {

class RemoteControl;

class App final : public Rml::EventListener {
public:
    App(GLFWwindow* window, Rml::Context* context);
    ~App() override;

    bool Load(const std::string& resourceDir, NvgRenderer& renderer);
    void Update(double now);

    // Raw keyboard input before RmlUi sees it; returns true when consumed (menu keys, Alt, accelerators).
    bool OnKey(int glfwKey, int action, int mods);

    // Mouse position and release straight from GLFW, so drags keep working outside elements.
    void OnRawMouseMove(float x, float y);
    void OnRawMouseUp();
    // Mouse wheel; over an image window it zooms around the mouse. Returns true when used.
    bool OnWheel(double steps);

    // The window's close button: asks to save changed images first.
    void RequestQuit();

    // Writes everything remembered between sessions to pictur.db (also called on exit).
    void SaveSettings() const;

    // Opens an image file in a new window (also used for files given on the command line).
    bool OpenFile(const std::string& path);
    // Files dropped on the window: each opens (folders are skipped); those that cannot are named in one message.
    void OpenDropped(const std::vector<std::string>& paths);

    void ProcessEvent(Rml::Event& event) override;

    void Execute(const std::string& cmd, Rml::Element* source = nullptr);
    void SetStatus(const std::string& text);
    void RefreshImageState();

    Rml::ElementDocument* Doc() const { return doc_; }

    // File > Capture > Start (toolbar camera): the next drawn frame becomes a new image. The main loop reads the
    // frame and hands it over: RGBA rows from the bottom up, as OpenGL reads them.
    bool CaptureRequested() const { return captureRequested_; }
    // HTML layers whose markup or size changed are drawn again (off-screen); call each frame before drawing.
    void RenderHtmlLayers(NVGcontext* vg);
    // The splash screen at startup (as Help > About, until OK) and the facts System Info shows.
    void ShowSplash();
    void SetSystemInfo(std::string info) { systemInfo_ = std::move(info); }
    void FinishCapture(const std::vector<unsigned char>& rgba, int width, int height);

    // Drawing on demand: seconds until a frame is needed without input (0: now, as while a tool works; huge: not
    // until something happens): marching ants stepping, a tooltip's delay. lastFrame: the time the last frame
    // was drawn for.
    double FrameDue(double now, double lastFrame) const;

    // Remote control (--remote): requests from app/Remote's server, and where their replies go.
    void EnableRemote(std::function<void(const std::string& line)> send);
    void RemoteRequest(const std::string& line);

private:
    friend class RemoteControl;
    std::unique_ptr<RemoteControl> remote_;
    using Answer = std::function<void(int button)>;

    // Modal dialogs stack: the top one takes input, the ones below are dimmed behind the shade.
    void ShowDialog(const std::string& id);
    void CloseDialog();
    std::string TopDialog() const { return dialogs_.empty() ? std::string() : dialogs_.back(); }
    // Classic message box. icon: "warning", "question", "info", "error". Esc picks the last button.
    void MessageBox(const std::string& title, const std::string& text, const std::string& icon, const std::vector<std::string>& buttons,
        Answer answer);

    void OnMouseDown(Rml::Event& event);
    void OnClick(Rml::Event& event);
    void OnDoubleClick(Rml::Event& event);
    void OnMouseMove(Rml::Event& event);
    void OnMouseOver(Rml::Event& event);
    void OnChange(Rml::Event& event);
    void UpdateTooltip(double now);
    void UpdateColors();
    // The stylesheet and the renderer's colours in the current colour scheme (at start, and when it changes).
    void ApplyScheme();
    void UpdateColorReadout(Rml::Element* field, Rml::Vector2f mouse);
    void ShowPixelReadout(const doc::Rgba* color);
    void TogglePalette(const std::string& paletteId);
    void UpdateNewImageMemory();
    // New Image: Width and Height in the chosen units (pixels, inches, centimetres, millimetres) as pixels, by the
    // resolution; the units last shown (to convert when they change).
    double NewImagePixelsPerUnit(const std::string& units) const;
    void SetNewImageUnits(const std::string& units);
    std::string newUnits_ = "px", newResUnit_ = "ppi";
    void SetEnabled(const std::string& cmd, bool enabled);
    void SetMenuLabel(const std::string& cmd, const std::string& rml);

    // Files.
    void ShowOpenDialog();
    // File > Import > SVG...: an image the drawing's size with a vector layer holding it (still editable).
    void ImportSvg(const std::string& path);
    void Save(WindowManager::Image* image, std::function<void()> then = {});
    void SaveAs(WindowManager::Image* image, bool copy, std::function<void()> then = {});
    bool WriteImage(WindowManager::Image* image, const std::string& path, bool copy);
    void CloseImage(WindowManager::Image* image, std::function<void()> then = {});
    void CloseAllImages(std::function<void()> then);
    void AddRecent(const std::string& path);
    void RebuildRecentMenu();
    void LoadSettings();
    void EditImage(const char* name, const std::function<doc::IRect(doc::Document&)>& op);

    // Layers.
    doc::Document* ActiveDocument() const;
    void ShowLayerDialog(int layer, bool create);
    void ApplyLayerDialog();
    void LayerCommand(const std::string& cmd, Rml::Element* source);
    void SyncMergeWithInfo(); // Merge With: what the chosen merge type does
    // Edit > Copy / Cut with a vector object chosen (and nothing selected): the object as SVG (and drawn) on the
    // clipboard; Cut takes it out of its layer. False when that is not the case (pixels are copied instead).
    bool CopyVectorObject(doc::Document& d, bool cut);
    // The file dialog's favourite folders as a menu at (x, y): every favourite and Add/Remove, or only Add for 'dir'.
    void ShowFavoritesMenu(const std::string& dir, bool addOnly, float x, float y);
    void RebuildLayerMenu(doc::Document* d);

    // Selections menu, Edit clipboard commands, Crop.
    void SelectionCommand(const std::string& cmd);
    void ShowColorDialog(bool background);
    // Recent Colors (right-clicking a colour swatch): the colours last chosen, newest first.
    void ShowRecentColors(bool background);
    void RememberColor(unsigned rgb);
    std::vector<unsigned> recentColors_;
    bool negativeHeld_ = false; // I held: the colours are their negatives until it is let go
    std::array<unsigned, 2> heldColors_{}; // the foreground and background before
    bool recentBackground_ = false;
    unsigned ImageColor(unsigned rgb);
    // Editor palette: shows the current HTML, vector or shader layer's source and takes edits into it (after a short pause).
    void SyncHtmlEdit();
    // Pixel changes (painting, adjustments, effects) are not for HTML layers: true (with a status message) if the
    // current layer is one.
    bool RefuseHtmlLayer(); // the colour as the active image can hold it (its nearest palette colour)
    // View > Full Screen Edit: the window fills its monitor without a title bar (Esc returns).
    void SetFullScreen(bool on);
    // View > Full Screen Preview: the current image alone, fullscreen, to zoom and pan (Esc returns).
    void StartPreview();
    void EndPreview();
    bool PreviewKey(int key, int mods);
    void ZoomPreview(float zoom, Rml::Vector2f around);
    void DrawPreview(NVGcontext* vg, const Rect& r);
    void ShowPatternDialog(bool background);
    void ShowGradientDialog(bool background);
    void ShowVectorDialog(int layer, const std::string& path);
    // Text Entry: new text at an image point (the Text tool), or the vector text at an object path of the current
    // layer (Object Selector > Edit Text).
    void ShowTextDialog(WindowManager::Image* image, Rml::Vector2f at, const std::string& editPath = {});
    // The active image's selected object, when it is vector text ("" otherwise); cached by the layer's SVG.
    std::string SelectedTextObject();
    std::string editTextMarkup_, editTextPath_;
    bool editTextIsText_ = false;
    void AcceptTextDialog();
    void CancelTextDialog();
    void UpdateTextPreview();
    std::string textPreviewKey_, textPreviewMarkup_; // the Text Entry preview as last worked out
    std::unique_ptr<TextDialog> text_;
    WindowManager::Image* textImage_ = nullptr;
    int textLayer_ = -1;              // the layer of the text being changed (-1: new text)
    std::string textPath_;            // its object path
    std::string textMarkupBefore_;    // the layer's SVG before (the text is hidden while it is typed over)
    // Grid and Guide Properties, Guide Properties (right-click a guide's box on a ruler).
    void ShowGridDialog();
    void AcceptGridDialog();
    void ShowGuideDialog(WindowManager::Image* image, int guide);
    void AcceptGuideDialog();
    void SyncGridMenu(); // the View menu's Grid, Guides and snap checks
    unsigned gridColorEdit_ = 0, guideColorEdit_ = 0, guidePropColor_ = 0;
    // Grid and Guide Properties: spacing and columns/rows kept apart while the units change.
    float gridHSpacingEdit_ = 10, gridVSpacingEdit_ = 10;
    int gridColumnsEdit_ = 3, gridRowsEdit_ = 3, gridUnitsShown_ = 0;
    void ShowGridUnits(int units); // the fields' labels and values for the units chosen
    // File > Preferences > Transparency: the checkerboard's size and colours while the dialog is open.
    void ShowTransparencyPrefs();
    void AcceptTransparencyPrefs();
    void ShowPrefsColors();
    unsigned prefsLight_ = 0xFFFFFF, prefsDark_ = 0xC0C0C0;
    int defringeWidth_ = 1; // Selections > Matting > Defringe, as last used
    unsigned prefsStripe1_ = 0x666666, prefsStripe2_ = 0x555555; // the stripes around images, as the dialog has them
    WindowManager::Image* guideImage_ = nullptr;
    int guideIndex_ = -1;
    void ShowTextureDialog(bool background);
    // Picture tubes: loaded on first use from resources/tubes; the Picture Tube Options dialog.
    doc::Tube* GetTube(const std::string& name);
    void ShowTubeOptions();
    void AcceptTubeOptions();
    void AskNumber(const std::string& title, const std::string& label, int value, int min, int max, std::function<void(int)> action);
    void AskName(const std::string& title, const std::string& label, const std::string& value, std::function<void(const std::string&)> action);
    // Color Scheme dialog: the edited scheme becomes the program's (and is remembered).
    void ApplyColorScheme();

    GLFWwindow* window_;
    Rml::Context* context_;
    Rml::ElementDocument* doc_ = nullptr;
    NvgRenderer* renderer_ = nullptr;
    std::unique_ptr<MenuController> menus_;
    std::unique_ptr<WindowManager> windows_;
    std::unique_ptr<ToolOptions> tools_;
    std::unique_ptr<CanvasController> canvas_;
    std::unique_ptr<FileDialog> files_;
    std::unique_ptr<LayerPalette> layers_;
    std::unique_ptr<ColorDialog> colors_;
    std::unique_ptr<StylePalette> styles_;
    std::unique_ptr<GradientEditor> gradientEditor_;
    std::unique_ptr<VectorDialog> vector_;
    std::unique_ptr<ImageDialogs> imageDialogs_;
    std::unique_ptr<AdjustDialogs> adjust_;
    std::unique_ptr<PaletteDialogs> palettes_;
    std::unique_ptr<SwatchPalette> swatches_;
    std::unique_ptr<HistogramPalette> histogram_;
    std::unique_ptr<ColorSchemeDialog> colorScheme_;
    // A number box just focused (click or Tab): its text is selected once the mouse is up, so typing replaces it.
    Rml::Element* lastFocus_ = nullptr;
    Rml::Element* selectOnFocus_ = nullptr;
    bool pickBackground_ = false;
    bool fullScreen_ = false;
    bool captureRequested_ = false;
    std::unique_ptr<HtmlLayerRenderer> html_;
    std::unique_ptr<ModelRenderer> models_; // draws 3D models (Load 3D Object)
    std::unique_ptr<ModelDialog> modelDialog_; // Effects > 3D Effects > Load 3D Object
    std::unique_ptr<GifDialog> gifDialog_;     // File > Export > GIF Animation
    NVGcontext* vg_ = nullptr;       // for off-screen drawing outside the frame (shapes drawn as pixels)
    std::unique_ptr<ShapeLibrary> shapes_; // resources/shapes
    doc::Document* htmlDoc_ = nullptr; // the layer the Editor shows
    int htmlLayer_ = -1;
    std::string htmlSynced_;  // markup the box and the layer agreed on last
    std::string htmlTyped_;   // box contents at the last change, and when
    double htmlTypedAt_ = 0;
    std::string systemInfo_;
    int splashImage_ = 0;
    std::string resourceDir_;
    std::string splashImageFile_;  // the picture splash.conf names
    std::string splashImageShown_; // the one splashImage_ holds
    void LoadSplashConf();         // resources/splash/splash.conf into the splash's texts and picture
    std::string windowTitle_; // the app window's title as last set
    int windowedX_ = 0, windowedY_ = 0, windowedW_ = 1152, windowedH_ = 820; // window before going fullscreen
    int restoreFrames_ = 0; // frames left to see the window back to that size after leaving fullscreen
    bool previewOn_ = false, previewWasFull_ = false, previewDrag_ = false;
    float previewZoom_ = 1;
    Rml::Vector2f previewCenter_{};    // image point shown at the middle of the screen
    Rml::Vector2f previewDragFrom_{};  // mouse position at the last drag step // Select Color From Palette is for the background colour
    std::string tubeDir_;               // the user's tubes folder: imported tubes and saved settings go here
    std::vector<std::string> tubeDirs_; // where tubes are read from (the user's folder first)
    void LoadTubes();  // reads resources/tubes into the Picture Tube list
    void ImportTube(); // Import .tub file: converts a Paint Shop Pro tube into resources/tubes
    // Colors > Decrease Color Depth > 2 Colors.
    static bool IsLayerAddingCommand(const std::string& cmd); // new, duplicated, promoted, pasted and adjustment layers
    void ShowUiScale(); // the UI Scale menu's tick
    void MaskCommand(const std::string& cmd); // the Masks menu and the Layer palette's mask button
    void ApplyMaskFromImage();                // OK in New Mask From Image
    void ShowDepth2Dialog();
    void SyncDepth2Dialog(); // the error diffusion kinds follow the reduction method
    void ApplyDepth2Dialog();
    // Colors > Decrease Color Depth > 16 Colors and 256 Colors (one dialog).
    void ShowDepthDialog(int colors);
    void SyncDepthDialog(); // what PSP allows with the chosen palette and method
    void ApplyDepthDialog();
    int depthColors_ = 256;
    // Colors > Decrease Color Depth > 32K Colors and 64K Colors (one dialog).
    void ShowHighColorDialog(bool sixtyFourK);
    void ApplyHighColorDialog();
    bool highColor64_ = false;
    // Colors > Decrease Color Depth > X Colors.
    void ShowXColorsDialog();
    void SyncXColorsDialog();
    void ApplyXColorsDialog();
    // Colors > Load Palette and Save Palette (GIMP .gpl and PSP .pal files; resources/palettes to begin with).
    std::string PaletteFolder() const;
    void ShowLoadPalette();
    void ApplyLoadedPalette();
    void ShowSavePalette();
    std::vector<doc::Rgba> loadedPalette_;
    std::map<std::string, std::unique_ptr<doc::Tube>> tubes_; // loaded picture tubes by name
    std::map<std::string, std::pair<std::string, int>> tubeThumbs_; // painter slot -> (what it shows, NanoVG image)
    std::string tubeDialogName_;
    std::map<std::string, std::string> tubeFiles_; // tube name -> its .tube or .gih file
    bool refreshPending_ = false;  // RefreshImageState on the next frame
    double wheel_ = 0;             // wheel movement not yet turned into zoom steps (touchpads send fractions)
    int layerDialogLayer_ = -1;    // layer edited by the Layer Properties dialog (-1: creating a new one)
    std::function<void(int)> numberAction_; // run when the number dialog is accepted
    std::function<void(const std::string&)> nameAction_; // run when the name dialog is accepted
    doc::ClipImage clipboard_;

    std::string defaultStatus_ = "For Help, press F1";
    unsigned fg_ = 0x0099FF, bg_ = 0x00CC00;

    // Tooltip state.
    Rml::Element* tipTarget_ = nullptr;
    double tipSince_ = 0;
    bool tipShown_ = false;
    Rml::Vector2f mouse_{};
    double now_ = 0;

    std::vector<std::string> dialogs_;
    Answer messageAnswer_;          // the open message box's callback
    bool altDown_ = false, altUsed_ = false;
    bool quitting_ = false;

    // Settings (~/.config/pictur/settings.txt).
    std::string lastDir_;
    std::vector<std::string> recent_;
};

} // namespace pictur::ui
