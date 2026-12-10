// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/menu/menu_background.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "engine/loader/queue/disc_files.h"
#include "engine/log/sh_log.h"
#include "engine/platform/disc.h"
#include "engine/vfs/vfs_c.h"
#include "formats/texture/picture.h"
#include "media/fmv/codec/movie_clip.h"
#include "media/fmv/movie_player.h"
#include "render/textures/replacement_store.h"
#include "render/textures/replacements.h"
#include "ui/menu/nm_draw.h"

namespace sh::ui {
namespace {

using sh::menu::Background;

constexpr int kSheet = sh::textures::kMenuBackgroundSheet;
constexpr std::uint16_t kPalette = sh::textures::ReplacementStore::sheet_palette(kSheet);
// The sheet's texel space: a draw's 8-bit texel coordinates reach 255, so 255 texels span the whole picture.
constexpr int kTexels = 255;

struct Loaded {
    std::string key;  // what was asked for: the picture's path, or the movie and its frame
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
};
Loaded s_loaded;

std::string key_of(const Background& bg) {
    if (bg.kind == Background::Kind::Image) return "image:" + bg.image;
    const int frame = bg.frame >= 0 ? bg.frame : static_cast<int>(bg.time * sh::fmv::kMovieFramesPerSecond);
    return "movie:" + bg.movie + "@" + std::to_string(frame);
}

bool load_image(const std::string& path, Loaded& out) {
    char host[1024];
    if (ShVfs_FindDataFile(path.c_str(), host, sizeof(host)) == 0) {
        SH_WARN("[MENU] background %s: no such file in gamedata/ or a mod", path.c_str());
        return false;
    }
    std::size_t size = 0;
    unsigned char* bytes = ShVfs_ReadFile(host, &size);
    if (bytes == nullptr) {
        SH_WARN("[MENU] background %s: cannot read %s", path.c_str(), host);
        return false;
    }
    Result<sh::formats::texture::RgbaImage> image =
        sh::formats::texture::decode_picture(std::span<const std::uint8_t>(bytes, size));
    std::free(bytes);
    if (!image) {
        SH_WARN("[MENU] background %s: %s", path.c_str(), image.error().c_str());
        return false;
    }
    out.w = image.value().width;
    out.h = image.value().height;
    out.rgba = std::move(image.value().pixels);
    return out.w > 0 && out.h > 0;
}

// The movie by its disc path ("XA/C1_20670") or its last part ("C1_20670").
const sh::fmv::Movie* find_movie(const std::string& name) {
    if (const sh::fmv::Movie* m = sh::fmv::movie_list().find(name)) return m;
    for (const sh::fmv::Movie& m : sh::fmv::movie_list().movies()) {
        if (m.name == name) return &m;
    }
    return nullptr;
}

bool load_movie_frame(const Background& bg, Loaded& out) {
    const sh::fmv::Movie* movie = find_movie(bg.movie);
    const int file = movie != nullptr ? sh::loader::disc_files().find(movie->file) : -1;
    if (movie == nullptr || file < 0) {
        SH_WARN("[MENU] background movie %s: no such movie", bg.movie.c_str());
        return false;
    }
    if (!sh::disc::available()) {
        SH_WARN("[MENU] background movie %s: the disc image is not at hand", bg.movie.c_str());
        return false;
    }
    const std::uint32_t first = sh::loader::disc_files().first_sector(file);
    sh::fmv::MovieClip clip(movie->sectors, [first](std::uint32_t index, std::uint8_t* dst) {
        return sh::disc::read_sector(static_cast<int>(first + index), sh::disc::SectorKind::Xa, dst);
    });
    // Half a frame in: the frame shown at that time, not its neighbour.
    const float seconds = bg.frame >= 0 ? (static_cast<float>(bg.frame) + 0.5f) / sh::fmv::kMovieFramesPerSecond
                                        : static_cast<float>(bg.time);
    if (!clip.seek(seconds) || clip.rgb().empty()) {
        SH_WARN("[MENU] background movie %s: no frame at %.2f s", bg.movie.c_str(), static_cast<double>(seconds));
        return false;
    }
    out.w = clip.width();
    out.h = clip.height();
    const std::vector<std::uint8_t>& rgb = clip.rgb();
    out.rgba.resize(static_cast<std::size_t>(out.w) * out.h * 4);
    for (std::size_t i = 0, n = static_cast<std::size_t>(out.w) * out.h; i < n; ++i) {
        out.rgba[i * 4 + 0] = rgb[i * 3 + 0];
        out.rgba[i * 4 + 1] = rgb[i * 3 + 1];
        out.rgba[i * 4 + 2] = rgb[i * 3 + 2];
        out.rgba[i * 4 + 3] = 255;
    }
    return true;
}

// The picture of `bg` as the sheet; false while there is none to draw.
bool ensure_sheet(const Background& bg) {
    const std::string key = key_of(bg);
    const bool fresh = s_loaded.key != key;
    if (fresh) {
        s_loaded = Loaded{};
        s_loaded.key = key;
        const bool ok =
            bg.kind == Background::Kind::Image ? load_image(bg.image, s_loaded) : load_movie_frame(bg, s_loaded);
        if (!ok) {
            s_loaded.rgba.clear();
            s_loaded.w = s_loaded.h = 0;
        } else {
            SH_LOG("[MENU] background %s: %dx%d", key.c_str(), s_loaded.w, s_loaded.h);
        }
    }
    if (s_loaded.rgba.empty()) return false;
    // Put again for another picture, and whenever the store lost it (a renderer reset drops the textures).
    if (!fresh && sh::textures::replacements().find(0, kPalette)) return true;
    return sh::textures::replacements().put_sheet(kSheet, s_loaded.rgba, s_loaded.w, s_loaded.h, kTexels, kTexels);
}

}  // namespace

void draw_menu_background(const Background& bg, int span_left, int span_right, int text_right, int text_below) {
    if (!bg.picture() || !ensure_sheet(bg)) return;
    // The menu space is 224 lines tall and 320 wide at 4:3, so a unit across is 224 / 240 of a line in height: a
    // picture as tall as the screen is 240 units wide per unit of its aspect.
    constexpr double kScreenLines = 224.0;
    const double h = kScreenLines * bg.scale;
    const double shown_w = s_loaded.w * (bg.crop[2] - bg.crop[0]);
    const double shown_h = s_loaded.h * (bg.crop[3] - bg.crop[1]);
    const double w = 240.0 * bg.scale * shown_w / shown_h;
    double x0 = 0.0;
    switch (bg.align) {
        case Background::Align::Left:
            x0 = span_left + bg.offset_x;
            break;
        case Background::Align::Right:
            x0 = span_right - w + bg.offset_x;
            break;
        case Background::Align::Centre:
            x0 = 160.0 - w / 2.0 + bg.offset_x;
            break;
    }
    const double y0 = kScreenLines / 2.0 - h / 2.0 + bg.offset_y;
    nm::Picture p;
    p.shade_to = text_right;
    p.shade_below = text_below;
    p.x0 = static_cast<int>(std::lround(x0));
    p.x1 = static_cast<int>(std::lround(x0 + w));
    p.y0 = static_cast<int>(std::lround(y0));
    p.y1 = static_cast<int>(std::lround(y0 + h));
    p.palette = kPalette;
    p.texels = kTexels;
    p.u0 = bg.mirror ? bg.crop[2] : bg.crop[0];
    p.v0 = bg.crop[1];
    p.u1 = bg.mirror ? bg.crop[0] : bg.crop[2];
    p.v1 = bg.crop[3];
    p.fade = bg.fade;
    p.fade_y = bg.fade_y;
    p.brightness = bg.brightness;
    nm::picture(p);
}

}  // namespace sh::ui
