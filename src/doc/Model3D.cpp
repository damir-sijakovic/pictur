// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Model3D.hpp"

#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string_view>

namespace pictur::doc {

namespace {

// The last part of a path as an .obj or .mtl names it (either slash; quotes taken off).
std::string BaseName(std::string_view ref)
{
    while (!ref.empty() && (ref.back() == ' ' || ref.back() == '\t' || ref.back() == '\r' || ref.back() == '"'))
        ref.remove_suffix(1);
    while (!ref.empty() && (ref.front() == ' ' || ref.front() == '"'))
        ref.remove_prefix(1);
    const size_t slash = ref.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? ref : ref.substr(slash + 1));
}

std::string Lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The file a reference names, among the model's files (by name, then ignoring case).
const std::string* FindFile(const Model3D& m, std::string_view ref)
{
    const std::string base = BaseName(ref);
    for (const auto& [name, bytes] : m.files)
        if (name == base)
            return &bytes;
    const std::string lower = Lower(base);
    for (const auto& [name, bytes] : m.files)
        if (Lower(name) == lower)
            return &bytes;
    return nullptr;
}

std::string_view Trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

// Splits text into lines, calling f(keyword, rest) for each that is not empty or a comment.
template <typename F>
void ForLines(const std::string& text, F f)
{
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos)
            end = text.size();
        std::string_view line = Trim(std::string_view(text).substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line.front() == '#')
            continue;
        const size_t space = line.find_first_of(" \t");
        f(line.substr(0, space), space == std::string_view::npos ? std::string_view() : Trim(line.substr(space)));
    }
}

// Reads up to n numbers from s.
int Floats(std::string_view s, float* out, int n)
{
    std::string buf(s);
    const char* p = buf.c_str();
    int k = 0;
    while (k < n) {
        char* end = nullptr;
        const float v = std::strtof(p, &end);
        if (end == p)
            break;
        out[k++] = v;
        p = end;
    }
    return k;
}

// A texture statement's file name: after its options (-o 0 0 0, -clamp on, ...), the rest of the line.
std::string MapFile(std::string_view rest)
{
    std::istringstream in{std::string(rest)};
    std::vector<std::string> words{std::istream_iterator<std::string>(in), {}};
    size_t i = 0;
    while (i < words.size() && words[i].size() > 1 && words[i][0] == '-') {
        ++i; // the option, then its arguments: numbers, on / off, or a channel letter
        while (i + 1 < words.size()) {
            const std::string& w = words[i];
            char* end = nullptr;
            std::strtod(w.c_str(), &end);
            if ((end && *end == '\0' && !w.empty()) || w == "on" || w == "off" || (w.size() == 1 && std::isalpha(static_cast<unsigned char>(w[0]))))
                ++i;
            else
                break;
        }
    }
    std::string name;
    for (; i < words.size(); ++i)
        name += (name.empty() ? "" : " ") + words[i];
    return name;
}

std::shared_ptr<const SkinImage> DecodeImage(const std::string& bytes)
{
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()), &w, &h, &n, 4);
    if (!data)
        return nullptr;
    auto image = std::make_shared<SkinImage>();
    image->width = w, image->height = h;
    image->px.resize(size_t(w) * h);
    std::copy(data, data + size_t(w) * h * 4, reinterpret_cast<unsigned char*>(image->px.data()));
    stbi_image_free(data);
    return image;
}

void ReadMtl(Model3D& m, const std::string& text, std::map<std::string, int>& byName)
{
    ModelMaterial* cur = nullptr;
    ForLines(text, [&](std::string_view key, std::string_view rest) {
        if (key == "newmtl") {
            const std::string name(rest);
            const auto it = byName.find(name);
            if (it != byName.end()) {
                cur = &m.materials[size_t(it->second)];
            } else {
                byName[name] = int(m.materials.size());
                m.materials.push_back({});
                cur = &m.materials.back();
                cur->name = name;
            }
            return;
        }
        if (!cur)
            return;
        if (key == "Kd")
            Floats(rest, cur->kd, 3);
        else if (key == "Ks")
            Floats(rest, cur->ks, 3);
        else if (key == "Ns")
            Floats(rest, &cur->ns, 1);
        else if (key == "d")
            Floats(rest, &cur->d, 1);
        else if (key == "Tr") {
            float tr = 0;
            if (Floats(rest, &tr, 1))
                cur->d = 1 - tr;
        } else if (key == "map_Kd") {
            const std::string file = MapFile(rest);
            if (const std::string* bytes = file.empty() ? nullptr : FindFile(m, file))
                cur->texture = DecodeImage(*bytes);
            if (!cur->texture && !file.empty())
                m.missing.push_back(BaseName(file));
        }
    });
}

} // namespace

const char* ModelShadingName(int shading)
{
    static const char* const names[] = {"Smooth", "Flat", "Toon", "Clay", "Wireframe"};
    return names[std::clamp(shading, 0, kModelShadings - 1)];
}

bool BuildModel3D(Model3D& m, std::string& error)
{
    m.vertices.clear(), m.ranges.clear(), m.materials.clear(), m.missing.clear();
    if (m.files.empty()) {
        error = "No model.";
        return false;
    }
    const std::string& obj = m.files.front().second;
    std::map<std::string, int> byName;

    // First the materials (mtllib may come anywhere), then the geometry.
    ForLines(obj, [&](std::string_view key, std::string_view rest) {
        if (key != "mtllib")
            return;
        // Usually one name; several are separated by spaces (a name with spaces is taken whole when it is there).
        if (const std::string* mtl = FindFile(m, rest)) {
            ReadMtl(m, *mtl, byName);
            return;
        }
        std::istringstream in{std::string(rest)};
        for (std::string name; in >> name;) {
            if (const std::string* mtl = FindFile(m, name))
                ReadMtl(m, *mtl, byName);
            else
                m.missing.push_back(BaseName(name));
        }
    });

    std::vector<float> pos, tex, nor;
    struct Corner {
        int v, t, n;
    };
    struct Face {
        int material;
        Corner c[3];
    };
    std::vector<Face> faces;
    int material = -1;
    std::vector<Corner> poly;
    ForLines(obj, [&](std::string_view key, std::string_view rest) {
        if (key == "v") {
            float p[3] = {};
            Floats(rest, p, 3);
            pos.insert(pos.end(), p, p + 3);
        } else if (key == "vt") {
            float t[2] = {};
            Floats(rest, t, 2);
            tex.insert(tex.end(), t, t + 2);
        } else if (key == "vn") {
            float n[3] = {};
            Floats(rest, n, 3);
            nor.insert(nor.end(), n, n + 3);
        } else if (key == "usemtl") {
            const auto it = byName.find(std::string(rest));
            if (it != byName.end()) {
                material = it->second;
            } else {
                byName[std::string(rest)] = material = int(m.materials.size());
                m.materials.push_back({});
                m.materials.back().name = std::string(rest);
            }
        } else if (key == "f") {
            poly.clear();
            const int nv = int(pos.size() / 3), nt = int(tex.size() / 2), nn = int(nor.size() / 3);
            size_t i = 0;
            while (i < rest.size()) {
                while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t'))
                    ++i;
                if (i >= rest.size())
                    break;
                size_t end = rest.find_first_of(" \t", i);
                if (end == std::string_view::npos)
                    end = rest.size();
                const std::string word(rest.substr(i, end - i));
                i = end;
                // v, v/t, v//n or v/t/n; negative counts back from the last one so far.
                int idx[3] = {0, 0, 0};
                const char* p = word.c_str();
                for (int k = 0; k < 3 && *p; ++k) {
                    char* e = nullptr;
                    const long value = std::strtol(p, &e, 10);
                    if (e != p)
                        idx[k] = int(value);
                    p = e;
                    if (*p != '/')
                        break;
                    ++p;
                }
                auto fix = [](int index, int count) { return index > 0 ? index - 1 : index < 0 ? count + index : -1; };
                Corner c{fix(idx[0], nv), fix(idx[1], nt), fix(idx[2], nn)};
                if (c.v < 0 || c.v >= nv)
                    continue;
                if (c.t >= nt)
                    c.t = -1;
                if (c.n >= nn)
                    c.n = -1;
                poly.push_back(c);
            }
            for (size_t k = 2; k < poly.size(); ++k)
                faces.push_back({material, {poly[0], poly[k - 1], poly[k]}});
        }
    });
    if (faces.empty()) {
        error = "The model has no faces.";
        return false;
    }

    // Normals for corners that have none: the area-weighted average of the faces round the vertex that meet this
    // face at less than 60 degrees (so curved surfaces are smooth and edges such as a box's stay sharp).
    auto P = [&](int v) { return &pos[size_t(v) * 3]; };
    std::vector<float> faceNormal(faces.size() * 3, 0.f); // area-weighted (length = twice the area)
    std::vector<float> smooth(faces.size() * 9, 0.f);      // per face corner
    const bool needSmooth = std::any_of(faces.begin(), faces.end(), [](const Face& f) { return f.c[0].n < 0 || f.c[1].n < 0 || f.c[2].n < 0; });
    if (needSmooth) {
        const size_t nv = pos.size() / 3;
        std::vector<int> start(nv + 1, 0), list;
        for (size_t f = 0; f < faces.size(); ++f) {
            const Face& face = faces[f];
            const float *a = P(face.c[0].v), *b = P(face.c[1].v), *c = P(face.c[2].v);
            const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            float* n = &faceNormal[f * 3];
            n[0] = u[1] * w[2] - u[2] * w[1], n[1] = u[2] * w[0] - u[0] * w[2], n[2] = u[0] * w[1] - u[1] * w[0];
            for (const Corner& k : face.c)
                ++start[size_t(k.v) + 1];
        }
        for (size_t v = 0; v < nv; ++v)
            start[v + 1] += start[v];
        list.resize(size_t(start[nv]));
        std::vector<int> fill(start.begin(), start.end() - 1);
        for (size_t f = 0; f < faces.size(); ++f)
            for (const Corner& k : faces[f].c)
                list[size_t(fill[size_t(k.v)]++)] = int(f);
        auto unit = [&](size_t f, float* out) {
            const float* n = &faceNormal[f * 3];
            const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            for (int j = 0; j < 3; ++j)
                out[j] = l > 0 ? n[j] / l : 0.f;
        };
        constexpr float kCrease = 0.5f; // cos 60 degrees
        for (size_t f = 0; f < faces.size(); ++f) {
            float mine[3];
            unit(f, mine);
            for (int c = 0; c < 3; ++c) {
                const int v = faces[f].c[c].v;
                float sum[3] = {0, 0, 0};
                for (int k = start[size_t(v)]; k < start[size_t(v) + 1]; ++k) {
                    const size_t g = size_t(list[size_t(k)]);
                    float other[3];
                    unit(g, other);
                    if (mine[0] * other[0] + mine[1] * other[1] + mine[2] * other[2] >= kCrease)
                        for (int j = 0; j < 3; ++j)
                            sum[j] += faceNormal[g * 3 + j];
                }
                const float l = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
                for (int j = 0; j < 3; ++j)
                    smooth[f * 9 + size_t(c) * 3 + j] = l > 0 ? sum[j] / l : mine[j];
            }
        }
    }

    // Grouped by material (a material's triangles drawn in one go).
    std::vector<size_t> order(faces.size());
    for (size_t f = 0; f < order.size(); ++f)
        order[f] = f;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return faces[a].material < faces[b].material; });
    m.vertices.reserve(faces.size() * 24);
    m.hasTexCoords = false;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const size_t fi : order) {
        const Face& f = faces[fi];
        if (m.ranges.empty() || m.ranges.back().material != f.material)
            m.ranges.push_back({f.material, int(m.vertices.size() / 8), 0});
        m.ranges.back().count += 3;
        for (int c = 0; c < 3; ++c) {
            const Corner& k = f.c[c];
            const float* p = P(k.v);
            const float* n = k.n >= 0 ? &nor[size_t(k.n) * 3] : &smooth[fi * 9 + size_t(c) * 3];
            float t[2] = {0, 0};
            if (k.t >= 0)
                t[0] = tex[size_t(k.t) * 2], t[1] = tex[size_t(k.t) * 2 + 1], m.hasTexCoords = true;
            m.vertices.insert(m.vertices.end(), {p[0], p[1], p[2], n[0], n[1], n[2], t[0], t[1]});
            for (int j = 0; j < 3; ++j)
                lo[j] = std::min(lo[j], p[j]), hi[j] = std::max(hi[j], p[j]);
        }
    }
    float r2 = 0;
    for (int j = 0; j < 3; ++j) {
        m.center[j] = (lo[j] + hi[j]) / 2;
        r2 += (hi[j] - lo[j]) * (hi[j] - lo[j]) / 4;
    }
    m.radius = r2 > 0 ? std::sqrt(r2) : 1.f;
    std::sort(m.missing.begin(), m.missing.end());
    m.missing.erase(std::unique(m.missing.begin(), m.missing.end()), m.missing.end());
    return true;
}

std::shared_ptr<const Model3D> LoadModel3D(const std::string& path, std::string& error)
{
    namespace fs = std::filesystem;
    auto read = [](const fs::path& p, std::string& out) {
        std::ifstream in(p, std::ios::binary);
        if (!in)
            return false;
        out.assign(std::istreambuf_iterator<char>(in), {});
        return true;
    };
    auto m = std::make_shared<Model3D>();
    std::string obj;
    if (!read(path, obj)) {
        error = "Could not read " + path;
        return nullptr;
    }
    const fs::path dir = fs::path(path).parent_path();
    m->name = fs::path(path).filename().string();
    m->files.push_back({m->name, std::move(obj)});

    // A file the model names: as written (from its folder), else by its name alone there, ignoring case.
    auto add = [&](std::string_view ref) {
        const std::string base = BaseName(ref);
        if (base.empty() || std::any_of(m->files.begin(), m->files.end(), [&](const auto& f) { return Lower(f.first) == Lower(base); }))
            return;
        std::string rel(ref);
        std::replace(rel.begin(), rel.end(), '\\', '/');
        std::string bytes;
        if (read(dir / rel, bytes) || read(dir / base, bytes)) {
            m->files.push_back({base, std::move(bytes)});
            return;
        }
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (Lower(e.path().filename().string()) == Lower(base) && read(e.path(), bytes)) {
                m->files.push_back({base, std::move(bytes)});
                return;
            }
    };
    ForLines(m->files.front().second, [&](std::string_view key, std::string_view rest) {
        if (key != "mtllib")
            return;
        add(rest);
        std::istringstream in{std::string(rest)};
        for (std::string name; in >> name;)
            add(name);
        // Not there: the .mtl named as the model is (some exports name a file that was later renamed), kept under
        // the name the model asks for.
        const std::string base = BaseName(rest);
        if (std::none_of(m->files.begin(), m->files.end(), [&](const auto& f) { return Lower(f.first) == Lower(base); })) {
            std::string bytes;
            if (read(dir / (fs::path(path).stem().string() + ".mtl"), bytes))
                m->files.push_back({base, std::move(bytes)});
        }
    });
    for (size_t i = 1; i < m->files.size(); ++i) {
        const std::string mtl = m->files[i].second; // a copy: add() may grow the list
        ForLines(mtl, [&](std::string_view key, std::string_view rest) {
            if (key == "map_Kd")
                add(MapFile(rest));
        });
    }
    if (!BuildModel3D(*m, error))
        return nullptr;
    return m;
}

std::string ModelViewKey(const ModelView& v)
{
    return std::format("{} {} {} {} {} {} {} {} {} {} {} {} {} {}", v.yaw, v.pitch, v.roll, v.zoom, v.panX, v.panY, v.lens, v.lightAngle,
        v.lightHeight, v.light, v.ambient, v.shine, v.shading, v.outline);
}

IRect PaintModelLayer(Document& doc, const std::vector<Rgba>& original, const std::vector<Rgba>& model)
{
    const int w = doc.Width(), h = doc.Height();
    Layer& layer = doc.Current();
    if (int(original.size()) != w * h || int(model.size()) != w * h)
        return {};
    layer.px = original;
    const std::vector<uint8_t>& sel = doc.SelectionMask();
    const bool masked = doc.HasSelection() && int(sel.size()) == w * h;
    int x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            int a = model[i].a;
            if (masked)
                a = a * sel[i] / 255;
            if (a == 0)
                continue;
            const Rgba s = model[i], d = original[i];
            Rgba& o = layer.px[i];
            if (layer.lockAlpha) {
                // The layer's transparency kept: the colours mixed in where it has some.
                o = {uint8_t((s.r * a + d.r * (255 - a)) / 255), uint8_t((s.g * a + d.g * (255 - a)) / 255),
                    uint8_t((s.b * a + d.b * (255 - a)) / 255), d.a};
            } else {
                const int da = d.a * (255 - a) / 255, oa = a + da;
                o = {uint8_t((s.r * a + d.r * da) / oa), uint8_t((s.g * a + d.g * da) / oa), uint8_t((s.b * a + d.b * da) / oa), uint8_t(oa)};
            }
            x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
        }
    const IRect changed = x1 > x0 ? IRect{x0, y0, x1, y1} : IRect{};
    doc.Invalidate(doc.Bounds());
    return changed;
}

} // namespace pictur::doc
