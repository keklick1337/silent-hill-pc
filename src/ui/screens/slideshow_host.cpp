// SPDX-License-Identifier: GPL-3.0-or-later
//
// The slideshow on the engine's overlay (engine/screens/slideshow.h): its pictures found through the mods, read as
// they come (the one shown, the one changing in and the next) and kept as textures only while needed; each frame
// black over the whole screen, the pictures fitted into the game's picture and the white and black veils of the
// changes over them. The overlay is drawn the same by every renderer. Time is the wall clock's, as the music's.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "engine/log/sh_log.h"
#include "engine/mods/registry.h"
#include "engine/screens/screens_view.h"
#include "engine/screens/slideshow.h"
#include "formats/png/stb_png.h"
#include "render/overlay/overlay.h"

extern "C" {
const char* ShGameData_Path(void);
}

namespace sh::screens {
namespace {

namespace ov = sh::overlay;

class Drawer {
public:
    void draw();

private:
    struct Picture {
        ov::TextureId texture = 0;
        int w = 0, h = 0;
    };

    // The picture of slide i as a texture, read on first use; nullptr when it cannot be read.
    const Picture* picture(const SlideshowData& data, int i);
    void forget(const std::vector<int>& keep);
    void draw_picture(const Picture& p, float alpha, float w, float h);

    std::uint32_t generation_ = 0;
    bool active_ = false;
    std::map<int, std::optional<Picture>> pictures_;
    std::chrono::steady_clock::time_point last_{};
};

const Drawer::Picture* Drawer::picture(const SlideshowData& data, int i) {
    if (i < 0 || static_cast<std::size_t>(i) >= data.slides.size()) {
        return nullptr;
    }
    if (const auto it = pictures_.find(i); it != pictures_.end()) {
        return it->second ? &*it->second : nullptr;
    }
    std::optional<Picture>& slot = pictures_[i];
    const Slide& slide = data.slides[static_cast<std::size_t>(i)];
    std::ifstream in(slide.path, std::ios::binary);
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int w = 0, h = 0;
    unsigned char* rgba =
        bytes.empty() ? nullptr : sh_png_stb_load_rgba(bytes.data(), static_cast<int>(bytes.size()), &w, &h);
    if (rgba == nullptr) {
        SH_LOG_WARN(RENDER, "[SLIDESHOW] %s is not a picture that can be read", slide.path.string().c_str());
        return nullptr;
    }
    Picture p;
    p.w = w;
    p.h = h;
    p.texture = ov::overlay().textures().create(w, h, ov::Format::Rgba8,
                                                data.smooth ? ov::Filter::Linear : ov::Filter::Nearest, rgba);
    sh_png_stb_free(rgba);
    slot = p;
    return &*slot;
}

void Drawer::forget(const std::vector<int>& keep) {
    for (auto it = pictures_.begin(); it != pictures_.end();) {
        if (std::find(keep.begin(), keep.end(), it->first) != keep.end()) {
            ++it;
            continue;
        }
        if (it->second && it->second->texture != 0) {
            ov::overlay().textures().destroy(it->second->texture);
        }
        it = pictures_.erase(it);
    }
}

// As large as the game's picture lets it be, in its middle, with its own proportions.
void Drawer::draw_picture(const Picture& p, float alpha, float w, float h) {
    if (p.texture == 0 || p.w <= 0 || p.h <= 0 || alpha <= 0.0f) {
        return;
    }
    const float aspect = static_cast<float>(p.w) / static_cast<float>(p.h);
    const float pw = std::min(w, h * aspect), ph = pw / aspect;
    ov::overlay().quad(ov::Space::Picture, {(w - pw) * 0.5f, (h - ph) * 0.5f, pw, ph},
                       {1.0f, 1.0f, 1.0f, std::min(alpha, 1.0f)}, p.texture);
}

void Drawer::draw() {
    Slideshow& show = slideshow();
    if (!show.running()) {
        if (active_) {
            active_ = false;
            forget({});
        }
        return;
    }
    ov::Overlay& overlay = ov::overlay();
    const ov::Frame& frame = overlay.frame();
    if (!frame.valid()) {
        return;
    }
    const SlideshowData& data = show.data();
    const auto now = std::chrono::steady_clock::now();
    if (!active_ || generation_ != show.generation()) {
        forget({});
        active_ = true;
        generation_ = show.generation();
        last_ = now;
    }
    // A stalled frame (a breakpoint, a dragged window) does not jump the pictures.
    show.advance(std::min(std::chrono::duration<float>(now - last_).count(), 0.25f));
    last_ = now;
    if (!show.running()) {
        return;
    }
    const SlideshowFrame at = slideshow_at(data, show.time());
    // The next picture is read a whole picture ahead, so a change never waits for a file.
    forget({at.below, at.above, at.current, at.current + 1});
    const Picture* below = picture(data, at.below);
    const Picture* above = picture(data, at.above);
    picture(data, at.current + 1);

    const float w = frame.picture.w, h = frame.picture.h;
    overlay.rect(ov::Space::Target, {0.0f, 0.0f, static_cast<float>(frame.target_w), static_cast<float>(frame.target_h)},
                 {0.0f, 0.0f, 0.0f, 1.0f});
    if (below != nullptr) {
        draw_picture(*below, 1.0f, w, h);
    }
    if (above != nullptr) {
        draw_picture(*above, at.above_alpha, w, h);
    }
    if (at.white > 0.0f) {
        overlay.rect(ov::Space::Picture, {0.0f, 0.0f, w, h}, {1.0f, 1.0f, 1.0f, std::min(at.white, 1.0f)});
    }
    if (at.black > 0.0f) {
        overlay.rect(ov::Space::Target,
                     {0.0f, 0.0f, static_cast<float>(frame.target_w), static_cast<float>(frame.target_h)},
                     {0.0f, 0.0f, 0.0f, std::min(at.black, 1.0f)});
    }
}

Drawer& drawer() {
    static Drawer d;
    return d;
}

}  // namespace

void slideshow_init() {
    slideshow().set_resolver([](const std::string& image) -> std::optional<std::filesystem::path> {
        if (const auto modded = sh::mods::registry().find(image)) {
            return *modded;
        }
        std::error_code ec;
        const std::filesystem::path file = std::filesystem::path(ShGameData_Path()) / image;
        if (std::filesystem::is_regular_file(file, ec)) {
            return file;
        }
        return std::nullopt;
    });
}

void draw_slideshow() { drawer().draw(); }

}  // namespace sh::screens
