// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Console commands that write what the game shows or holds to files: shot, shotwin, shotseq, vramdump,
// dump.

#include "engine/debug/command_services.h"
#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/debug/commands/frame_capture.h"
#include "engine/debug/commands/frame_image.h"
#include "engine/debug/overlay/debug_overlay.h"
#include "engine/platform/window.h"
#include "features/dump/game_dump.h"
#include "render/gpu/device_host.h"
#include "render/gpu/frame_driver.h"
#include "render/gpu/renderer.h"
#include "render/gpu/split_renderer.h"
#include "render/gpu/targets.h"
#include "render/overlay/overlay.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace sh::debug {

namespace {

using namespace sh::debug::commands;

constexpr std::size_t kLongestPath = 511;

// The renderer's composed frame; empty when there is none or it cannot be read back.
enum class GrabFailure { None, NoFrame, ReadFailed };

GrabFailure grab_frame(FrameImage& image) {
    sh::gpu::Renderer* renderer = sh::gpu::renderer();
    int width = 0, height = 0;
    if (renderer == nullptr || !renderer->frame_size(&width, &height) || width <= 0 || height <= 0) {
        return GrabFailure::NoFrame;
    }
    image.width = width;
    image.height = height;
    image.rgba.resize(static_cast<std::size_t>(width) * height * 4);
    if (!renderer->read_frame_rgba(image.rgba.data(), width * height * 4)) return GrabFailure::ReadFailed;
    return GrabFailure::None;
}

// `shotseq`: the frames are kept in memory and encoded after the last one, so writing PNGs does not slow the
// frames being captured.
class ShotSequence {
public:
    void start(std::string prefix, int frames) {
        prefix_ = std::move(prefix);
        left_ = frames;
        frames_.clear();
        notes_.clear();
    }

    void frame(const char* note) {
        if (left_ <= 0) return;
        FrameImage image;
        if (grab_frame(image) != GrabFailure::None) return;
        frames_.push_back(std::move(image));
        notes_.emplace_back(note != nullptr ? note : "");
        if (--left_ == 0) write();
    }

private:
    void write() {
        std::FILE* index = std::fopen((prefix_ + ".txt").c_str(), "w");
        for (std::size_t i = 0; i < frames_.size(); ++i) {
            char number[16];
            std::snprintf(number, sizeof(number), "%03d", static_cast<int>(i));
            frames_[i].make_opaque();
            (void)write_png(frames_[i], prefix_ + "_" + number + ".png");
            if (index != nullptr) std::fprintf(index, "%s %s\n", number, notes_[i].c_str());
        }
        if (index != nullptr) std::fclose(index);
        char line[kLineLimit + 1];
        std::snprintf(line, sizeof(line), "shotseq: %d frames at %s_NNN.png", static_cast<int>(frames_.size()),
                      prefix_.c_str());
        console_print(line);
        frames_.clear();
        notes_.clear();
    }

    std::string prefix_;
    int left_ = 0;
    std::vector<FrameImage> frames_;
    std::vector<std::string> notes_;
};

ShotSequence& shot_sequence() {
    static ShotSequence sequence;
    return sequence;
}

// The overlay of the last presented frame painted over a window-sized picture on the CPU, as the present step blends
// it: the console, the debug menu, the free camera's card. Its quads are axis-aligned, so every triangle is filled
// with its texture sampled at the nearest texel.
void paint_overlay(FrameImage& image, sh::overlay::Overlay& overlay, const sh::overlay::DrawList& list) {
    const std::vector<sh::overlay::Vertex>& v = list.vertices();
    for (const sh::overlay::Batch& batch : list.batches()) {
        const sh::overlay::TextureStore::Texture* tex =
            batch.texture != 0 ? overlay.textures().find(batch.texture) : nullptr;
        // A device texture has no pixels here: they are read for this capture only.
        sh::overlay::TextureStore::Texture read;
        if (tex != nullptr && tex->external && sh::gpu::renderer() != nullptr) {
            read.w = tex->w;
            read.h = tex->h;
            read.pixels.resize(static_cast<std::size_t>(read.w) * read.h * 4);
            const bool got = static_cast<bool>(sh::gpu::renderer()->device().readback(
                tex->external, {0, 0, read.w, read.h}, std::as_writable_bytes(std::span(read.pixels))));
            for (std::size_t i = 3; i < read.pixels.size(); i += 4) read.pixels[i] = 0xFF;
            tex = got ? &read : nullptr;
        }
        for (std::uint32_t t = batch.first; t + 2 < batch.first + batch.count; t += 3) {
            const sh::overlay::Vertex& a = v[t];
            const sh::overlay::Vertex& b = v[t + 1];
            const sh::overlay::Vertex& c = v[t + 2];
            const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (area == 0.0f) continue;
            int x0 = static_cast<int>(std::floor(std::min({a.x, b.x, c.x})));
            int x1 = static_cast<int>(std::ceil(std::max({a.x, b.x, c.x})));
            int y0 = static_cast<int>(std::floor(std::min({a.y, b.y, c.y})));
            int y1 = static_cast<int>(std::ceil(std::max({a.y, b.y, c.y})));
            if (batch.scissored) {
                x0 = std::max(x0, batch.scissor.x);
                y0 = std::max(y0, batch.scissor.y);
                x1 = std::min(x1, batch.scissor.x + batch.scissor.w);
                y1 = std::min(y1, batch.scissor.y + batch.scissor.h);
            }
            x0 = std::max(x0, 0);
            y0 = std::max(y0, 0);
            x1 = std::min(x1, image.width);
            y1 = std::min(y1, image.height);
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                    const float wa = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
                    const float wb = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
                    const float wc = 1.0f - wa - wb;
                    if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
                    float r = (a.rgba[0] * wa + b.rgba[0] * wb + c.rgba[0] * wc) / 255.0f;
                    float g = (a.rgba[1] * wa + b.rgba[1] * wb + c.rgba[1] * wc) / 255.0f;
                    float bl = (a.rgba[2] * wa + b.rgba[2] * wb + c.rgba[2] * wc) / 255.0f;
                    float al = (a.rgba[3] * wa + b.rgba[3] * wb + c.rgba[3] * wc) / 255.0f;
                    if (tex != nullptr && tex->w > 0 && tex->h > 0 && !tex->pixels.empty()) {
                        const float u = a.u * wa + b.u * wb + c.u * wc;
                        const float tv = a.v * wa + b.v * wb + c.v * wc;
                        const int tx = std::clamp(static_cast<int>(u * tex->w), 0, tex->w - 1);
                        const int ty = std::clamp(static_cast<int>(tv * tex->h), 0, tex->h - 1);
                        const std::size_t at = static_cast<std::size_t>(ty) * tex->w + tx;
                        if (tex->format == sh::overlay::Format::Alpha8) {
                            al *= tex->pixels[at] / 255.0f;
                        } else {
                            r *= tex->pixels[at * 4] / 255.0f;
                            g *= tex->pixels[at * 4 + 1] / 255.0f;
                            bl *= tex->pixels[at * 4 + 2] / 255.0f;
                            al *= tex->pixels[at * 4 + 3] / 255.0f;
                        }
                    }
                    std::uint8_t* dst = &image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4];
                    dst[0] = static_cast<std::uint8_t>(dst[0] + (r * 255.0f - dst[0]) * al);
                    dst[1] = static_cast<std::uint8_t>(dst[1] + (g * 255.0f - dst[1]) * al);
                    dst[2] = static_cast<std::uint8_t>(dst[2] + (bl * 255.0f - dst[2]) * al);
                }
            }
        }
    }
}

RunFn shot_command(bool whole_window, bool with_overlay = false) {
    return [whole_window, with_overlay](Context& ctx, const Args& args) {
        say_text(ctx, save_screenshot(args.joined(0), whole_window, with_overlay));
        return done();
    };
}

}  // namespace

std::string save_screenshot(const std::string& path, bool whole_window, bool with_overlay) {
    FrameImage image;
    switch (grab_frame(image)) {
        case GrabFailure::NoFrame: return "shot: no frame to capture";
        case GrabFailure::ReadFailed: return "shot: frame read failed";
        case GrabFailure::None: break;
    }
    image.make_opaque();

    if (whole_window) {
        sh::gpu::Renderer* renderer = sh::gpu::renderer();
        int window_w = 0, window_h = 0, left = 0, top = 0, width = 0, height = 0;
        renderer->host().drawable_size(&window_w, &window_h);
        renderer->targets().present_rect(&left, &top, &width, &height);
        image = place_in_window(image, window_w, window_h, left, top, width, height);
        if (image.empty()) return "shotwin: no window to capture";
        if (with_overlay) {
            paint_overlay(image, sh::overlay::overlay(), sh::overlay::overlay().list());
            // Then what lies over the window after the present: the touch controls, the crosshair.
            paint_overlay(image, sh::overlay::window_overlay(), sh::gpu::last_window_overlay());
        }
    }

    const std::string file =
        path.empty() ? "screenshot-" + std::to_string(static_cast<unsigned>(SDL_GetTicks())) + ".png"
                     : path.substr(0, kLongestPath);
    const Result<std::size_t> written = write_png(image, file);
    if (!written) return "shot: " + written.error();
    return "shot: " + file + " (" + std::to_string(image.width) + "x" + std::to_string(image.height) + ", " +
           std::to_string(written.value()) + " bytes)";
}

void shot_sequence_frame(const char* note) { shot_sequence().frame(note); }

namespace commands {

void register_capture_commands(Registry& registry) {
    add(registry, "shot", "system", "save a screenshot (PNG)", {arg("file", ArgType::String, true, "output path")},
        shot_command(false), {"screenshot"});
    add(registry, "shotwin", "system",
        "save a screenshot of the whole window (PNG): the frame where the present places it",
        {arg("file", ArgType::String, true, "output path")}, shot_command(true));
    add(registry, "shotui", "system",
        "save the whole window as the player sees it (PNG): the console, the debug menu and the cards included",
        {arg("file", ArgType::String, true, "output path")}, shot_command(true, true));

    add(registry, "shotseq", "debug", "save every presented frame as <prefix>_NNN.png with a <prefix>.txt index",
        {arg("prefix", ArgType::String, false, "output path prefix"), arg("frames", ArgType::Int, false, "1..400")},
        [](Context& ctx, const Args& args) {
            const std::vector<std::string> words = spaced_words(args);
            const int frames = words.size() >= 2 ? whole(words[1]) : 0;
            if (frames <= 0 || frames > 400) {
                say(ctx, "shotseq <path prefix> <frames 1..400>: every presented frame from the next one on");
                return done();
            }
            shot_sequence().start(words[0].substr(0, kLongestPath), frames);
            return done();
        });

    add(registry, "vramdump", "debug", "write the video memory (1024x512) to a TGA",
        {arg("file", ArgType::String, true, "output path, default VRAM.TGA")}, [](Context& ctx, const Args& args) {
            const std::string typed = args.joined(0);
            const char* path = typed.empty() ? "VRAM.TGA" : typed.c_str();
            say(ctx, sh::platform::save_vram_tga(path) ? "VRAM written to %s" : "vramdump: cannot write %s", path);
            return done();
        });

    // The state dump of a bug report: a folder with dump.json, shot.png and state.sav under a short id.
    add(registry, "dump", "debug",
        "snapshot the situation into dumps/<id>/ (dump.json, shot.png, state.sav), or restore one",
        {arg("note", ArgType::Rest, true, "a note for the report, or: load <id>")},
        [](Context& ctx, const Args& args) -> Result<void> {
            const std::string text = args.joined(0);
            char id[32] = {0};
            char extra = 0;
            if (std::sscanf(text.c_str(), "load %31s %c", id, &extra) == 1) {
                auto folder = sh::dump::load(id);
                if (!folder) return Result<void>::fail(folder.error());
                ctx.out.info(std::string("dump ") + id + " is being restored from " + folder.value());
                return done();
            }
            auto written = sh::dump::write(text);
            if (!written) return Result<void>::fail(written.error());
            ctx.out.info("dump " + written.value().id + " written to " + written.value().folder);
            return done();
        },
        {}, "dump [note...]   writes <exe dir>/dumps/<id>/ and prints the id\ndump load <id>   restores that dump");
}

}  // namespace commands
}  // namespace sh::debug
