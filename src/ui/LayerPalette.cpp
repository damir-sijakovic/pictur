// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/LayerPalette.hpp"

#include "doc/Skin.hpp"
#include "gfx/SvgTree.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>

namespace pictur::ui {

namespace {

constexpr float kDragThreshold = 4;

// The tree lines before a row (drawn by the "tree-lines" painter), as in PSP: one column per level; pipes[c] says an
// ancestor's line goes on past this row in column c; the last column has the row's own branch (├, or └ when it is the
// last of its siblings) with its fold box, if it has one ("fold" its key), on the line.
std::string TreeCell(const std::vector<bool>& pipes, bool last, const char* fold = nullptr, bool open = false, const char* tip = "")
{
    std::string bits;
    for (const bool p : pipes)
        bits += p ? '1' : '0';
    const int cols = int(pipes.size()) + 1;
    const std::string box = fold ? std::format(R"(<div class="lfold" fold="{}" tip="{}" style="left: {}px;">{}</div>)", fold, tip, cols * 14 - 12, open ? "-" : "+")
                                 : std::string();
    return std::format(R"(<div class="ltree" paint="tree-lines" pipes="{}" last="{}" style="width: {}px;">{}</div>)", bits, last ? 1 : 0, cols * 14, box);
}

// A skin layer's object rows as they show: names, which are hidden, which is chosen.
std::string SkinRows(const doc::Layer& l)
{
    std::string out = std::format("sel{}:", l.selectedSkin);
    for (size_t i = 0; i < l.skins.size(); ++i)
        out += doc::SkinObjectName(l, int(i)) + (l.skins[i].visible ? "/" : "-/");
    return out;
}

// What the rows show; they are rebuilt only when this changes.
std::string Signature(doc::Document* d)
{
    std::string sig;
    if (d)
        for (int i = 0; i < d->LayerCount(); ++i) {
            const doc::Layer& l = d->Layers()[size_t(i)];
            sig += std::format("{}|{}|{}|{}|{}|{}|{}|{}|{}|{}{}{}{};", l.name, l.visible, int(std::lround(l.opacity * 100)), int(l.blend), l.lockAlpha,
                i == d->CurrentIndex(), int(l.kind), l.kind == doc::LayerKind::Vector ? std::hash<std::string>{}(l.markup) : l.skins.size(),
                l.kind == doc::LayerKind::Skin ? SkinRows(l) : l.selectedObject,
                l.HasMask(), l.maskSwapped, l.maskEnabled, l.maskInverted);
        }
    return sig;
}

} // namespace

LayerPalette::LayerPalette(Rml::ElementDocument* doc, Host host) : doc_(doc), host_(std::move(host)) {}

bool LayerPalette::Unfolded(const doc::Document* d, int layer, const std::string& path) const
{
    const auto it = unfolded_.find(d);
    return it != unfolded_.end() && it->second.contains(std::format("{}#{}", layer, path));
}

std::string LayerPalette::Shown(doc::Document* d) const
{
    std::string sig = Signature(d);
    if (const auto it = unfolded_.find(d); it != unfolded_.end())
        for (const std::string& k : it->second)
            sig += "+" + k;
    return sig;
}

std::string LayerPalette::ShownKey(doc::Document* d) const
{
    return Shown(d) + std::format("#tab{}", tab_);
}

int LayerPalette::RowIndex(Rml::Element* el) const
{
    for (; el; el = el->GetParentNode())
        if (el->HasAttribute("layer"))
            return el->GetAttribute<int>("layer", -1);
    return -1;
}

void LayerPalette::Refresh()
{
    doc::Document* d = host_.document();
    Rml::Element* list = doc_->GetElementById("layer-list");
    Rml::Element* props = doc_->GetElementById("layer-props");
    if (!list || !props)
        return;

    const std::string sig = ShownKey(d);
    if (sig == shown_)
        return;
    shown_ = sig;
    // The properties tabs: layer, mask, group links.
    Rml::ElementList tabs;
    doc_->QuerySelectorAll(tabs, "#pal-layers tab[ltab]");
    for (Rml::Element* t : tabs)
        t->SetClass("sel", t->GetAttribute<int>("ltab", 0) == tab_);

    std::string left, right;
    if (d) {
        for (int i = d->LayerCount() - 1; i >= 0; --i) {
            const doc::Layer& l = d->Layers()[size_t(i)];
            const bool current = i == d->CurrentIndex();
            // The layer type: raster dots, </> for an HTML layer, a vector mark for a vector (SVG) layer.
            // A vector layer folds open to its objects ([+] / [-] before its icon).
            const bool vector = l.kind == doc::LayerKind::Vector, skin = l.kind == doc::LayerKind::Skin;
            const std::vector<SvgObject> objects = vector ? SvgObjects(l.markup) : std::vector<SvgObject>{};
            const bool open = (vector || skin) && Unfolded(d, i, "");
            const bool foldable = (vector && !objects.empty()) || (skin && !l.skins.empty());
            const std::string tree = TreeCell({}, i == 0, foldable ? "" : nullptr, open, "Show or hide the layer's objects");
            left += std::format(R"(<div class="layer-row{}" layer="{}">{}{})"
                                R"(<div class="lcell"><div class="lname" status="Click to select the layer, drag to change the layer order, double click for properties.">{}</div>)"
                                R"({}<div class="leye{}" icon="eyeglass" tip="Layer Visibility Toggle" status="Show or hide this layer."><div class="lx" icon="x"/></div></div></div>)",
                current ? " sel" : "", i, tree,
                l.kind == doc::LayerKind::Html     ? R"(<div class="ldots" icon="code" style="icon-size: 14; color: #0060c0;"/>)"
                : l.kind == doc::LayerKind::Vector ? R"(<div class="ldots" icon="vector" style="icon-size: 14; color: #b04000;"/>)"
                : l.kind == doc::LayerKind::Shader ? R"(<div class="ldots" icon="wand" style="icon-size: 14; color: #7030a0;"/>)"
                : l.kind == doc::LayerKind::Skin   ? R"(<div class="ldots" icon="app-window" style="icon-size: 14; color: #007070;"/>)"
                                                   : R"(<div class="ldots" paint="layer-raster"/>)",
                Escape(l.name),
                // The mask: framed while it is what gets painted.
                l.HasMask() ? std::format(R"(<div class="lmask{}" icon="mask" tip="Layer Mask" status="{}"/>)", l.maskSwapped ? " on" : "",
                                  l.maskSwapped ? "Painting the mask (black hides, white shows). Click the layer name to paint the layer."
                                                : "Click to paint the mask: black hides the layer, white shows it.")
                            : std::string(),
                l.visible ? "" : " hidden");
            if (tab_ == 1) {
                // Mask tab: the mask switched on or off, and inverted.
                right += l.HasMask()
                    ? std::format(R"(<div class="lprop-row" layer="{}"><div class="lmeye{}" icon="eye" tip="Mask On / Off" status="Switch the mask off to see the whole layer, or on again."><div class="lx" icon="x"/></div>)"
                                  R"(<div class="lminv{}" icon="arrows-exchange" tip="Invert Mask" status="Swap what the mask shows and hides (black shows, white hides)."/>{}</div>)",
                          i, l.maskEnabled ? "" : " off", l.maskInverted ? " on" : "",
                          // Merging needs pixels of the layer's own (markup layers are drawn again from their markup).
                          l.kind == doc::LayerKind::Raster
                              ? R"(<div class="lmmerge" icon="layers-subtract" tip="Merge Mask" status="Make the mask part of the layer: what it hides becomes transparent, and the mask goes."/>)"
                              : "")
                    : std::format(R"(<div class="lprop-row" layer="{}"/>)", i);
                if (!open)
                    continue;
            } else if (tab_ == 2) {
                right += std::format(R"(<div class="lprop-row" layer="{}"/>)", i);
                if (!open)
                    continue;
            } else {
                right += std::format(R"x(<div class="lprop-row" layer="{}"><div class="lopacity" paint="opacity-ramp" value="{}" tip="Layer Opacity (0 - 100%)" status="Drag to change the opacity of this layer."/>)x"
                                     R"(<div class="lblend" tip="Layer Blend Mode" status="Choose how this layer blends with the layers below.">{}</div><div class="lblend-arrow"/>)"
                                     R"(<div class="llock{}" icon="{}" tip="Lock Transparency" status="Lock the transparency of this layer."/></div>)",
                    i, int(std::lround(l.opacity * 100)), doc::BlendModeName(l.blend), l.lockAlpha ? " on" : "", l.lockAlpha ? "lock" : "lock-open-off");
            }
            if (!open)
                continue;
            // A skin layer's objects, the topmost first: dragged to change their order.
            if (skin) {
                for (int k = int(l.skins.size()) - 1; k >= 0; --k) {
                    left += std::format(R"(<div class="layer-row obj-row{}" layer="{}" skin="{}">{})"
                                        R"(<div class="ldots" icon="app-window" style="icon-size: 12; color: #007070;"/><div class="lcell">)"
                                        R"(<div class="lname" status="Click to choose the object; drag it up or down to change the order.">{}</div>)"
                                        R"(<div class="leye{}" icon="eyeglass" tip="Object Visibility Toggle" status="Show or hide this object."><div class="lx" icon="x"/></div></div></div>)",
                        l.selectedSkin == k ? " osel" : "", i, k, TreeCell({i != 0}, k == 0), Escape(doc::SkinObjectName(l, k)),
                        l.skins[size_t(k)].visible ? "" : " hidden");
                    right += std::format(R"(<div class="lprop-row" layer="{}" skin="{}"/>)", i, k);
                }
                continue;
            }
            // The objects, top of the drawing first (SVG draws later elements on top), each group's members under it.
            std::vector<const SvgObject*> shown;
            std::vector<std::string> closedGroups;
            for (const SvgObject& o : objects) {
                const bool inClosed = std::any_of(closedGroups.begin(), closedGroups.end(), [&](const std::string& g) { return o.path.starts_with(g + "/"); });
                if (inClosed)
                    continue;
                shown.push_back(&o);
                if (o.hasChildren && !Unfolded(d, i, o.path))
                    closedGroups.push_back(o.path);
            }
            // Reverse the order within each parent, keeping members under their group.
            // pipes: the lines of the levels above going on past these rows (the layer's own while layers follow).
            std::function<void(const std::string&, int, std::vector<bool>)> emit = [&](const std::string& parent, int depth, std::vector<bool> pipes) {
                std::vector<const SvgObject*> kids;
                for (const SvgObject* o : shown) {
                    const size_t slash = o->path.rfind('/');
                    const std::string p = slash == std::string::npos ? std::string() : o->path.substr(0, slash);
                    if (p == parent && o->depth == depth)
                        kids.push_back(o);
                }
                for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
                    const SvgObject& o = **it;
                    const bool last = it + 1 == kids.rend();
                    const bool groupOpen = o.hasChildren && Unfolded(d, i, o.path);
                    left += std::format(R"(<div class="layer-row obj-row{}" layer="{}" obj="{}">{})"
                                        R"(<div class="ldots" paint="svg-object" kind="{}"/><div class="lcell"><div class="lname" status="Click to choose the object.">{}</div>)"
                                        R"(<div class="leye{}" icon="eyeglass" tip="Object Visibility Toggle" status="Show or hide this object."><div class="lx" icon="x"/></div></div></div>)",
                        l.selectedObject == o.path ? " osel" : "", i, o.path,
                        TreeCell(pipes, last, o.hasChildren ? o.path.c_str() : nullptr, groupOpen, "Show or hide the group's objects"), o.kind, Escape(o.name),
                        o.visible ? "" : " hidden");
                    right += std::format(R"(<div class="lprop-row" layer="{}" obj="{}"/>)", i, o.path);
                    if (groupOpen) {
                        std::vector<bool> below = pipes;
                        below.push_back(!last);
                        emit(o.path, depth + 1, below);
                    }
                }
            };
            emit("", 0, {i != 0});
        }
    }
    list->SetInnerRML(left);
    props->SetInnerRML(right);
}

void LayerPalette::StartRename()
{
    doc::Document* d = host_.document();
    if (!d || d->Current().kind != doc::LayerKind::Vector || d->Current().selectedObject.empty())
        return;
    if (Renaming())
        EndRename(false);
    const int layer = d->CurrentIndex();
    const std::string path = d->Current().selectedObject;
    std::string name;
    for (const SvgObject& o : SvgObjects(d->Current().markup))
        if (o.path == path)
            name = o.name;
    // Its row's name as a text box, the name chosen to type over.
    Rml::ElementList rows;
    doc_->QuerySelectorAll(rows, "#layer-list .obj-row");
    for (Rml::Element* row : rows) {
        if (row->GetAttribute<int>("layer", -1) != layer || Attr(row, "obj") != path)
            continue;
        Rml::Element* label = row->QuerySelector(".lname");
        if (!label)
            return;
        label->SetInnerRML(std::format(R"(<input type="text" class="text lrename" id="obj-rename" value="{}"/>)", Escape(name)));
        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("obj-rename"))) {
            input->Focus();
            input->SetSelectionRange(0, int(input->GetValue().size()));
        }
        renameLayer_ = layer;
        renamePath_ = path;
        renameFocused_ = false;
        return;
    }
}

void LayerPalette::RenameKey(bool keep)
{
    EndRename(keep);
}

void LayerPalette::EndRename(bool keep)
{
    if (!Renaming())
        return;
    const int layer = renameLayer_;
    const std::string path = renamePath_;
    std::string name;
    if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("obj-rename")))
        name = input->GetValue();
    renameLayer_ = -1;
    renamePath_.clear();
    const size_t a = name.find_first_not_of(" \t"), z = name.find_last_not_of(" \t");
    name = a == std::string::npos ? std::string() : name.substr(a, z - a + 1);
    doc::Document* d = host_.document();
    if (keep && d && layer < d->LayerCount() && !name.empty()) {
        doc::Layer& l = d->Layers()[size_t(layer)];
        SvgObjectStyle style;
        if (l.kind == doc::LayerKind::Vector && GetSvgObjectStyle(l.markup, path, style) && style.name != name) {
            // The new name as the object's id (as Vector Properties' Name), as it is: nothing else changes.
            SvgStyleChange change;
            change.style = style;
            change.style.name = name;
            std::string svg = l.markup;
            if (SetSvgObjectStyle(svg, path, change)) {
                d->PushStructureUndo("Rename");
                d->Layers()[size_t(layer)].markup = std::move(svg);
                d->modified = true;
            }
        }
    }
    shown_.clear(); // the row as a row again
    Refresh();
    host_.changed();
}

void LayerPalette::Update()
{
    // Renaming: its box let go of (clicked elsewhere) keeps the name; the box gone (the list made again) ends it.
    if (Renaming()) {
        Rml::Element* input = doc_->GetElementById("obj-rename");
        if (!input) {
            renameLayer_ = -1;
            renamePath_.clear();
        } else if (doc_->GetContext()->GetFocusElement() == input) {
            renameFocused_ = true;
        } else if (renameFocused_) {
            EndRename(true);
        }
    }
    // The two halves scroll together.
    Rml::Element* list = doc_->GetElementById("layer-list");
    Rml::Element* props = doc_->GetElementById("layer-props");
    if (list && props && props->GetScrollTop() != list->GetScrollTop())
        props->SetScrollTop(list->GetScrollTop());
}

void LayerPalette::SetOpacityFromMouse(float x)
{
    doc::Document* d = host_.document();
    if (!d || !opacityBar_ || dragLayer_ < 0 || dragLayer_ >= d->LayerCount())
        return;
    const float bx = Pos(opacityBar_).x, bw = Size(opacityBar_).x;
    const int value = std::clamp(int(std::lround((x - bx) / std::max(1.f, bw) * 100)), 0, 100);
    doc::Layer& l = d->Layers()[size_t(dragLayer_)];
    if (int(std::lround(l.opacity * 100)) == value)
        return;
    l.opacity = float(value) / 100.f;
    d->LayersChanged();
    d->modified = true;
    // Update just the bar while dragging; keeping what is shown in step stops a rebuild under the mouse (which
    // would replace the bar being dragged).
    opacityBar_->SetAttribute("value", value);
    shown_ = ShownKey(d);
    host_.changed();
}

bool LayerPalette::OnMouseDown(Rml::Event& event, Rml::Vector2f mouse)
{
    Rml::Element* target = event.GetTargetElement();
    if (!IsInside(target, doc_->GetElementById("pal-layers")))
        return false;
    if (Rml::Element* tab = Closest(target, "ltab")) {
        tab_ = std::clamp(tab->GetAttribute<int>("ltab", 0), 0, 2);
        Refresh();
        return true;
    }
    doc::Document* d = host_.document();
    const int layer = RowIndex(target);
    if (!d || layer < 0 || layer >= d->LayerCount())
        return false;
    const int button = event.GetParameter<int>("button", 0);
    doc::Layer& l = d->Layers()[size_t(layer)];

    // Fold boxes open and close a vector layer or a group.
    if (Rml::Element* fold = ClosestClass(target, "lfold")) {
        const std::string key = std::format("{}#{}", layer, Attr(fold, "fold"));
        auto& set = unfolded_[d];
        if (!set.erase(key))
            set.insert(key);
        Refresh();
        return true;
    }
    // Skin object rows: show / hide it, or choose it (and drag it up or down).
    if (Rml::Element* row = ClosestClass(target, "obj-row"); row && row->HasAttribute("skin")) {
        const int k = row->GetAttribute<int>("skin", -1);
        if (k < 0 || k >= int(l.skins.size()))
            return true;
        if (ClosestClass(target, "leye")) {
            d->PushStructureUndo("Object View");
            d->Layers()[size_t(layer)].skins[size_t(k)].visible = !d->Layers()[size_t(layer)].skins[size_t(k)].visible;
            const int current = d->CurrentIndex();
            doc::RenderSkinLayer(*d, layer);
            d->SetCurrent(current);
            host_.changed();
            return true;
        }
        if (d->CurrentIndex() != layer)
            d->SetCurrent(layer);
        l.selectedSkin = k;
        host_.changed();
        if (host_.skinChosen)
            host_.skinChosen();
        drag_ = Drag::SkinReorder;
        dragLayer_ = layer;
        dragSkin_ = k;
        dragStart_ = mouse;
        dragStarted_ = false;
        dropTarget_ = -1;
        return true;
    }
    // Object rows: choose the object, or show / hide it.
    if (Rml::Element* row = ClosestClass(target, "obj-row")) {
        const std::string path = Attr(row, "obj");
        if (ClosestClass(target, "leye")) {
            const bool hidden = ClosestClass(target, "leye")->IsClassSet("hidden");
            d->PushStructureUndo("Object View");
            if (SetSvgObjectVisible(l.markup, path, hidden)) {
                d->modified = true;
                host_.changed();
            }
            return true;
        }
        if (d->CurrentIndex() != layer)
            d->SetCurrent(layer);
        l.selectedObject = path;
        // Mark the rows in place: rebuilding them would lose a double click (Vector Properties) on the row.
        Rml::ElementList rows;
        doc_->QuerySelectorAll(rows, "#layer-list .layer-row");
        for (Rml::Element* r : rows) {
            const int i = r->GetAttribute<int>("layer", -1);
            if (r->IsClassSet("obj-row"))
                r->SetClass("osel", i == layer && Attr(r, "obj") == path);
            else
                r->SetClass("sel", i == layer);
        }
        shown_ = ShownKey(d);
        host_.changed();
        // Right-clicked: the object's menu, as in PSP.
        if (button == 1)
            host_.popup("m-obj-context", mouse.x, mouse.y);
        return true;
    }

    // The mask icon: paint the mask (of this layer, which becomes current).
    if (ClosestClass(target, "lmask")) {
        d->SetCurrent(layer);
        d->SetEditMask(true);
        host_.changed();
        return true;
    }
    if (ClosestClass(target, "lmmerge")) {
        d->SetCurrent(layer);
        d->PushStructureUndo("Merge Mask");
        d->MergeMask();
        host_.changed();
        return true;
    }
    if (ClosestClass(target, "lmeye") || ClosestClass(target, "lminv")) {
        const bool eye = ClosestClass(target, "lmeye") != nullptr;
        d->PushStructureUndo(eye ? "Mask On / Off" : "Invert Mask");
        if (eye)
            l.maskEnabled = !l.maskEnabled;
        else
            l.maskInverted = !l.maskInverted;
        d->LayersChanged();
        d->modified = true;
        host_.changed();
        return true;
    }
    // The layer's own row (not its view, lock or opacity): the layer itself chosen, not one of its objects (so Delete
    // takes all of them).
    if (!l.selectedObject.empty() && !ClosestClass(target, "leye") && !ClosestClass(target, "llock") && !target->IsClassSet("lopacity")) {
        l.selectedObject.clear();
        shown_.clear();
        host_.changed();
    }
    // The name: paint the layer itself again.
    if (ClosestClass(target, "lname") && layer == d->CurrentIndex() && d->EditingMask()) {
        d->SetEditMask(false);
        host_.changed();
    }
    if (ClosestClass(target, "leye")) {
        d->PushPropertiesUndo("Layer View");
        l.visible = !l.visible;
        d->LayersChanged();
        host_.changed();
        return true;
    }
    if (ClosestClass(target, "llock")) {
        d->PushPropertiesUndo("Lock Transparency");
        l.lockAlpha = !l.lockAlpha;
        host_.changed();
        return true;
    }
    if (target->IsClassSet("lopacity") && button == 0) {
        d->PushPropertiesUndo("Layer Opacity");
        drag_ = Drag::Opacity;
        dragLayer_ = layer;
        opacityBar_ = target;
        SetOpacityFromMouse(mouse.x);
        return true;
    }
    if (ClosestClass(target, "lblend") || ClosestClass(target, "lblend-arrow")) {
        popupLayer_ = layer;
        Rml::Element* blend = ClosestClass(target, "lprop-row")->QuerySelector(".lblend");
        const Rml::Vector2f p = Pos(blend), s = Size(blend);
        // Mark the layer's current mode in the popup.
        Rml::ElementList items;
        doc_->QuerySelectorAll(items, "#m-blend mi");
        for (Rml::Element* it : items)
            it->SetClass("current", it->GetAttribute<int>("mode", -1) == int(l.blend));
        host_.popup("m-blend", p.x + s.x, p.y + s.y);
        return true;
    }
    if (ClosestClass(target, "layer-row")) {
        if (d->CurrentIndex() != layer) {
            d->SetCurrent(layer);
            host_.changed();
        }
        if (button == 1) {
            host_.popup("m-layer-context", mouse.x, mouse.y);
            return true;
        }
        drag_ = Drag::Reorder;
        dragLayer_ = layer;
        dragStart_ = mouse;
        dragStarted_ = false;
        dropTarget_ = -1;
        return true;
    }
    return false;
}

bool LayerPalette::OnDoubleClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (!ClosestClass(target, "lname"))
        return false;
    if (Rml::Element* row = ClosestClass(target, "obj-row")) {
        if (row->HasAttribute("skin"))
            return true; // skin objects are set up in Tool Options
        // Objects open Vector Properties, as in PSP (text objects Text Entry).
        if (const int layer = RowIndex(target); layer >= 0 && host_.objectProperties)
            host_.objectProperties(layer, Attr(row, "obj"));
        return true;
    }
    const int layer = RowIndex(target);
    if (layer >= 0)
        host_.properties(layer);
    return layer >= 0;
}

void LayerPalette::ShowDropTarget(int target)
{
    if (target == dropTarget_)
        return;
    dropTarget_ = target;
    Rml::ElementList rows;
    doc_->QuerySelectorAll(rows, "#layer-list .layer-row");
    for (Rml::Element* r : rows) {
        if (r->IsClassSet("obj-row"))
            continue; // layers move among layers
        const int i = r->GetAttribute<int>("layer", -1);
        // Moving up drops above the target row, moving down below it.
        r->SetClass("drop-above", i == target && target > dragLayer_);
        r->SetClass("drop-below", i == target && target < dragLayer_);
    }
}

void LayerPalette::ShowSkinDropTarget(int target)
{
    if (target == dropTarget_)
        return;
    dropTarget_ = target;
    Rml::ElementList rows;
    doc_->QuerySelectorAll(rows, "#layer-list .layer-row");
    for (Rml::Element* r : rows) {
        const bool mine = r->HasAttribute("skin") && r->GetAttribute<int>("layer", -1) == dragLayer_;
        const int k = mine ? r->GetAttribute<int>("skin", -1) : -1;
        // Rows list the topmost first: moving up (a higher index) drops above the target row, down below it.
        r->SetClass("drop-above", mine && k == target && target > dragSkin_);
        r->SetClass("drop-below", mine && k == target && target < dragSkin_);
    }
}

void LayerPalette::OnMouseMove(Rml::Vector2f mouse)
{
    if (drag_ == Drag::Opacity) {
        SetOpacityFromMouse(mouse.x);
        return;
    }
    if (drag_ == Drag::SkinReorder) {
        if (!dragStarted_ && std::fabs(mouse.y - dragStart_.y) < kDragThreshold)
            return;
        dragStarted_ = true;
        // The object row of the same layer under the mouse (above or below them all: the first or last).
        Rml::ElementList rows;
        doc_->QuerySelectorAll(rows, "#layer-list .layer-row");
        int target = -1, first = -1, last = -1;
        float firstY = 0;
        for (Rml::Element* r : rows) {
            if (!r->HasAttribute("skin") || r->GetAttribute<int>("layer", -1) != dragLayer_)
                continue;
            const int k = r->GetAttribute<int>("skin", -1);
            const Rml::Vector2f p = Pos(r), s = Size(r);
            if (first < 0)
                first = k, firstY = p.y;
            last = k;
            if (mouse.y >= p.y && mouse.y < p.y + s.y)
                target = k;
        }
        if (target < 0 && first >= 0)
            target = mouse.y < firstY ? first : last;
        ShowSkinDropTarget(target == dragSkin_ ? -1 : target);
        return;
    }
    if (drag_ != Drag::Reorder)
        return;
    if (!dragStarted_ && std::fabs(mouse.y - dragStart_.y) < kDragThreshold)
        return;
    dragStarted_ = true;
    Rml::ElementList rows;
    doc_->QuerySelectorAll(rows, "#layer-list .layer-row");
    int target = -1;
    for (Rml::Element* r : rows) {
        const Rml::Vector2f p = Pos(r), s = Size(r);
        if (r->IsClassSet("obj-row"))
            continue;
        if (mouse.y >= p.y && mouse.y < p.y + s.y)
            target = r->GetAttribute<int>("layer", -1);
    }
    if (target < 0 && !rows.empty())
        target = mouse.y < Pos(rows.front()).y ? rows.front()->GetAttribute<int>("layer", -1) : rows.back()->GetAttribute<int>("layer", -1);
    ShowDropTarget(target == dragLayer_ ? -1 : target);
}

void LayerPalette::OnMouseUp()
{
    if (drag_ == Drag::SkinReorder) {
        if (doc::Document* d = host_.document(); d && dragStarted_ && dropTarget_ >= 0 && dragLayer_ < d->LayerCount()) {
            d->PushStructureUndo("Change Object Order");
            doc::MoveSkinObject(d->Layers()[size_t(dragLayer_)], dragSkin_, dropTarget_);
            const int current = d->CurrentIndex();
            doc::RenderSkinLayer(*d, dragLayer_);
            d->SetCurrent(current);
            host_.changed();
        }
        ShowSkinDropTarget(-1);
        drag_ = Drag::None;
        dragLayer_ = dragSkin_ = -1;
        return;
    }
    if (drag_ == Drag::Reorder && dragStarted_ && dropTarget_ >= 0) {
        if (doc::Document* d = host_.document()) {
            d->PushStructureUndo("Change Layer Order");
            d->MoveLayer(dragLayer_, dropTarget_);
            host_.changed();
        }
    }
    if (drag_ == Drag::Reorder)
        ShowDropTarget(-1);
    drag_ = Drag::None;
    dragLayer_ = -1;
    opacityBar_ = nullptr;
}

} // namespace pictur::ui
