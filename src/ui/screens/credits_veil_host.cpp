// SPDX-License-Identifier: GPL-3.0-or-later
//
// The veil credits on the engine's overlay (engine/screens/credits_veil.h): the roll's file and font read through
// the mods, every line drawn once into a coverage picture at the size it has on this screen, and each frame the
// black backdrop, the part of a disc movie showing behind the lines (read silent, frame by frame, by
// media/fmv/codec/movie_clip.h), the drifting fog and the rows with their soft edges. Time is the wall clock's, as
// the music's.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "engine/loader/queue/disc_files.h"
#include "engine/log/sh_log.h"
#include "engine/mods/registry.h"
#include "engine/screens/credits_veil.h"
#include "engine/screens/screens_view.h"
#include "engine/platform/disc.h"
#include "i18n/core/outline_font.h"
#include "media/fmv/codec/movie_clip.h"
#include "media/fmv/movie_player.h"
#include "render/overlay/overlay.h"

extern "C" {
const char* PcPort_GetGameDataPath(void);
void PcPaths_ExeFile(char* out, std::size_t size, const char* name);
}

namespace sh::screens {
namespace {

namespace ov = sh::overlay;

std::filesystem::path mods_dir() {
    char mods[1024];
    PcPaths_ExeFile(mods, sizeof(mods), "mods");
    return mods;
}

// A code point of UTF-8 at `pos` (advanced); a broken byte reads as U+FFFD.
char32_t next_code_point(const std::string& s, std::size_t& pos) {
    const auto b = static_cast<unsigned char>(s[pos++]);
    int more = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
    if (b < 0x80) {
        return b;
    }
    if (b < 0xC0 || b >= 0xF8) {
        return 0xFFFD;
    }
    char32_t cp = b & (0x3F >> more);
    for (; more > 0; --more) {
        if (pos >= s.size() || (static_cast<unsigned char>(s[pos]) & 0xC0) != 0x80) {
            return 0xFFFD;
        }
        cp = (cp << 6) | (static_cast<unsigned char>(s[pos++]) & 0x3F);
    }
    return cp;
}

// Smooth noise that fades to nothing at its border, so a layer of it has no visible edge.
std::vector<std::uint8_t> fog_picture(int size) {
    constexpr int kCells = 6;
    std::uint32_t seed = 0x9E3779B9u;
    float lattice[kCells + 1][kCells + 1];
    for (auto& row : lattice) {
        for (float& v : row) {
            seed = seed * 1664525u + 1013904223u;
            v = static_cast<float>(seed >> 8) / static_cast<float>(1u << 24);
        }
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size) * size);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            const float fx = static_cast<float>(x) / static_cast<float>(size - 1);
            const float fy = static_cast<float>(y) / static_cast<float>(size - 1);
            const float gx = fx * kCells, gy = fy * kCells;
            const int ix = std::min(static_cast<int>(gx), kCells - 1), iy = std::min(static_cast<int>(gy), kCells - 1);
            float tx = gx - static_cast<float>(ix), ty = gy - static_cast<float>(iy);
            tx = tx * tx * (3.0f - 2.0f * tx);
            ty = ty * ty * (3.0f - 2.0f * ty);
            const float a = lattice[iy][ix] + (lattice[iy][ix + 1] - lattice[iy][ix]) * tx;
            const float b = lattice[iy + 1][ix] + (lattice[iy + 1][ix + 1] - lattice[iy + 1][ix]) * tx;
            const float noise = a + (b - a) * ty;
            const float border = std::sin(3.14159265f * fx) * std::sin(3.14159265f * fy);
            out[static_cast<std::size_t>(y) * size + x] =
                static_cast<std::uint8_t>(std::clamp(noise * noise * border, 0.0f, 1.0f) * 255.0f);
        }
    }
    return out;
}

class Drawer {
public:
    void draw();
    void release();

private:
    struct LinePicture {
        ov::TextureId texture = 0;
        float w = 0.0f, h = 0.0f;  // pixels
        float baseline = 0.0f;     // rows from the picture's top to the line the letters stand on
    };

    bool load_font(const std::string& relative);
    LinePicture render(const std::string& text, float em_pixels, float tracking) const;
    void rebuild(const VeilCreditsData& data, float picture_h);

    std::uint32_t generation_ = 0;
    float built_h_ = 0.0f;
    std::unique_ptr<sh::i18n::OutlineFont> font_;
    std::vector<LinePicture> lines_;
    void draw_clip(const VeilCreditsData& data, const VeilClipAt& at, float w, float h);

    ov::TextureId fog_ = 0;
    bool active_ = false;
    // The background being shown: its reader, which clip of the file it reads and the frame in the texture.
    std::unique_ptr<sh::fmv::MovieClip> clip_;
    std::size_t clip_index_ = 0;
    std::uint32_t clip_frame_ = 0;
    ov::TextureId clip_texture_ = 0;
    int clip_w_ = 0, clip_h_ = 0;
    std::vector<std::uint8_t> clip_rgba_;
    std::chrono::steady_clock::time_point last_{};
};

bool Drawer::load_font(const std::string& relative) {
    font_.reset();
    std::filesystem::path file = std::filesystem::path(PcPort_GetGameDataPath()) / relative;
    if (const auto modded = sh::mods::registry().find(relative)) {
        file = *modded;
    }
    std::ifstream in(file, std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!bytes.empty()) {
        font_ = sh::i18n::OutlineFont::from_bytes(std::move(bytes));
    }
    if (!font_) {
        SH_LOG_WARN(RENDER, "[CREDITS] %s is not a usable font, the lines are not drawn", file.string().c_str());
    }
    return font_ != nullptr;
}

Drawer::LinePicture Drawer::render(const std::string& text, float em_pixels, float tracking) const {
    LinePicture out;
    if (!font_ || text.empty() || em_pixels < 2.0f) {
        return out;
    }
    const float scale = em_pixels / static_cast<float>(std::max(font_->units_per_em(), 1));
    const float gap = tracking * em_pixels;
    std::vector<char32_t> cps;
    float width = 0.0f;
    for (std::size_t pos = 0; pos < text.size();) {
        const char32_t cp = next_code_point(text, pos);
        cps.push_back(cp);
        width += static_cast<float>(font_->advance(cp)) * scale + gap;
    }
    const float pad = std::ceil(em_pixels * 0.25f);
    const int w = static_cast<int>(std::ceil(width + 2.0f * pad));
    const int h = static_cast<int>(std::ceil(em_pixels * 1.7f));
    if (w <= 0 || h <= 0 || w > 4096 || h > 1024) {
        return out;
    }
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h, 0);
    out.baseline = std::round(em_pixels * 1.25f);
    float pen = pad + gap * 0.5f;
    for (const char32_t cp : cps) {
        if (font_->has(cp)) {
            font_->draw(cp, scale, scale, pen, out.baseline, pixels.data(), w, h);
        }
        pen += static_cast<float>(font_->advance(cp)) * scale + gap;
    }
    out.texture = ov::overlay().textures().create(w, h, ov::Format::Alpha8, ov::Filter::Linear, pixels.data());
    out.w = static_cast<float>(w);
    out.h = static_cast<float>(h);
    return out;
}

void Drawer::release() {
    ov::TextureStore& textures = ov::overlay().textures();
    for (const LinePicture& line : lines_) {
        if (line.texture != 0) {
            textures.destroy(line.texture);
        }
    }
    lines_.clear();
    built_h_ = 0.0f;
}

void Drawer::rebuild(const VeilCreditsData& data, float picture_h) {
    release();
    built_h_ = picture_h;
    lines_.resize(data.lines.size());
    for (std::size_t i = 0; i < data.lines.size(); i++) {
        lines_[i] = render(data.lines[i].text, data.line_height * data.lines[i].size * picture_h, data.tracking);
    }
}

void Drawer::draw() {
    VeilCredits& credits = veil_credits();
    if (!credits.running()) {
        if (active_) {
            active_ = false;
            release();
            clip_.reset();
            clip_rgba_ = {};
            if (clip_texture_ != 0) {
                ov::overlay().textures().destroy(clip_texture_);
                clip_texture_ = 0;
            }
        }
        return;
    }
    ov::Overlay& overlay = ov::overlay();
    const ov::Frame& frame = overlay.frame();
    if (!frame.valid()) {
        return;
    }
    const VeilCreditsData& data = credits.data();
    const auto now = std::chrono::steady_clock::now();
    if (!active_ || generation_ != credits.generation()) {
        active_ = true;
        generation_ = credits.generation();
        last_ = now;
        clip_.reset();
        load_font(data.font);
        built_h_ = 0.0f;
    }
    // A stalled frame (a breakpoint, a dragged window) does not jump the roll.
    credits.advance(std::min(std::chrono::duration<float>(now - last_).count(), 0.25f));
    last_ = now;
    const float w = frame.picture.w, h = frame.picture.h;
    if (built_h_ != h) {
        rebuild(data, h);
    }
    const float t = credits.time();

    if (data.backdrop) {
        overlay.rect(ov::Space::Target, {0.0f, 0.0f, static_cast<float>(frame.target_w),
                                         static_cast<float>(frame.target_h)}, {0.0f, 0.0f, 0.0f, 1.0f});
    }
    const std::optional<VeilClipAt> clip = veil_clip_at(data, credits.slots(), t);
    if (clip) {
        draw_clip(data, *clip, w, h);
    }

    // The whole picture comes and goes softly at the roll's ends.
    const float ends = std::clamp(std::min(t, credits.duration() - t) / 2.5f, 0.0f, 1.0f);
    if (data.veil_strength > 0.0f) {
        if (fog_ == 0) {
            constexpr int kFogSize = 128;
            fog_ = overlay.textures().create(kFogSize, kFogSize, ov::Format::Alpha8, ov::Filter::Linear,
                                             fog_picture(kFogSize).data());
        }
        // Three sheets of the same fog at their own sizes and paces, each wandering about its own place.
        struct Sheet {
            float size, pace, phase, weight;
        };
        constexpr Sheet kSheets[] = {{2.6f, 1.0f, 0.0f, 1.0f}, {1.9f, 0.63f, 0.37f, 0.7f}, {3.3f, 0.41f, 0.71f, 0.85f}};
        const ov::Color fog{static_cast<float>(data.veil_color[0]) / 255.0f,
                            static_cast<float>(data.veil_color[1]) / 255.0f,
                            static_cast<float>(data.veil_color[2]) / 255.0f, 1.0f};
        for (const Sheet& s : kSheets) {
            const float angle = 6.2831853f * (t / data.veil_period * s.pace + s.phase);
            const float sw = w * s.size, sh_ = h * s.size;
            const float cx = w * (0.5f + 0.32f * std::sin(angle)), cy = h * (0.5f + 0.2f * std::cos(angle * 0.7f));
            ov::Color c = fog;
            // Thinner over a movie, so its picture is not washed out.
            c.a = data.veil_strength * s.weight * ends * (1.0f - 0.6f * (clip ? clip->alpha : 0.0f));
            overlay.quad(ov::Space::Picture, {cx - sw * 0.5f, cy - sh_ * 0.5f, sw, sh_}, c, fog_);
        }
    }

    for (const VeilRow& row : layout_veil(data, t, credits.duration() - data.end_clear)) {
        const LinePicture& line = lines_[row.line];
        if (line.texture == 0) {
            continue;
        }
        const VeilLine& text = data.lines[row.line];
        const std::array<std::uint8_t, 3> rgb = text.color ? *text.color : data.color;
        // The letters stand on a line 0.85 of the text's height below the row's top.
        const float x0 = w * (0.5f + row.x_offset) - line.w * 0.5f;
        const float y0 = row.y_top * h + row.height * h * 0.85f - line.baseline;
        ov::Vertex v[4];
        const float alpha[4] = {row.alpha_top, row.alpha_top, row.alpha_bottom, row.alpha_bottom};
        const float xs[4] = {x0, x0 + line.w, x0, x0 + line.w};
        const float ys[4] = {y0, y0, y0 + line.h, y0 + line.h};
        for (int i = 0; i < 4; i++) {
            v[i].x = xs[i];
            v[i].y = ys[i];
            v[i].u = (i & 1) != 0 ? 1.0f : 0.0f;
            v[i].v = i >= 2 ? 1.0f : 0.0f;
            v[i].rgba[0] = rgb[0];
            v[i].rgba[1] = rgb[1];
            v[i].rgba[2] = rgb[2];
            v[i].rgba[3] = static_cast<std::uint8_t>(std::clamp(alpha[i], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
        if (data.shadow > 0.0f) {
            // The same letters in black, a little to every side: a dark edge that holds over a bright picture.
            const float d = std::max(1.0f, row.height * h * 0.045f);
            const float offsets[4][2] = {{-d, 0.0f}, {d, 0.0f}, {0.0f, -d}, {0.0f, d}};
            for (const auto& o : offsets) {
                ov::Vertex sv[4];
                for (int i = 0; i < 4; i++) {
                    sv[i] = v[i];
                    sv[i].x += o[0];
                    sv[i].y += o[1];
                    sv[i].rgba[0] = sv[i].rgba[1] = sv[i].rgba[2] = 0;
                    sv[i].rgba[3] = static_cast<std::uint8_t>(static_cast<float>(v[i].rgba[3]) * data.shadow * 0.6f);
                }
                const ov::Vertex shadow[6] = {sv[0], sv[1], sv[2], sv[2], sv[1], sv[3]};
                overlay.list().triangles(ov::Space::Picture, shadow, line.texture);
            }
        }
        const ov::Vertex quad[6] = {v[0], v[1], v[2], v[2], v[1], v[3]};
        overlay.list().triangles(ov::Space::Picture, quad, line.texture);
    }
}

// The movie's picture of this moment behind the lines: as tall as the picture, in the middle, its sides running out
// into the black when the screen is wider than the movie.
void Drawer::draw_clip(const VeilCreditsData& data, const VeilClipAt& at, float w, float h) {
    if (clip_ == nullptr || clip_index_ != at.clip) {
        clip_.reset();
        clip_index_ = at.clip;
        clip_frame_ = 0;
        const std::string& path = data.backgrounds[at.clip].movie;
        const sh::fmv::Movie* movie = sh::fmv::movie_list().find(path);
        const int file = sh::loader::disc_files().find(path);
        if (movie == nullptr || file < 0 || !sh::disc::available()) {
            SH_LOG_WARN(RENDER, "[CREDITS] background %s: no such movie on the disc", path.c_str());
        } else {
            const std::uint32_t first = sh::loader::disc_files().first_sector(file);
            clip_ = std::make_unique<sh::fmv::MovieClip>(movie->sectors, [first](std::uint32_t index, std::uint8_t* dst) {
                return sh::disc::read_sector(static_cast<int>(first + index), sh::disc::SectorKind::Xa, dst);
            });
        }
        // An empty reader stands for a movie that cannot be read, so it is asked for once.
        if (clip_ == nullptr) {
            clip_ = std::make_unique<sh::fmv::MovieClip>(0, nullptr);
        }
    }
    clip_->seek(at.movie_time);
    if (clip_->rgb().empty()) {
        return;
    }
    ov::TextureStore& textures = ov::overlay().textures();
    if (clip_->frame() != clip_frame_ || clip_texture_ == 0) {
        clip_frame_ = clip_->frame();
        const int cw = clip_->width(), ch = clip_->height();
        clip_rgba_.resize(static_cast<std::size_t>(cw) * ch * 4);
        const std::uint8_t* rgb = clip_->rgb().data();
        for (std::size_t i = 0, n = static_cast<std::size_t>(cw) * ch; i < n; i++) {
            clip_rgba_[i * 4 + 0] = rgb[i * 3 + 0];
            clip_rgba_[i * 4 + 1] = rgb[i * 3 + 1];
            clip_rgba_[i * 4 + 2] = rgb[i * 3 + 2];
            clip_rgba_[i * 4 + 3] = 255;
        }
        if (clip_texture_ == 0 || cw != clip_w_ || ch != clip_h_) {
            if (clip_texture_ != 0) {
                textures.destroy(clip_texture_);
            }
            clip_texture_ = textures.create(cw, ch, ov::Format::Rgba8, ov::Filter::Linear, clip_rgba_.data());
            clip_w_ = cw;
            clip_h_ = ch;
        } else {
            textures.update(clip_texture_, cw, ch, clip_rgba_.data());
        }
    }
    if (clip_texture_ == 0) {
        return;
    }
    // The disc's movies are 4:3 pictures whatever their pixel size.
    const float pw = std::min(w, h * 4.0f / 3.0f), ph = pw * 3.0f / 4.0f;
    const float x0 = (w - pw) * 0.5f, y0 = (h - ph) * 0.5f;
    ov::Overlay& overlay = ov::overlay();
    overlay.quad(ov::Space::Picture, {x0, y0, pw, ph}, {data.dim, data.dim, data.dim, at.alpha}, clip_texture_);
    if (w - pw > 2.0f) {
        const float band = pw * 0.08f;
        for (int side = 0; side < 2; side++) {
            const float outer = side == 0 ? x0 - 1.0f : x0 + pw + 1.0f;
            const float inner = side == 0 ? x0 + band : x0 + pw - band;
            ov::Vertex v[4];
            const float xs[4] = {outer, inner, outer, inner};
            const float ys[4] = {y0, y0, y0 + ph, y0 + ph};
            for (int i = 0; i < 4; i++) {
                v[i].x = xs[i];
                v[i].y = ys[i];
                v[i].rgba[0] = v[i].rgba[1] = v[i].rgba[2] = 0;
                v[i].rgba[3] = (i & 1) == 0 ? 255 : 0;
            }
            const ov::Vertex edge[6] = {v[0], v[1], v[2], v[2], v[1], v[3]};
            overlay.list().triangles(ov::Space::Picture, edge, 0);
        }
    }
}

Drawer& drawer() {
    static Drawer d;
    return d;
}

}  // namespace

void veil_credits_init() {
    veil_credits().set_loader([](const std::string& file) {
        std::string source;
        Result<VeilCreditsData> data = load_veil_credits(PcPort_GetGameDataPath(), mods_dir(), file, &source);
        if (data) {
            for (VeilClip& clip : data.value().backgrounds) {
                const sh::fmv::Movie* movie = sh::fmv::movie_list().find(clip.movie);
                if (movie == nullptr) {
                    return Result<VeilCreditsData>::fail(source + ": background \"" + clip.movie +
                                                         "\" is no movie of config/movie_files.json");
                }
                // A part without an end runs to where the game stops the movie (seven frames short of its file).
                const float end = sh::fmv::movie_seconds(movie->sectors) - 7.0f / sh::fmv::kMovieFramesPerSecond;
                if (clip.to <= clip.from) {
                    clip.to = end;
                }
                if (clip.to <= clip.from) {
                    return Result<VeilCreditsData>::fail(source + ": background \"" + clip.movie +
                                                         "\" starts after the movie's end");
                }
            }
            SH_LOG("[CREDITS] %s: %zu lines, %zu backgrounds", source.c_str(), data.value().lines.size(),
                   data.value().backgrounds.size());
        }
        return data;
    });
}

void draw_veil_credits() { drawer().draw(); }

}  // namespace sh::screens
