#include "doc/PicturFile.hpp"

#include <jxl/decode.h>
#include <jxl/encode.h>
#include <jxl/thread_parallel_runner.h>
#include <stb_image.h>
#include <stb_image_write.h>
#include <zip.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <deque>
#include <format>
#include <map>
#include <sstream>
#include <thread>

namespace pictur::doc {

namespace {

constexpr const char* kMimeType = "application/x-pictur";
constexpr int kFormat = 1;
constexpr int kThumbnailSize = 256;

// ---- .conf text ----------------------------------------------------------------

std::string Escape(const std::string& s)
{
    std::string out;
    for (char c : s) {
        if (c == '\\')
            out += "\\\\";
        else if (c == '\n')
            out += "\\n";
        else if (c != '\r')
            out += c;
    }
    return out;
}

std::string Unescape(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            ++i;
            out += s[i] == 'n' ? '\n' : s[i];
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
        ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
        --b;
    return s.substr(a, b - a);
}

using Conf = std::map<std::string, std::string>;

Conf ParseConf(const std::string& text)
{
    Conf out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        const std::string t = Trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#')
            continue;
        const size_t eq = t.find('=');
        if (eq != std::string::npos)
            out[Trim(t.substr(0, eq))] = Unescape(Trim(t.substr(eq + 1)));
    }
    return out;
}

std::string Get(const Conf& c, const std::string& key, const std::string& fallback = {})
{
    const auto it = c.find(key);
    return it == c.end() ? fallback : it->second;
}

int GetInt(const Conf& c, const std::string& key, int fallback)
{
    const std::string v = Get(c, key);
    return v.empty() ? fallback : std::atoi(v.c_str());
}

bool GetBool(const Conf& c, const std::string& key, bool fallback)
{
    const std::string v = Get(c, key);
    return v.empty() ? fallback : v == "true" || v == "1" || v == "yes";
}

void Put(std::string& text, const std::string& key, const std::string& value)
{
    text += key + " = " + Escape(value) + "\n";
}

const char* KindName(LayerKind k)
{
    return k == LayerKind::Html ? "html" : k == LayerKind::Vector ? "vector" : k == LayerKind::Shader ? "shader" : "raster";
}

// The file a markup layer keeps its source in.
const char* SourceName(LayerKind k)
{
    return k == LayerKind::Html ? "index.html" : k == LayerKind::Shader ? "shader.frag" : "image.svg";
}

std::string BlendKey(BlendMode m)
{
    // "Hard Light" -> "hard_light"
    std::string s = BlendModeName(m);
    for (char& c : s)
        c = c == ' ' ? '_' : char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

BlendMode ParseBlend(const std::string& key)
{
    for (int i = 0; i < kBlendModeCount; ++i)
        if (BlendKey(BlendMode(i)) == key)
            return BlendMode(i);
    return BlendMode::Normal;
}

// ---- JPEG XL --------------------------------------------------------------------

struct JxlRunner {
    void* runner = JxlThreadParallelRunnerCreate(nullptr, std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
    ~JxlRunner() { JxlThreadParallelRunnerDestroy(runner); }
};

// Lossless, with only the channels the pixels need (grey, alpha).
bool EncodeJxl(const std::vector<Rgba>& px, int w, int h, int effort, std::string& out, std::string& error)
{
    bool grey = true, opaque = true;
    for (const Rgba& p : px) {
        grey = grey && p.r == p.g && p.g == p.b;
        opaque = opaque && p.a == 255;
        if (!grey && !opaque)
            break;
    }
    const uint32_t colors = grey ? 1 : 3, channels = colors + (opaque ? 0 : 1);
    std::vector<uint8_t> buf(size_t(w) * h * channels);
    for (size_t i = 0, o = 0; i < px.size(); ++i) {
        const Rgba p = px[i];
        buf[o++] = p.r;
        if (!grey) {
            buf[o++] = p.g;
            buf[o++] = p.b;
        }
        if (!opaque)
            buf[o++] = p.a;
    }

    JxlEncoder* enc = JxlEncoderCreate(nullptr);
    JxlRunner runner;
    auto fail = [&](const char* what) {
        error = std::format("JPEG XL: {}", what);
        JxlEncoderDestroy(enc);
        return false;
    };
    if (JxlEncoderSetParallelRunner(enc, JxlThreadParallelRunner, runner.runner) != JXL_ENC_SUCCESS)
        return fail("no threads");
    JxlBasicInfo info;
    JxlEncoderInitBasicInfo(&info);
    info.xsize = uint32_t(w);
    info.ysize = uint32_t(h);
    info.bits_per_sample = 8;
    info.num_color_channels = colors;
    info.num_extra_channels = opaque ? 0 : 1;
    info.alpha_bits = opaque ? 0 : 8;
    info.uses_original_profile = JXL_TRUE; // needed for lossless
    if (JxlEncoderSetBasicInfo(enc, &info) != JXL_ENC_SUCCESS)
        return fail("bad image size");
    JxlColorEncoding color;
    JxlColorEncodingSetToSRGB(&color, grey ? JXL_TRUE : JXL_FALSE);
    if (JxlEncoderSetColorEncoding(enc, &color) != JXL_ENC_SUCCESS)
        return fail("colour encoding");
    JxlEncoderFrameSettings* settings = JxlEncoderFrameSettingsCreate(enc, nullptr);
    JxlEncoderSetFrameLossless(settings, JXL_TRUE);
    JxlEncoderFrameSettingsSetOption(settings, JXL_ENC_FRAME_SETTING_EFFORT, std::clamp(effort, 1, 9));
    const JxlPixelFormat format{channels, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
    if (JxlEncoderAddImageFrame(settings, &format, buf.data(), buf.size()) != JXL_ENC_SUCCESS)
        return fail("could not add the pixels");
    JxlEncoderCloseInput(enc);

    out.assign(64 * 1024, '\0');
    uint8_t* next = reinterpret_cast<uint8_t*>(out.data());
    size_t avail = out.size();
    for (;;) {
        const JxlEncoderStatus s = JxlEncoderProcessOutput(enc, &next, &avail);
        if (s == JXL_ENC_SUCCESS)
            break;
        if (s != JXL_ENC_NEED_MORE_OUTPUT)
            return fail("encoding failed");
        const size_t used = size_t(next - reinterpret_cast<uint8_t*>(out.data()));
        out.resize(out.size() * 2);
        next = reinterpret_cast<uint8_t*>(out.data()) + used;
        avail = out.size() - used;
    }
    out.resize(size_t(next - reinterpret_cast<uint8_t*>(out.data())));
    JxlEncoderDestroy(enc);
    return true;
}

bool DecodeJxl(const std::string& data, int w, int h, std::vector<Rgba>& px, std::string& error)
{
    JxlDecoder* dec = JxlDecoderCreate(nullptr);
    JxlRunner runner;
    auto fail = [&](const std::string& what) {
        error = "JPEG XL: " + what;
        JxlDecoderDestroy(dec);
        return false;
    };
    JxlDecoderSetParallelRunner(dec, JxlThreadParallelRunner, runner.runner);
    JxlDecoderSubscribeEvents(dec, JXL_DEC_BASIC_INFO | JXL_DEC_FULL_IMAGE);
    JxlDecoderSetInput(dec, reinterpret_cast<const uint8_t*>(data.data()), data.size());
    JxlDecoderCloseInput(dec);
    const JxlPixelFormat format{4, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
    for (;;) {
        const JxlDecoderStatus s = JxlDecoderProcessInput(dec);
        if (s == JXL_DEC_BASIC_INFO) {
            JxlBasicInfo info;
            JxlDecoderGetBasicInfo(dec, &info);
            if (int(info.xsize) != w || int(info.ysize) != h)
                return fail(std::format("layer is {} x {}, the image {} x {}", info.xsize, info.ysize, w, h));
        } else if (s == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
            px.assign(size_t(w) * h, Rgba{});
            if (JxlDecoderSetImageOutBuffer(dec, &format, px.data(), px.size() * sizeof(Rgba)) != JXL_DEC_SUCCESS)
                return fail("output buffer");
        } else if (s == JXL_DEC_FULL_IMAGE || s == JXL_DEC_SUCCESS) {
            break;
        } else {
            return fail(s == JXL_DEC_NEED_MORE_INPUT ? "file is cut short" : "damaged data");
        }
    }
    JxlDecoderDestroy(dec);
    return true;
}

// ---- zip --------------------------------------------------------------------------

bool ReadEntry(zip_t* za, const std::string& name, std::string& out)
{
    zip_stat_t st;
    if (zip_stat(za, name.c_str(), 0, &st) != 0 || !(st.valid & ZIP_STAT_SIZE))
        return false;
    zip_file_t* f = zip_fopen(za, name.c_str(), 0);
    if (!f)
        return false;
    out.resize(size_t(st.size));
    const zip_int64_t n = zip_fread(f, out.data(), st.size);
    zip_fclose(f);
    return n == zip_int64_t(st.size);
}

// Box-filtered copy no larger than kThumbnailSize.
std::vector<uint8_t> Thumbnail(const std::vector<Rgba>& img, int w, int h, int& tw, int& th)
{
    const float scale = std::min(1.f, float(kThumbnailSize) / float(std::max(w, h)));
    tw = std::max(1, int(std::lround(w * scale)));
    th = std::max(1, int(std::lround(h * scale)));
    std::vector<uint8_t> out(size_t(tw) * th * 4);
    for (int ty = 0; ty < th; ++ty) {
        const int y0 = ty * h / th, y1 = std::max(y0 + 1, (ty + 1) * h / th);
        for (int tx = 0; tx < tw; ++tx) {
            const int x0 = tx * w / tw, x1 = std::max(x0 + 1, (tx + 1) * w / tw);
            unsigned sum[4] = {0, 0, 0, 0};
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const Rgba p = img[size_t(y) * w + x];
                    sum[0] += p.r;
                    sum[1] += p.g;
                    sum[2] += p.b;
                    sum[3] += p.a;
                }
            const unsigned count = unsigned((y1 - y0) * (x1 - x0));
            for (int c = 0; c < 4; ++c)
                out[(size_t(ty) * tw + tx) * 4 + c] = uint8_t(sum[c] / count);
        }
    }
    return out;
}

const char* ColorModeName(ColorMode m)
{
    return m == ColorMode::Greyscale ? "greyscale" : m == ColorMode::Palette ? "palette" : "rgb";
}

} // namespace

bool SavePicturFile(Document& doc, const std::string& path, std::string& error, int effort)
{
    const int w = doc.Width(), h = doc.Height();
    // Every entry's data, kept alive until the zip is written.
    std::deque<std::string> data;
    struct Entry {
        std::string name;
        const std::string* bytes;
        bool store; // already compressed
    };
    std::vector<Entry> entries;
    auto add = [&](std::string name, std::string bytes, bool store) {
        data.push_back(std::move(bytes));
        entries.push_back({std::move(name), &data.back(), store});
    };

    add("mimetype", kMimeType, true);

    std::string info = "; Pictur image\n";
    Put(info, "format", std::to_string(kFormat));
    Put(info, "width", std::to_string(w));
    Put(info, "height", std::to_string(h));
    Put(info, "layers", std::to_string(doc.LayerCount()));
    Put(info, "current_layer", std::to_string(doc.CurrentIndex()));
    Put(info, "color_mode", ColorModeName(doc.colorMode));
    if (doc.Paletted() && !doc.palette.empty()) {
        std::string pal;
        for (const Rgba& c : doc.palette)
            pal += std::format("{}#{:06x}", pal.empty() ? "" : " ", c.Rgb());
        Put(info, "palette", pal);
    }
    Put(info, "title", doc.creator.title);
    Put(info, "artist", doc.creator.artist);
    Put(info, "copyright", doc.creator.copyright);
    Put(info, "description", doc.creator.description);
    if (!doc.guides.empty()) {
        std::string g;
        for (const Guide& guide : doc.guides)
            g += std::format("{}{} {} #{:06x}", g.empty() ? "" : ", ", guide.horizontal ? 'h' : 'v', guide.position, guide.color & 0xFFFFFF);
        Put(info, "guides", g);
    }
    Put(info, "created", std::to_string(int64_t(doc.created)));
    Put(info, "modified", std::to_string(int64_t(doc.lastModified)));
    add("info.conf", info, false);

    {
        int tw = 0, th = 0;
        const std::vector<uint8_t> thumb = Thumbnail(doc.Composite(), w, h, tw, th);
        std::string png;
        stbi_write_png_to_func([](void* ctx, void* d, int n) { static_cast<std::string*>(ctx)->append(static_cast<const char*>(d), size_t(n)); },
            &png, tw, th, 4, thumb.data(), tw * 4);
        add("thumbnail.png", std::move(png), true);
    }

    const auto& layers = doc.Layers();
    for (size_t i = 0; i < layers.size(); ++i) {
        const Layer& l = layers[i];
        const std::string dir = std::format("layer_{}_{}/", i, KindName(l.kind));
        std::string conf;
        Put(conf, "name", l.name);
        Put(conf, "kind", KindName(l.kind));
        Put(conf, "visible", l.visible ? "true" : "false");
        Put(conf, "opacity", std::format("{:.4g}", l.opacity));
        Put(conf, "blend", BlendKey(l.blend));
        Put(conf, "lock_alpha", l.lockAlpha ? "true" : "false");
        Put(conf, "background", l.background ? "true" : "false");
        Put(conf, "group", std::to_string(l.group));
        add(dir + "layer.conf", conf, false);
        if (l.kind == LayerKind::Raster) {
            std::string jxl;
            if (!EncodeJxl(l.px, w, h, effort, jxl, error)) {
                error = std::format("{} ({})", error, l.name);
                return false;
            }
            add(dir + "pixels.jxl", std::move(jxl), true);
        } else {
            add(dir + SourceName(l.kind), l.markup, false);
        }
    }

    // libzip writes a temporary file and renames it over the old one on close, so a failed save keeps the old file.
    int code = 0;
    zip_t* za = zip_open(path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &code);
    if (!za) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, code);
        error = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return false;
    }
    for (const Entry& e : entries) {
        zip_source_t* src = zip_source_buffer(za, e.bytes->data(), e.bytes->size(), 0);
        const zip_int64_t index = src ? zip_file_add(za, e.name.c_str(), src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE) : -1;
        if (index < 0) {
            if (src)
                zip_source_free(src);
            error = zip_strerror(za);
            zip_discard(za);
            return false;
        }
        zip_set_file_compression(za, zip_uint64_t(index), e.store ? ZIP_CM_STORE : ZIP_CM_DEFLATE, 0);
    }
    if (zip_close(za) != 0) {
        error = zip_strerror(za);
        zip_discard(za);
        return false;
    }
    return true;
}

std::unique_ptr<Document> LoadPicturFile(const std::string& path, std::string& error)
{
    int code = 0;
    zip_t* za = zip_open(path.c_str(), ZIP_RDONLY, &code);
    if (!za) {
        error = "Not a Pictur image (not a zip file)";
        return nullptr;
    }
    struct Closer {
        zip_t* za;
        ~Closer() { zip_discard(za); }
    } closer{za};

    std::string text;
    if (!ReadEntry(za, "mimetype", text) || Trim(text) != kMimeType || !ReadEntry(za, "info.conf", text)) {
        error = "Not a Pictur image";
        return nullptr;
    }
    const Conf info = ParseConf(text);
    if (const int format = GetInt(info, "format", 0); format > kFormat) {
        error = std::format("Made by a newer Pictur (format {})", format);
        return nullptr;
    }
    const int w = GetInt(info, "width", 0), h = GetInt(info, "height", 0);
    if (w <= 0 || h <= 0 || int64_t(w) * h > (int64_t(1) << 30)) {
        error = "Bad image size";
        return nullptr;
    }

    // The layer folders, by number: "layer_3_vector/..." -> 3.
    std::map<int, std::string> dirs;
    const zip_int64_t count = zip_get_num_entries(za, 0);
    for (zip_int64_t i = 0; i < count; ++i) {
        const char* name = zip_get_name(za, zip_uint64_t(i), 0);
        if (!name || std::strncmp(name, "layer_", 6) != 0)
            continue;
        const std::string n = name;
        const size_t slash = n.find('/');
        if (slash == std::string::npos)
            continue;
        dirs[std::atoi(n.c_str() + 6)] = n.substr(0, slash + 1);
    }
    if (dirs.empty()) {
        error = "The image has no layers";
        return nullptr;
    }

    std::vector<Layer> layers;
    for (const auto& [index, dir] : dirs) {
        Conf lc;
        if (ReadEntry(za, dir + "layer.conf", text))
            lc = ParseConf(text);
        Layer l;
        const std::string kind = Get(lc, "kind", dir.find("_vector/") != std::string::npos ? "vector"
                                                 : dir.find("_html/") != std::string::npos   ? "html"
                                                 : dir.find("_shader/") != std::string::npos ? "shader"
                                                                                             : "raster");
        l.kind = kind == "vector" ? LayerKind::Vector : kind == "html" ? LayerKind::Html : kind == "shader" ? LayerKind::Shader : LayerKind::Raster;
        l.name = Get(lc, "name", std::format("Layer{}", index + 1));
        l.visible = GetBool(lc, "visible", true);
        l.opacity = std::clamp(float(std::atof(Get(lc, "opacity", "1").c_str())), 0.f, 1.f);
        l.blend = ParseBlend(Get(lc, "blend", "normal"));
        l.lockAlpha = GetBool(lc, "lock_alpha", false);
        l.background = GetBool(lc, "background", false);
        l.group = GetInt(lc, "group", 0);
        if (l.kind == LayerKind::Raster) {
            if (!ReadEntry(za, dir + "pixels.jxl", text)) {
                error = std::format("Layer \"{}\" has no pixels", l.name);
                return nullptr;
            }
            if (!DecodeJxl(text, w, h, l.px, error)) {
                error = std::format("Layer \"{}\": {}", l.name, error);
                return nullptr;
            }
        } else {
            ReadEntry(za, dir + SourceName(l.kind), l.markup);
            l.px.assign(size_t(w) * h, Rgba{255, 255, 255, 0}); // drawn from the markup once open
        }
        layers.push_back(std::move(l));
    }

    auto doc = std::make_unique<Document>(w, h, true, 0xFFFFFF);
    doc->Layers() = std::move(layers);
    doc->SetCurrent(std::clamp(GetInt(info, "current_layer", 0), 0, doc->LayerCount() - 1));
    const std::string mode = Get(info, "color_mode", "rgb");
    doc->colorMode = mode == "greyscale" ? ColorMode::Greyscale : mode == "palette" ? ColorMode::Palette : ColorMode::Rgb;
    if (doc->Paletted()) {
        std::istringstream in(Get(info, "palette"));
        for (std::string c; in >> c;)
            if (c.size() == 7 && c[0] == '#')
                doc->palette.push_back(Rgba::FromRgb(unsigned(std::strtoul(c.c_str() + 1, nullptr, 16))));
        if (doc->palette.empty())
            doc->colorMode = ColorMode::Rgb;
    }
    {
        // "h 232 #00c0ff, v 100 #ff0000"
        std::istringstream in(Get(info, "guides"));
        for (std::string item; std::getline(in, item, ',');) {
            std::istringstream part(item);
            std::string dir, color;
            int position = 0;
            if (!(part >> dir >> position))
                continue;
            part >> color;
            Guide g;
            g.horizontal = dir == "h";
            g.position = position;
            if (color.size() == 7 && color[0] == '#')
                g.color = unsigned(std::strtoul(color.c_str() + 1, nullptr, 16));
            doc->guides.push_back(g);
        }
    }
    doc->creator.title = Get(info, "title");
    doc->creator.artist = Get(info, "artist");
    doc->creator.copyright = Get(info, "copyright");
    doc->creator.description = Get(info, "description");
    if (const std::string t = Get(info, "created"); !t.empty())
        doc->created = std::time_t(std::atoll(t.c_str()));
    if (const std::string t = Get(info, "modified"); !t.empty())
        doc->lastModified = std::time_t(std::atoll(t.c_str()));
    doc->path = path;
    doc->LayersChanged();
    return doc;
}

bool ReadPicturThumbnail(const std::string& path, std::vector<uint8_t>& rgba, int& thumbW, int& thumbH, int& width, int& height)
{
    zip_t* za = zip_open(path.c_str(), ZIP_RDONLY, nullptr);
    if (!za)
        return false;
    std::string info, png;
    const bool ok = ReadEntry(za, "info.conf", info) && ReadEntry(za, "thumbnail.png", png);
    zip_discard(za);
    if (!ok)
        return false;
    const Conf c = ParseConf(info);
    width = GetInt(c, "width", 0);
    height = GetInt(c, "height", 0);
    int n = 0;
    unsigned char* px = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(png.data()), int(png.size()), &thumbW, &thumbH, &n, 4);
    if (!px)
        return false;
    rgba.assign(px, px + size_t(thumbW) * thumbH * 4);
    stbi_image_free(px);
    return true;
}

} // namespace pictur::doc
