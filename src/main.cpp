// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Pictur: a Paint Shop Pro 7 style paint program.
// GLFW + OpenGL ES 3, GUI laid out by RmlUi and drawn by NanoVGX2 in an orthographic 2D projection.

#define GLFW_INCLUDE_ES3
#define GLFW_INCLUDE_GLEXT
#include <GLFW/glfw3.h>

#include <nanovgx.h>
#define NANOVG_GLES3_IMPLEMENTATION
#include <nanovgx_gl.h>

#include <RmlUi/Core.h>
#include <RmlUi/Debugger.h>
#include <RmlUi_Platform_GLFW.h>

#include "gfx/NvgFontEngine.hpp"
#include "app/Config.hpp"
#include "app/McpBridge.hpp"
#include "app/Remote.hpp"
#include "app/Platform.hpp"
#include "app/UiScale.hpp"
#include "app/SettingsDb.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/GpuEffects.hpp"
#include "gfx/Painters.hpp"
#include "gfx/SvgIcons.hpp"
#include "ui/App.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <sstream>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Globals {
    Rml::Context* context = nullptr;
    pictur::ui::App* app = nullptr;
    bool input = false; // something happened (input, a resize, the window uncovered) since the last loop
};
Globals g;

class LoggingSystemInterface final : public SystemInterface_GLFW {
public:
    explicit LoggingSystemInterface(GLFWwindow* window) : SystemInterface_GLFW(window), window_(window) {}

    // "none" hides the cursor (precise cursors over images are drawn by the canvas). Resize cursors are
    // made here: GLFW 3.3 has only horizontal and vertical ones, so the diagonals are drawn.
    void SetMouseCursor(const Rml::String& cursor_name) override
    {
        glfwSetInputMode(window_, GLFW_CURSOR, cursor_name == "none" ? GLFW_CURSOR_HIDDEN : GLFW_CURSOR_NORMAL);
        if (GLFWcursor* c = ResizeCursor(cursor_name)) {
            glfwSetCursor(window_, c);
            return;
        }
        SystemInterface_GLFW::SetMouseCursor(cursor_name);
    }

    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override
    {
        static const char* names[] = {"always", "error", "assert", "warning", "info", "debug"};
        std::fprintf(stderr, "[rmlui %s] %s\n", names[std::min<int>(type, 5)], message.c_str());
        return true;
    }

private:
    GLFWcursor* ResizeCursor(const Rml::String& name)
    {
        if (name == "ew-resize")
            return ew_ ? ew_ : ew_ = glfwCreateStandardCursor(GLFW_HRESIZE_CURSOR);
        if (name == "ns-resize")
            return ns_ ? ns_ : ns_ = glfwCreateStandardCursor(GLFW_VRESIZE_CURSOR);
        if (name == "nwse-resize" || name == "resize")
            return nwse_ ? nwse_ : nwse_ = DiagonalCursor(false);
        if (name == "nesw-resize")
            return nesw_ ? nesw_ : nesw_ = DiagonalCursor(true);
        return nullptr;
    }

    // A 17x17 double-headed diagonal arrow, black with a white outline.
    static GLFWcursor* DiagonalCursor(bool flip)
    {
        constexpr int n = 17;
        bool ink[n][n] = {};
        for (int i = 2; i <= 14; ++i)
            ink[i][i] = true;
        for (int k = 0; k < 5; ++k) {
            // Arrow heads at both ends of the diagonal.
            ink[1][1 + k] = ink[1 + k][1] = true;
            ink[15][15 - k] = ink[15 - k][15] = true;
        }
        unsigned char px[n * n * 4] = {};
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const int sx = flip ? n - 1 - x : x;
                bool outline = false;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int yy = y + dy, xx = sx + dx;
                        if (yy >= 0 && xx >= 0 && yy < n && xx < n && ink[yy][xx])
                            outline = true;
                    }
                unsigned char* p = px + (y * n + x) * 4;
                if (ink[y][sx])
                    p[0] = p[1] = p[2] = 0, p[3] = 255;
                else if (outline)
                    p[0] = p[1] = p[2] = 255, p[3] = 255;
            }
        GLFWimage image{n, n, px};
        return glfwCreateCursor(&image, n / 2, n / 2);
    }

    GLFWwindow* window_;
    GLFWcursor *ew_ = nullptr, *ns_ = nullptr, *nwse_ = nullptr, *nesw_ = nullptr;
};

void OnKey(GLFWwindow*, int key, int, int action, int mods)
{
    g.input = true;
    if (key == GLFW_KEY_F8 && action == GLFW_PRESS) {
        Rml::Debugger::SetVisible(!Rml::Debugger::IsVisible());
        return;
    }
    if (g.app && g.app->OnKey(key, action, mods))
        return;
    RmlGLFW::ProcessKeyCallback(g.context, key, action, mods);
}

void OnChar(GLFWwindow*, unsigned int codepoint)
{
    g.input = true;
    RmlGLFW::ProcessCharCallback(g.context, codepoint);
}

void OnCursorPos(GLFWwindow* window, double x, double y)
{
    g.input = true;
    // RmlUi works in window coordinates (CSS pixels); NanoVG scales to the framebuffer.
    int mods = 0;
    if (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS)
        mods |= GLFW_MOD_SHIFT;
    if (glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS)
        mods |= GLFW_MOD_CONTROL;
    // The interface is laid out UiScale() times smaller than the window.
    x /= pictur::UiScale();
    y /= pictur::UiScale();
    if (g.app)
        g.app->OnRawMouseMove(float(x), float(y));
    g.context->ProcessMouseMove(int(x), int(y), RmlGLFW::ConvertKeyModifiers(mods));
}

void OnMouseButton(GLFWwindow*, int button, int action, int mods)
{
    g.input = true;
    RmlGLFW::ProcessMouseButtonCallback(g.context, button, action, mods);
    if (action == GLFW_RELEASE && g.app)
        g.app->OnRawMouseUp();
}

void OnScroll(GLFWwindow*, double, double yoffset)
{
    g.input = true;
    // Over an image window the wheel zooms (as in PSP); elsewhere it scrolls.
    if (g.app && g.app->OnWheel(yoffset))
        return;
    RmlGLFW::ProcessScrollCallback(g.context, yoffset, 0);
}

void OnCursorEnter(GLFWwindow*, int entered)
{
    g.input = true;
    RmlGLFW::ProcessCursorEnterCallback(g.context, entered);
}

// The layout size: the window's at UiScale().
Rml::Vector2i LayoutSize(int width, int height)
{
    return {int(std::lround(width / pictur::UiScale())), int(std::lround(height / pictur::UiScale()))};
}

void OnWindowSize(GLFWwindow*, int width, int height)
{
    g.input = true;
    g.context->SetDimensions(LayoutSize(width, height));
}


void SaveScreenshot(const std::string& path, int fbw, int fbh)
{
    std::vector<unsigned char> px(size_t(fbw) * fbh * 4);
    glReadPixels(0, 0, fbw, fbh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fprintf(f, "P6\n%d %d\n255\n", fbw, fbh);
        for (int y = fbh - 1; y >= 0; --y)
            for (int x = 0; x < fbw; ++x)
                std::fwrite(&px[(size_t(y) * fbw + x) * 4], 1, 3, f);
        std::fclose(f);
    }
}

// Test automation (--script file): one command per line, run between frames.
//   move X Y | down [right] | up [right] | click X Y [right] | dblclick X Y | key NAME [ctrl|shift|alt...]
//   type TEXT | wait FRAMES | shot FILE.ppm | drop FILE... | quit
// Returns false when the script ends with quit.
bool RunScript(GLFWwindow* window, const std::vector<std::string>& script, size_t& pos, int& wait, int fbw, int fbh)
{
    if (wait > 0) {
        --wait;
        return true;
    }
    static const std::pair<const char*, int> keys[] = {{"esc", GLFW_KEY_ESCAPE}, {"enter", GLFW_KEY_ENTER}, {"up", GLFW_KEY_UP},
        {"down", GLFW_KEY_DOWN}, {"left", GLFW_KEY_LEFT}, {"right", GLFW_KEY_RIGHT}, {"alt", GLFW_KEY_LEFT_ALT}, {"f10", GLFW_KEY_F10},
        {"tab", GLFW_KEY_TAB}, {"backspace", GLFW_KEY_BACKSPACE}};
    while (pos < script.size()) {
        std::istringstream in(script[pos++]);
        std::string cmd;
        in >> cmd;
        int mods = 0;
        auto button = [&](bool down, bool right) {
            OnMouseButton(window, right ? GLFW_MOUSE_BUTTON_RIGHT : GLFW_MOUSE_BUTTON_LEFT, down ? GLFW_PRESS : GLFW_RELEASE, mods);
        };
        if (cmd == "move" || cmd == "click" || cmd == "dblclick") {
            double x, y;
            std::string opt;
            in >> x >> y >> opt;
            OnCursorPos(window, x, y);
            if (cmd != "move") {
                for (int i = 0; i < (cmd == "dblclick" ? 2 : 1); ++i) {
                    button(true, opt == "right");
                    button(false, opt == "right");
                }
            }
            wait = 1;
            return true;
        } else if (cmd == "down" || cmd == "up") {
            bool right = false;
            for (std::string opt; in >> opt;) {
                right |= opt == "right";
                mods |= opt == "shift" ? GLFW_MOD_SHIFT : opt == "ctrl" ? GLFW_MOD_CONTROL : 0;
            }
            button(cmd == "down", right);
            wait = 1;
            return true;
        } else if (cmd == "key") {
            std::string name, m;
            in >> name;
            int mods = 0;
            while (in >> m)
                mods |= m == "ctrl" ? GLFW_MOD_CONTROL : m == "shift" ? GLFW_MOD_SHIFT : m == "alt" ? GLFW_MOD_ALT : 0;
            int key = 0;
            for (auto [n, k] : keys)
                if (name == n)
                    key = k;
            if (!key && name.size() >= 2 && name[0] == 'f' && std::isdigit(static_cast<unsigned char>(name[1])))
                key = GLFW_KEY_F1 + std::atoi(name.c_str() + 1) - 1;
            if (!key && name == "delete")
                key = GLFW_KEY_DELETE;
            if (!key && name.size() == 1)
                key = std::toupper(static_cast<unsigned char>(name[0]));
            OnKey(window, key, 0, GLFW_PRESS, mods);
            OnKey(window, key, 0, GLFW_RELEASE, mods);
            wait = 1;
            return true;
        } else if (cmd == "type") {
            std::string text;
            std::getline(in, text);
            for (char c : text.substr(text.empty() ? 0 : 1))
                OnChar(window, static_cast<unsigned char>(c));
        } else if (cmd == "wait") {
            in >> wait;
            return true;
        } else if (cmd == "shot") {
            std::string file;
            in >> file;
            SaveScreenshot(file, fbw, fbh);
        } else if (cmd == "dump") {
            std::string id;
            in >> id;
            Rml::Element* root = g.app->Doc()->GetElementById(id);
            std::function<void(Rml::Element*, int)> dump = [&](Rml::Element* el, int depth) {
                const Rml::Vector2f p = el->GetAbsoluteOffset(Rml::BoxArea::Border), sz = el->GetBox().GetSize(Rml::BoxArea::Border);
                std::string text;
                if (auto* t = rmlui_dynamic_cast<Rml::ElementText*>(el))
                    for (auto& l : t->GetLines())
                        text += "[" + l.text + "]";
                std::fprintf(stderr, "%*s<%s id=%s class=%s> %.0f,%.0f %.0fx%.0f vis=%d %s\n", depth * 2, "", el->GetTagName().c_str(),
                    el->GetId().c_str(), el->GetClassNames().c_str(), p.x, p.y, sz.x, sz.y, el->IsVisible(), text.c_str());
                for (int i = 0; i < el->GetNumChildren(true); ++i)
                    dump(el->GetChild(i), depth + 1);
            };
            if (root)
                dump(root, 0);
        } else if (cmd == "wheel") {
            double amount = 0;
            in >> amount;
            OnScroll(window, 0, amount);
            wait = 1;
            return true;
        } else if (cmd == "save") {
            if (g.app)
                g.app->SaveSettings();
        } else if (cmd == "drop") {
            // Files dropped on the window, as from a file manager.
            std::vector<std::string> files;
            for (std::string f; in >> f;)
                files.push_back(f);
            std::vector<const char*> paths;
            for (const std::string& f : files)
                paths.push_back(f.c_str());
            if (GLFWdropfun drop = glfwSetDropCallback(window, nullptr)) {
                glfwSetDropCallback(window, drop);
                drop(window, int(paths.size()), paths.data());
            }
            wait = 1;
            return true;
        } else if (cmd == "quit") {
            return false;
        }
    }
    return true;
}

// A path from the command line: relative ones from the folder Pictur was started in, which an AppImage's
// launcher leaves in $OWD before changing folder.
std::string ArgumentPath(const char* arg)
{
    const std::filesystem::path path(arg);
    const char* owd = std::getenv("OWD");
    return path.is_relative() && owd && *owd ? (std::filesystem::path(owd) / path).string() : path.string();
}

// The resources folder: $PICTUR_RESOURCES; else the nearest resources/ beside or above the executable (a build
// in the project, or Pictur unpacked with its resources), or ../share/pictur/resources (installed, and the
// AppImage). Falls back to the folder it was built from.
std::filesystem::path ResourceDir()
{
    std::error_code ec;
    auto valid = [&](const std::filesystem::path& dir) { return std::filesystem::exists(dir / "ui/main.rml", ec); };
    if (const char* env = std::getenv("PICTUR_RESOURCES"); env && *env && valid(env))
        return env;
    const std::filesystem::path exe = pictur::platform::ExecutablePath();
    if (!exe.empty()) {
        if (valid(exe.parent_path().parent_path() / "share/pictur/resources"))
            return exe.parent_path().parent_path() / "share/pictur/resources";
        for (std::filesystem::path dir = exe.parent_path(); !dir.empty(); dir = dir.parent_path()) {
            if (valid(dir / "resources"))
                return dir / "resources";
            if (dir == dir.root_path())
                break;
        }
    }
    return std::filesystem::path(PICTUR_SOURCE_DIR) / "resources";
}

} // namespace

int main(int argc, char** argv)
{
    // `pictur --mcp`: the MCP server for Claude, no window of its own (it talks to a `pictur --remote`).
    if (argc > 1 && std::strcmp(argv[1], "--mcp") == 0)
        return pictur::mcp::Run();
    bool remote = false, hideSplash = false;
    for (int i = 1; i < argc; ++i) {
        remote |= std::strcmp(argv[i], "--remote") == 0;
        // -hide-splash (or --hide-splash): no splash screen at startup.
        hideSplash |= std::strcmp(argv[i], "-hide-splash") == 0 || std::strcmp(argv[i], "--hide-splash") == 0;
    }

    const std::string resources = ResourceDir().string();
    const std::string screenshot = argc > 2 && std::strcmp(argv[1], "--screenshot") == 0 ? ArgumentPath(argv[2]) : "";
    std::vector<std::string> script;
    if (argc > 2 && std::strcmp(argv[1], "--script") == 0) {
        std::ifstream in(ArgumentPath(argv[2]));
        for (std::string line; std::getline(in, line);)
            if (!line.empty() && line[0] != '#')
                script.push_back(line);
    }
    size_t scriptPos = 0;
    int scriptWait = 2;

    if (!pictur::Db().Open())
        std::fprintf(stderr, "Settings will not be remembered this session.\n");
    // Portable mode keeps pictur.conf next to pictur.db and the executable.
    pictur::Conf().Load(pictur::Db().Portable() ? std::filesystem::path(pictur::Db().Path()).parent_path().string() : std::string());

    if (!glfwInit()) {
        std::fprintf(stderr, "glfwInit failed\n");
        return 1;
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
#ifdef _WIN32
    // Through EGL, so the context is ANGLE's (libEGL.dll beside pictur.exe), not the graphics driver's.
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
#endif
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    glfwWindowHint(GLFW_STENCIL_BITS, 8);
    // Created hidden, then placed where it was last time and shown.
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    // Linux desktops find the window's icon and menu entry (pictur.desktop) by this name.
    glfwWindowHintString(GLFW_X11_CLASS_NAME, "pictur");
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "pictur");
#ifdef GLFW_WAYLAND_APP_ID // GLFW 3.4
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "pictur");
#endif

    GLFWwindow* window = glfwCreateWindow(1152, 820, "Pictur", nullptr, nullptr);
    if (!window) {
        std::fprintf(stderr, "Could not create an OpenGL ES 3 window\n");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    const bool automated = !screenshot.empty() || !script.empty();
    if (!automated) {
        auto num = [](const char* key) { return pictur::Db().Get(key); };
        const auto x = num("window.x"), y = num("window.y"), w = num("window.width"), h = num("window.height");
        if (w && h && std::atoi(w->c_str()) >= 400 && std::atoi(h->c_str()) >= 300)
            glfwSetWindowSize(window, std::atoi(w->c_str()), std::atoi(h->c_str()));
        if (x && y) {
            // Only where some monitor can show it.
            int count = 0;
            GLFWmonitor** monitors = glfwGetMonitors(&count);
            const int px = std::atoi(x->c_str()), py = std::atoi(y->c_str());
            for (int i = 0; i < count; ++i) {
                int mx, my, mw, mh;
                glfwGetMonitorWorkarea(monitors[i], &mx, &my, &mw, &mh);
                if (px + 100 > mx && px < mx + mw - 100 && py >= my - 10 && py < my + mh - 50) {
                    glfwSetWindowPos(window, px, py);
                    break;
                }
            }
        }
        glfwShowWindow(window);
        if (pictur::Db().Get("window.maximized", "0") == "1")
            glfwMaximizeWindow(window);
    }
    const bool vsync = pictur::Conf().Bool("performance.vsync", true);
    glfwSwapInterval(vsync ? 1 : 0);
    const double frameTime = 1.0 / std::max(1.0, pictur::Conf().Number("performance.frame_rate", 60));

    // Effects run on the GPU from here on (each falls back to the CPU when it cannot).
    pictur::gpu::Install();
    NVGcontext* vg = nvgCreateGLES3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
    if (!vg) {
        std::fprintf(stderr, "nvgCreateGLES3 failed\n");
        return 1;
    }

    // --- RmlUi: layout and input only; NanoVG draws. ---
    {
        LoggingSystemInterface system(window);
        pictur::NullRenderInterface nullRender;
        pictur::NvgFontEngine fonts(vg);
        Rml::SetSystemInterface(&system);
        Rml::SetRenderInterface(&nullRender);
        Rml::SetFontEngineInterface(&fonts);
        Rml::Initialise();
        pictur::NvgRenderer::RegisterProperties();

        const std::string roboto = resources + "/fonts/Roboto/static/";
        fonts.LoadFontFace(roboto + "Roboto-Regular.ttf", 0, "roboto", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, true);
        fonts.LoadFontFace(roboto + "Roboto-Bold.ttf", 0, "roboto", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Bold, false);
        fonts.LoadFontFace(roboto + "Roboto-Italic.ttf", 0, "roboto", Rml::Style::FontStyle::Italic, Rml::Style::FontWeight::Normal, false);
        fonts.LoadFontFace(roboto + "Roboto-BoldItalic.ttf", 0, "roboto", Rml::Style::FontStyle::Italic, Rml::Style::FontWeight::Bold, false);
        // Monospaced, for the Editor box.
        fonts.LoadFontFace(resources + "/fonts/FantasqueSansMono/FantasqueSansMono-Regular.ttf", 0, "fantasque", Rml::Style::FontStyle::Normal,
            Rml::Style::FontWeight::Normal, false);
        fonts.LoadFontFace(roboto + "Roboto-Medium.ttf", 0, "roboto", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight(500), false);

        int ww, wh;
        glfwGetWindowSize(window, &ww, &wh);
        pictur::UiScale() = std::clamp(std::atoi(pictur::Db().Get("ui.scale", "100").c_str()), 50, 300) / 100.f;
        g.context = Rml::CreateContext("main", LayoutSize(ww, wh));
        Rml::Debugger::Initialise(g.context);

        // The icons: a packaged Pictur's resources/icons, or the project's tabler-icons.
        std::filesystem::path iconDir = std::filesystem::path(resources) / "icons";
        if (!std::filesystem::is_directory(iconDir))
            iconDir = std::filesystem::path(resources).parent_path() / "vendor/tabler-icons-main/icons";
        pictur::SvgIcons icons(iconDir.string());
        pictur::NvgRenderer renderer(vg, fonts, icons);
        pictur::RegisterPainters(renderer);

        auto app = std::make_unique<pictur::ui::App>(window, g.context);
        if (!app->Load(resources, renderer)) {
            std::fprintf(stderr, "Failed to load the user interface\n");
            return 1;
        }
        g.app = app.get();
        {
            int major = 0, minor = 0, rev = 0;
            glfwGetVersion(&major, &minor, &rev);
            auto gl = [](GLenum what) {
                const GLubyte* s = glGetString(what);
                return s ? std::string(reinterpret_cast<const char*>(s)) : std::string("?");
            };
            int fw = 0, fh = 0;
            glfwGetFramebufferSize(window, &fw, &fh);
            app->SetSystemInfo(std::format("Renderer: {}<br/>Vendor: {}<br/>OpenGL: {}<br/>GLFW: {}.{}.{}<br/>Window: {} x {} pixels",
                gl(GL_RENDERER), gl(GL_VENDOR), gl(GL_VERSION), major, minor, rev, fw, fh));
        }
        if (!automated && !remote && !hideSplash)
            app->ShowSplash();
        // Image files named on the command line.
        for (int i = 1; i < argc; ++i) {
            if (argv[i][0] == '-') {
                if (std::strcmp(argv[i], "--script") == 0 || std::strcmp(argv[i], "--screenshot") == 0)
                    ++i; // they take a value
                continue;
            }
            app->OpenFile(ArgumentPath(argv[i]));
        }

        // Remote control (--remote, or remote.enabled in pictur.conf): requests on 127.0.0.1, for `pictur --mcp`.
        std::unique_ptr<pictur::remote::Server> server;
        if (remote || pictur::Conf().Bool("remote.enabled", false)) {
            server = std::make_unique<pictur::remote::Server>();
            if (server->Start(pictur::remote::Port())) {
                app->EnableRemote([s = server.get()](const std::string& line) { s->Send(line); });
            } else {
                std::fprintf(stderr, "Remote control: port %d is in use (another Pictur?).\n", pictur::remote::Port());
                server.reset();
            }
        }

        glfwSetKeyCallback(window, OnKey);
        glfwSetCharCallback(window, OnChar);
        glfwSetCursorPosCallback(window, OnCursorPos);
        glfwSetMouseButtonCallback(window, OnMouseButton);
        glfwSetScrollCallback(window, OnScroll);
        glfwSetCursorEnterCallback(window, OnCursorEnter);
        glfwSetWindowSizeCallback(window, OnWindowSize);
        // Files dropped on the window open (UTF-8 paths; on Windows too, see packaging/windows/pictur.manifest).
        glfwSetDropCallback(window, [](GLFWwindow*, int count, const char** paths) {
            g.input = true;
            if (g.app)
                g.app->OpenDropped(std::vector<std::string>(paths, paths + count));
        });
        // Drawn again when uncovered, focused or moved to another screen.
        glfwSetWindowRefreshCallback(window, [](GLFWwindow*) { g.input = true; });
        glfwSetWindowFocusCallback(window, [](GLFWwindow*, int) { g.input = true; });
        glfwSetFramebufferSizeCallback(window, [](GLFWwindow*, int, int) { g.input = true; });
        glfwSetWindowContentScaleCallback(window, [](GLFWwindow*, float, float) { g.input = true; });
        glfwSetWindowCloseCallback(window, [](GLFWwindow*) {
            if (g.app)
                g.app->RequestQuit();
        });

        int frames = 0;
        struct Perf {
            bool enabled;
            double update, rml, draw;
            int frames;
            double since;
        } perf{std::getenv("PICTUR_PERF") != nullptr || pictur::Conf().Bool("performance.show_frame_times", false), 0, 0, 0, 0, glfwGetTime()};
        // Frames on demand: at the full rate while something happens (and a second after), then only when
        // something is due (marching ants, a tooltip, RmlUi's caret and animations), and twice a second at least.
        // Scripts and frame timing always run at the full rate.
        constexpr double kActiveTail = 1.0, kIdleFrame = 0.5, kRemotePoll = 0.02;
        double lastActivity = glfwGetTime(), lastFrame = -1, dueAt = 0;
        while (!glfwWindowShouldClose(window)) {
            const double before = glfwGetTime();
            const bool idle = !automated && !perf.enabled && before - lastActivity > kActiveTail;
            if (!idle) {
                glfwWaitEventsTimeout(frameTime);
            } else {
                // Until what is due, the next idle frame, or (with the remote control on) the next look for requests.
                double wait = std::min(dueAt, lastFrame + kIdleFrame) - before;
                if (server)
                    wait = std::min(wait, kRemotePoll);
                glfwWaitEventsTimeout(std::max(wait, 0.001));
            }

            const double t0 = glfwGetTime();
            std::vector<std::string> requests = server ? server->Poll() : std::vector<std::string>{};
            if (std::exchange(g.input, false) || !requests.empty())
                lastActivity = t0;
            // Idle and nothing due: back to waiting, nothing updated or drawn.
            if (idle && lastActivity != t0 && t0 < dueAt && t0 < lastFrame + kIdleFrame)
                continue;
            for (const std::string& line : requests)
                app->RemoteRequest(line);
            app->Update(t0);
            g.context->Update();
            const double t1 = glfwGetTime();
            // Runs RmlUi's render-time layout (drop-down values, text geometry) through the null
            // render interface; the visible drawing is done by NvgRenderer below.
            g.context->Render();
            const double t2 = glfwGetTime();

            app->RenderHtmlLayers(vg); // off-screen, before this frame's drawing
            int fbw, fbh;
            glfwGetFramebufferSize(window, &fbw, &fbh);
            glfwGetWindowSize(window, &ww, &wh);
            glViewport(0, 0, fbw, fbh);
            glClearColor(0.83f, 0.82f, 0.78f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

            // NanoVG: orthographic projection, one unit per CSS pixel, scaled to the framebuffer; the interface
            // drawn UiScale() times larger (the layout follows a scale changed in Preferences).
            if (g.context->GetDimensions() != LayoutSize(ww, wh))
                g.context->SetDimensions(LayoutSize(ww, wh));
            nvgBeginFrame(vg, float(ww), float(wh), ww > 0 ? float(fbw) / float(ww) : 1.f);
            nvgScale(vg, pictur::UiScale(), pictur::UiScale());
            renderer.Render(g.context);
            nvgEndFrame(vg);
            if (perf.enabled) {
                glFinish(); // so the timing includes the GPU work
                const double t3 = glfwGetTime();
                perf.update += t1 - t0;
                perf.rml += t2 - t1;
                perf.draw += t3 - t2;
                if (++perf.frames >= 60 || t3 - perf.since >= 1.0) {
                    std::fprintf(stderr, "frame: update %.2f ms, rml render %.2f ms, draw %.2f ms (%d frames)\n", 1000 * perf.update / perf.frames,
                        1000 * perf.rml / perf.frames, 1000 * perf.draw / perf.frames, perf.frames);
                    perf = {true, 0, 0, 0, 0, t3};
                }
            }

            if (app->CaptureRequested()) {
                std::vector<unsigned char> px(size_t(fbw) * fbh * 4);
                glReadPixels(0, 0, fbw, fbh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                app->FinishCapture(px, fbw, fbh);
            }
            if (!screenshot.empty() && ++frames == 3) {
                SaveScreenshot(screenshot, fbw, fbh);
                break;
            }
            if (!script.empty() && !RunScript(window, script, scriptPos, scriptWait, fbw, fbh))
                break;
            glfwSwapBuffers(window);
            lastFrame = t0;
            dueAt = t0 + std::min(app->FrameDue(glfwGetTime(), t0), g.context->GetNextUpdateDelay());
        }

        // Remember the window (its normal size, not the maximized one) and the session.
        if (!automated) {
            const bool maximized = glfwGetWindowAttrib(window, GLFW_MAXIMIZED);
            pictur::Db().Set("window.maximized", maximized ? "1" : "0");
            if (!maximized) {
                int x, y, w, h;
                glfwGetWindowPos(window, &x, &y);
                glfwGetWindowSize(window, &w, &h);
                pictur::Db().Set("window.x", std::to_string(x));
                pictur::Db().Set("window.y", std::to_string(y));
                pictur::Db().Set("window.width", std::to_string(w));
                pictur::Db().Set("window.height", std::to_string(h));
            }
            app->SaveSettings();
        }
        g.app = nullptr;
        app.reset();
        Rml::Shutdown();
    }

    pictur::gpu::Release();
    nvgDeleteGLES3(vg);
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
