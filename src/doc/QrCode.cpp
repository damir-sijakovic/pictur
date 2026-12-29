// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/QrCode.hpp"

#include <qrcodegen.hpp>

#include <algorithm>
#include <format>

namespace pictur::doc {

bool DrawQrCode(std::vector<Rgba>& px, int w, int h, const QrCodeSettings& s, std::string* error)
{
    if (w <= 0 || h <= 0 || px.size() != size_t(w) * h)
        return false;
    using qrcodegen::QrCode;
    static const QrCode::Ecc levels[] = {QrCode::Ecc::LOW, QrCode::Ecc::MEDIUM, QrCode::Ecc::QUARTILE, QrCode::Ecc::HIGH};
    try {
        const QrCode qr = QrCode::encodeText(s.text.c_str(), levels[std::clamp(s.ecc, 0, 3)]);
        const int border = std::clamp(s.border, 0, 40);
        const int modules = qr.getSize() + border * 2;
        const int unit = s.fit ? std::min(w, h) / modules : std::clamp(s.module, 1, 1000);
        if (unit < 1) {
            if (error)
                *error = std::format("The code needs at least {} x {} pixels.", modules, modules);
            return false;
        }
        const int side = modules * unit;
        const int x0 = (w - side) / 2, y0 = (h - side) / 2;
        for (int my = 0; my < modules; ++my)
            for (int mx = 0; mx < modules; ++mx) {
                const int qx = mx - border, qy = my - border;
                const bool dark = qx >= 0 && qy >= 0 && qx < qr.getSize() && qy < qr.getSize() && qr.getModule(qx, qy);
                if (!dark && s.transparentLight)
                    continue;
                const Rgba c = dark ? s.dark : s.light;
                for (int y = std::max(0, y0 + my * unit); y < std::min(h, y0 + (my + 1) * unit); ++y)
                    for (int x = std::max(0, x0 + mx * unit); x < std::min(w, x0 + (mx + 1) * unit); ++x)
                        px[size_t(y) * w + x] = c;
            }
        return true;
    } catch (const std::exception&) {
        if (error)
            *error = "The text is too long for a QR code.";
        return false;
    }
}

} // namespace pictur::doc
