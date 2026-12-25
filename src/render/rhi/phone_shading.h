// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#pragma once

// Whether the scene and the primitives are shaded the way phones need it (RENDER.md 7.14): the expensive terms shared
// over 2x2 pixel quads and pipelines without the code a draw leaves unused. On by the platform; SH_QUAD_SHADING in the
// environment overrides it, to compare: 0 off, 1 on, 2 on with the quads read by derivatives.

#include <cstdlib>

namespace sh::rhi {

struct PhoneShading {
    bool on = false;
    bool quad_ops = true;  // quad operations where the device has them in the fragment stage
};

inline PhoneShading phoneShading() {
    PhoneShading p;
#if defined(__ANDROID__)
    p.on = true;
#endif
    if (const char* env = std::getenv("SH_QUAD_SHADING"); env && *env) {
        p.on = env[0] != '0';
        p.quad_ops = env[0] != '2';
    }
    return p;
}

}  // namespace sh::rhi
