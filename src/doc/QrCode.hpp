// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > QR Code: a QR code of some text drawn into the image or selection, made with Project Nayuki's
// QR Code generator library (vendor/QR-Code-generator-master, MIT licence).

#include "doc/Document.hpp"

#include <string>
#include <vector>

namespace pictur::doc {

struct QrCodeSettings {
    std::string text;
    int ecc = 1;          // error correction: 0 low (7%), 1 medium (15%), 2 quartile (25%), 3 high (30%)
    bool fit = true;      // modules as big as fit the area (else 'module' pixels each)
    int module = 8;
    int border = 4;       // the quiet zone round the code, in modules
    Rgba dark{0, 0, 0, 255}, light{255, 255, 255, 255};
    bool transparentLight = false; // the light modules and border left as they were
};

// Draws the code centred in px (width x height); the rest stays as it was. False with 'error' when the text cannot
// be encoded (too long) or the code does not fit.
bool DrawQrCode(std::vector<Rgba>& px, int width, int height, const QrCodeSettings& settings, std::string* error = nullptr);

} // namespace pictur::doc
