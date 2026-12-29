// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The interface's scale (File > Preferences > UI Scale; 1 is 100%): everything is laid out at the window's size
// divided by it and drawn that much larger, so the fixed layouts keep their shape at any size.

namespace pictur {

inline float& UiScale()
{
    static float scale = 1.f;
    return scale;
}

} // namespace pictur
