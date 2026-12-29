// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "app/McpBridge.hpp"

#include "app/Json.hpp"
#include "app/Platform.hpp"
#include "app/Remote.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace pictur::mcp {

namespace {

using json::Value;

constexpr const char* kInstructions =
    "Pictur is a retro image editor running on the user's desktop. These tools draw in "
    "its active image, live, where the user sees it. Coordinates are image pixels, (0,0) top left. Start with info "
    "(what is open, the tools) or new_image; look at your work with snapshot. paint_svg is the quickest way to draw "
    "shapes and text; stroke drags any of Pictur's own tools (paintbrush, airbrush, retouch, picture tubes...) along points "
    "for hand-drawn work. Each paint_svg or stroke is one undo step.";

Value Schema(Value::Object properties, Value::Array required = {})
{
    Value schema;
    schema.Set("type", "object").Set("properties", Value(std::move(properties)));
    if (!required.empty())
        schema.Set("required", Value(std::move(required)));
    return schema;
}

Value Prop(const char* type, const char* description)
{
    return Value(Value::Object{{"type", type}, {"description", description}});
}

Value Tool(const char* name, const char* description, Value schema)
{
    return Value(Value::Object{{"name", name}, {"description", description}, {"inputSchema", std::move(schema)}});
}

Value Tools()
{
    Value::Array tools;
    tools.push_back(Tool("info",
        "What Pictur has open: the images (the active one is drawn on), the active image's layers (the current one is "
        "painted), the current tool, the foreground and background colours, and every tool's id and purpose.",
        Schema({})));
    tools.push_back(Tool("new_image", "Opens a new image window, which becomes the active image.",
        Schema({{"width", Prop("integer", "Width in pixels (1-10000).")}, {"height", Prop("integer", "Height in pixels (1-10000).")},
                   {"background", Prop("string", "\"white\" (default), \"black\", \"transparent\" or \"#rrggbb\".")}},
            {"width", "height"})));
    tools.push_back(Tool("snapshot",
        "The active image as it looks (all visible layers), as a PNG. Large images are shrunk to fit max_size; "
        "coordinates for the other tools stay in full-size image pixels.",
        Schema({{"max_size", Prop("integer", "Longest side of the returned picture (16-4096, default 1024).")}})));
    tools.push_back(Tool("paint_svg",
        "Paints SVG elements onto the current layer of the active image, in image pixels, as one undo step: paths, "
        "shapes, text, gradients (<defs> work too), opacity. Pass the elements alone or a whole <svg> document. A "
        "selection in the image limits where it paints. The current layer must be a raster layer.",
        Schema({{"svg", Prop("string", "SVG elements, e.g. <circle cx=\"100\" cy=\"80\" r=\"40\" fill=\"#e33\"/>.")},
                   {"antialias", Prop("boolean", "Smooth edges (default true).")}},
            {"svg"})));
    tools.push_back(Tool("set_colors",
        "Sets the foreground and/or background colour, which the painting tools use: the left button (stroke button "
        "\"left\") paints the foreground, the right the background.",
        Schema({{"foreground", Prop("string", "\"#rrggbb\".")}, {"background", Prop("string", "\"#rrggbb\".")}})));
    tools.push_back(Tool("undo", "Undoes (or redoes) the last steps on the active image.",
        Schema({{"steps", Prop("integer", "How many (default 1).")}, {"redo", Prop("boolean", "Redo instead (default false).")}})));
    tools.push_back(Tool("tool_options",
        "Chooses a tool and lists its options (id, label, kind, value, range or choices), optionally setting some first. "
        "Options keep their values, as when the user changes them.",
        Schema({{"tool", Prop("string", "Tool id from info, e.g. \"paintbrush\", \"airbrush\", \"retouch\"; empty keeps the current tool.")},
            {"options", Prop("object", "Option id (with or without the opt- prefix) to value: numbers, choice index, true/false.")}})));
    Value strokeSchema = Schema(
        {{"tool", Prop("string", "Tool id from info; empty keeps the current tool.")},
            {"options", Prop("object", "Options to set first, as for tool_options.")},
            {"points", Value(Value::Object{{"type", "array"}, {"description", "The way the mouse goes, [[x, y], ...] in image pixels. One point is a click."},
                           {"items", Value(Value::Object{{"type", "array"}, {"items", Value(Value::Object{{"type", "number"}})}})}})},
            {"button", Prop("string", "\"left\" (default; the foreground) or \"right\" (the background).")},
            {"step", Prop("number", "Longest move between the points sent (default 4; 0 sends the points as given).")},
            {"points_per_frame", Prop("integer", "Moves a frame (default 4, the airbrush 1): fewer is a slower hand.")}},
        {"points"});
    tools.push_back(Tool("stroke",
        "Drags a Pictur tool along points on the active image, as the mouse would with the button held: brushes, "
        "airbrush, eraser, retouch, picture tubes, shapes, fills (one point), selections. Returns when "
        "the stroke is done.",
        std::move(strokeSchema)));
    return Value(std::move(tools));
}

// Starts `pictur --remote`, detached, its output kept off our stdout.
bool LaunchPictur()
{
    std::filesystem::path exe = platform::ExecutablePath();
    if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage)
        exe = appimage; // the AppImage itself, not the program inside its mount
    if (exe.empty())
        return false;
#ifdef _WIN32
    std::wstring cmd = L"\"" + exe.wstring() + L"\" --remote";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    const pid_t child = fork();
    if (child < 0)
        return false;
    if (child == 0) {
        // A grandchild, so no zombie is left behind and Pictur outlives us.
        setsid();
        if (fork() != 0)
            _exit(0);
        const int null = open("/dev/null", O_RDWR);
        dup2(null, 0);
        dup2(null, 1);
        dup2(null, 2);
        execl(exe.c_str(), exe.c_str(), "--remote", static_cast<char*>(nullptr));
        _exit(127);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return true;
#endif
}

bool EnsureConnected(remote::Client& client, std::string& error)
{
    if (client.Connected() || client.Connect(remote::Port()))
        return true;
    if (std::getenv("PICTUR_MCP_NO_LAUNCH") || !LaunchPictur()) {
        error = "Pictur is not running with its remote control on: start it with `pictur --remote`.";
        return false;
    }
    for (int i = 0; i < 80; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (client.Connect(remote::Port())) {
            // Its first frames: the windows and palettes laid out.
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            return true;
        }
    }
    error = "Pictur was started but its remote control did not answer (is another program using port " + std::to_string(remote::Port()) + "?).";
    return false;
}

Value TextContent(const std::string& text)
{
    return Value(Value::Object{{"type", "text"}, {"text", text}});
}

Value CallTool(remote::Client& client, const std::string& name, const Value& arguments, int& next)
{
    Value result;
    Value::Array content;
    std::string error;
    if (!EnsureConnected(client, error)) {
        content.push_back(TextContent(error));
        return result.Set("content", Value(std::move(content))).Set("isError", true);
    }
    Value request;
    request.Set("id", ++next).Set("tool", name).Set("args", arguments.IsObject() ? arguments : Value(Value::Object{}));
    std::string line;
    // One retry: a Pictur restarted since the last call is a new connection.
    bool sent = client.Request(request.Dump(), line);
    if (!sent && client.Connect(remote::Port()))
        sent = client.Request(request.Dump(), line);
    const auto reply = sent ? json::Parse(line) : std::nullopt;
    if (!reply) {
        content.push_back(TextContent(sent ? "Pictur's reply could not be read." : "Pictur closed the connection (was it closed?)."));
        return result.Set("content", Value(std::move(content))).Set("isError", true);
    }
    if (!(*reply)["text"].String().empty())
        content.push_back(TextContent((*reply)["text"].String()));
    if ((*reply)["png"].IsString())
        content.push_back(Value(Value::Object{{"type", "image"}, {"data", (*reply)["png"].String()}, {"mimeType", "image/png"}}));
    if (content.empty())
        content.push_back(TextContent("Done."));
    result.Set("content", Value(std::move(content)));
    if (!(*reply)["ok"].Bool())
        result.Set("isError", true);
    return result;
}

void Write(const Value& message)
{
    const std::string line = message.Dump() + "\n";
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fflush(stdout);
}

void Respond(const Value& id, Value result)
{
    Write(Value(Value::Object{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}}));
}

void Fail(const Value& id, int code, const std::string& message)
{
    Write(Value(Value::Object{{"jsonrpc", "2.0"}, {"id", id}, {"error", Value(Value::Object{{"code", code}, {"message", message}})}}));
}

} // namespace

int Run()
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    remote::Client client;
    int next = 0;
    for (std::string line; std::getline(std::cin, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        const auto message = json::Parse(line);
        if (!message || !message->IsObject()) {
            Fail(nullptr, -32700, "Parse error");
            continue;
        }
        const std::string method = (*message)["method"].String();
        const Value& id = (*message)["id"];
        const bool notification = !message->Has("id");
        if (notification)
            continue; // notifications/initialized, cancelled...
        if (method == "initialize") {
            const std::string version = (*message)["params"]["protocolVersion"].String();
            Value result;
            result.Set("protocolVersion", version.empty() ? "2025-06-18" : version)
                .Set("capabilities", Value(Value::Object{{"tools", Value(Value::Object{})}}))
                .Set("serverInfo", Value(Value::Object{{"name", "pictur"}, {"version", "1.0"}}))
                .Set("instructions", kInstructions);
            Respond(id, std::move(result));
        } else if (method == "ping") {
            Respond(id, Value(Value::Object{}));
        } else if (method == "tools/list") {
            Respond(id, Value(Value::Object{{"tools", Tools()}}));
        } else if (method == "tools/call") {
            const Value& params = (*message)["params"];
            Respond(id, CallTool(client, params["name"].String(), params["arguments"], next));
        } else {
            Fail(id, -32601, "Method not found: " + method);
        }
    }
    return 0;
}

} // namespace pictur::mcp
