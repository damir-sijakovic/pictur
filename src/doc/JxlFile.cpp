// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/JxlFile.hpp"

#include <jxl/decode.h>
#include <jxl/encode.h>
#include <jxl/thread_parallel_runner.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <iterator>
#include <thread>

namespace pictur::doc {

namespace {

struct JxlRunner {
    void* runner = JxlThreadParallelRunnerCreate(nullptr, std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
    ~JxlRunner() { JxlThreadParallelRunnerDestroy(runner); }
};

} // namespace

bool EncodeJxl(const std::vector<Rgba>& px, int w, int h, int effort, float distance, std::string& out, std::string& error)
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
    info.uses_original_profile = distance <= 0 ? JXL_TRUE : JXL_FALSE; // needed for lossless
    if (JxlEncoderSetBasicInfo(enc, &info) != JXL_ENC_SUCCESS)
        return fail("bad image size");
    JxlColorEncoding color;
    JxlColorEncodingSetToSRGB(&color, grey ? JXL_TRUE : JXL_FALSE);
    if (JxlEncoderSetColorEncoding(enc, &color) != JXL_ENC_SUCCESS)
        return fail("colour encoding");
    JxlEncoderFrameSettings* settings = JxlEncoderFrameSettingsCreate(enc, nullptr);
    if (distance <= 0)
        JxlEncoderSetFrameLossless(settings, JXL_TRUE);
    else
        JxlEncoderSetFrameDistance(settings, std::clamp(distance, 0.01f, 25.f));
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

bool DecodeJxl(const std::string& data, std::vector<Rgba>& px, int& w, int& h, std::string& error)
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
            w = int(info.xsize);
            h = int(info.ysize);
            if (w <= 0 || h <= 0 || int64_t(w) * h > (int64_t(1) << 30))
                return fail("bad image size");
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

float JxlDistance(int quality)
{
    // As libjxl's cjxl maps JPEG-like qualities (100: lossless, 90: about visually lossless).
    if (quality >= 100)
        return 0;
    if (quality >= 30)
        return 0.1f + float(100 - quality) * 0.09f;
    return 6.4f + std::pow(2.5f, float(30 - quality) / 5.f) / 6.25f;
}

bool LoadJxlFile(const std::string& path, PatternImage& out, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.empty()) {
        error = "Could not read the file";
        return false;
    }
    return DecodeJxl(data, out.px, out.width, out.height, error);
}

bool SaveJxlFile(const std::string& path, const std::vector<Rgba>& px, int w, int h, int quality, int effort, std::string& error)
{
    std::string data;
    if (!EncodeJxl(px, w, h, effort, JxlDistance(quality), data, error))
        return false;
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), std::streamsize(data.size()));
    if (!out) {
        error = "Could not write " + path;
        return false;
    }
    return true;
}

} // namespace pictur::doc
