// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The remote control's requests (see app/Remote.hpp), carried out on the running Pictur: what is open, new images,
// snapshots, SVG painted on the current layer, colours, undo, the tools' options and strokes with any tool.
// Requests run one after another between frames; a stroke takes a frame for every few points, as a mouse would.
//
// A request: {"id": 1, "tool": "stroke", "args": {...}}. Its reply: {"id": 1, "ok": true, "text": "...", "png": "<base64>"}
// (png only for snapshots; on failure ok is false and text says why).

#include "app/Json.hpp"
#include "doc/Selection.hpp"

#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace pictur::ui {

class App;

class RemoteControl {
public:
    using Send = std::function<void(const std::string& line)>;
    RemoteControl(App& app, Send send) : app_(app), send_(std::move(send)) {}

    void Request(const std::string& line);
    void Update(); // once a frame
    bool Stroking() const { return stroke_.active; } // a stroke is being drawn (the real mouse leaves the canvas alone)
    bool Busy() const { return stroke_.active || !queue_.empty(); }

private:
    void Run(const json::Value& request);
    void Reply(const json::Value& id, bool ok, const std::string& text, const std::string& png = {});

    json::Value Info() const;
    void NewImage(const json::Value& id, const json::Value& args);
    void Snapshot(const json::Value& id, const json::Value& args);
    void PaintSvg(const json::Value& id, const json::Value& args);
    void SetColors(const json::Value& id, const json::Value& args);
    void Undo(const json::Value& id, const json::Value& args);
    void ToolOptions(const json::Value& id, const json::Value& args);
    void StartStroke(const json::Value& id, const json::Value& args);
    // Selects a tool by id (and sets its options); "" on success, else why not.
    std::string UseTool(const std::string& tool, const json::Value& options);

    App& app_;
    Send send_;
    std::deque<std::string> queue_;
    struct Stroke {
        bool active = false, pressed = false, right = false;
        json::Value id;
        void* image = nullptr; // WindowManager::Image*
        std::vector<doc::PointF> points;
        size_t next = 0;
        int perFrame = 4;
    } stroke_;
};

} // namespace pictur::ui
