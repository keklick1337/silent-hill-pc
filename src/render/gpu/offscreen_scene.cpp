// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Off-screen scene pictures (offscreen_scene.h): a scene renderer of its own on the window's device, a colour and a
// depth target, one command list of its own after the frame's present, then a synchronous readback when the job asks for the pixels.

#include "render/gpu/offscreen_scene.h"

#include "engine/log/sh_log.h"
#include "render/gpu/device_host.h"
#include "render/gpu/frame_driver.h"
#include "render/gpu/renderer.h"
#include "render/rhi/prim_batch.h"
#include "render/gpu/atmosphere_pass.h"
#include "render/gpu/render_state.h"
#include "render/shaderstate/shaderstate.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <span>

namespace sh::gpu {
namespace {

struct State {
    std::optional<OffscreenScene> job;
    std::vector<std::uint8_t> picture;
    int picture_w = 0, picture_h = 0;
    bool fresh = false;
    std::uint64_t drawn = 0;
    int drawn_w = 0, drawn_h = 0;
    bool listening = false;
    rhi::Device* device = nullptr;
    std::unique_ptr<scene::SceneRenderer> scene;
    rhi::TextureH color, depth;
    int target_w = 0, target_h = 0;
    int failures = 0;
    double last_ms = 0.0;
    OffscreenCost cost;
};

State& state() {
    static State* s = new State;  // the device's objects are released with it, not at static destruction
    return *s;
}

void release_targets(State& s) {
    if (s.device == nullptr) return;
    if (s.color) s.device->destroy(s.color);
    if (s.depth) s.device->destroy(s.depth);
    s.color = {};
    s.depth = {};
    s.target_w = s.target_h = 0;
}

bool ensure_targets(State& s, int w, int h) {
    if (s.color && s.target_w == w && s.target_h == h) return true;
    release_targets(s);
    const auto uw = static_cast<std::uint32_t>(w), uh = static_cast<std::uint32_t>(h);
    auto c = s.device->createTexture({rhi::TextureFormat::RGBA8, uw, uh, rhi::kUsageSampled | rhi::kUsageColorTarget,
                                      "offscreen scene colour"});
    auto d = s.device->createTexture(
        {rhi::TextureFormat::D24S8, uw, uh, rhi::kUsageDepthStencilTarget, "offscreen scene depth"});
    if (!c || !d) {
        if (c) s.device->destroy(c.value());
        if (d) s.device->destroy(d.value());
        return false;
    }
    s.color = c.value();
    s.depth = d.value();
    s.target_w = w;
    s.target_h = h;
    return true;
}

void fail(State& s, const std::string& what) {
    if (s.failures++ < 4) SH_WARN("[GPU] offscreen scene: %s", what.c_str());
}

std::array<float, 3> to_view(const scene::Camera& c, const std::array<float, 3>& p, bool point) {
    std::array<float, 3> out{};
    for (std::size_t r = 0; r < 3; ++r) {
        double v = point ? c.trans[r] : 0.0;
        for (std::size_t k = 0; k < 3; ++k) v += c.rot[r * 3 + k] * static_cast<double>(p[k]);
        out[r] = static_cast<float>(v);
    }
    return out;
}

// The map's fog as the game's frames have it, and the frame's lights for this picture's camera: the nearest to the
// eye that can reach in front of it, and the sun kept out of the rooms by the map's roofs. No shadow map is this
// picture's, so none is used.
void world_look(const scene::Frame& frame, Renderer& r, scene::View* view, std::array<float, 4>* clear) {
    const shaderstate::FogRamp& ramp = shaderstate::fogRamp();
    std::memcpy(view->fog.params.data(), ramp.params(), sizeof(float) * view->fog.params.size());
    std::memcpy(view->fog.ramp.data(), ramp.ramp(), sizeof(float) * view->fog.ramp.size());
    view->fog_ramp = r.prims().fogRamp();
    const render::Fog& fog = render::fog();
    view->fs.fog = {fog.color[0], fog.color[1], fog.color[2], fog.strength};
    view->fs.modes[1] = fog.soft != 0 ? 1.0f : 0.0f;
    view->fs.modes[2] = render::graphics().texture_filter > 0 ? 1.0f : 0.0f;
    if (view->fog.params[0] > 0.5f && fog.strength > 0.0f)
        *clear = {fog.color[0] * fog.strength, fog.color[1] * fog.strength, fog.color[2] * fog.strength, 1.0f};

    scene::LightBlock& b = view->lights;
    b = {};
    if (render::atmosphere().map_lights == 0 && render::graphics().extra_lights == 0) return;
    const bool all = render::atmosphere().map_lights != 0;
    struct Near {
        float dist;
        std::array<float, 3> at;
        const scene::FrameLight* light;
    };
    std::vector<Near> near;
    for (const scene::FrameLight& l : frame.lights) {
        if (l.range <= 0.0f || (!all && !l.extra)) continue;
        const std::array<float, 3> p = to_view(frame.camera, l.position, true);
        if (p[2] + l.range < 0.0f) continue;
        near.push_back({std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]), p, &l});
    }
    std::sort(near.begin(), near.end(), [](const Near& a, const Near& c) { return a.dist < c.dist; });
    const std::size_t n = std::min(near.size(), scene::kSceneLights);
    for (std::size_t i = 0; i < n; ++i) {
        const scene::FrameLight& l = *near[i].light;
        const std::array<float, 3> d = to_view(frame.camera, l.direction, false);
        b.pos[i] = {near[i].at[0], near[i].at[1], near[i].at[2], l.range};
        b.dir[i] = {d[0], d[1], d[2], l.cos_outer};
        b.color[i] = {l.color[0], l.color[1], l.color[2], l.cos_inner};
    }
    b.info[0] = static_cast<float>(n);
    if (all && frame.sun.on) {
        const std::array<float, 3> d = to_view(frame.camera, frame.sun.direction, false);
        b.info[1] = 1.0f;
        b.sun_dir = {d[0], d[1], d[2], 0.0f};
        b.sun_color = {frame.sun.color[0], frame.sun.color[1], frame.sun.color[2], frame.sun.radius};
        const std::size_t roofs = std::min(frame.sun.ceilings.size(), scene::kSceneCeilings);
        for (std::size_t i = 0; i < roofs; ++i) {
            const std::array<float, 5>& c = frame.sun.ceilings[i];
            const std::array<float, 3> corner = to_view(frame.camera, {c[0], c[4], c[1]}, true);
            const std::array<float, 3> e1 = to_view(frame.camera, {c[2] - c[0], 0.0f, 0.0f}, false);
            const std::array<float, 3> e2 = to_view(frame.camera, {0.0f, 0.0f, c[3] - c[1]}, false);
            b.ceilings[i * 3] = {corner[0], corner[1], corner[2], 0.0f};
            b.ceilings[i * 3 + 1] = {e1[0], e1[1], e1[2], 0.0f};
            b.ceilings[i * 3 + 2] = {e2[0], e2[1], e2[2], 0.0f};
        }
        b.shadow[2] = static_cast<float>(roofs);
    }
}

void run() {
    State& s = state();
    if (!s.job) return;
    OffscreenScene job = std::move(*s.job);
    s.job.reset();
    const auto began = std::chrono::steady_clock::now();
    Renderer* r = renderer();
    if (r == nullptr || r->host().lost() || r->host().frame_open()) return;
    rhi::Device& device = r->device();
    if (s.device != &device) {
        // A new device (renderer switch): the old one took its objects with it, so the old renderer is let go
        // without its destructor (which would release them on the dead device).
        (void)s.scene.release();
        s.color = s.depth = {};
        s.target_w = s.target_h = 0;
        s.device = &device;
    }
    if (!s.scene) {
        auto made = scene::SceneRenderer::create(device, rhi::TextureFormat::RGBA8);
        if (!made) return fail(s, made.error());
        s.scene = std::move(made.value());
    }
    const int w = std::clamp(job.width, 16, 2048), h = std::clamp(job.height, 16, 2048);
    if (!ensure_targets(s, w, h)) return fail(s, "targets");

    rhi::CommandList* cmd = device.begin();
    if (cmd == nullptr) return;
    job.frame.serial = ~0ull - static_cast<std::uint64_t>(s.failures);  // never one of the game's frames
    const auto ms_since = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    if (auto p = s.scene->prepare(*cmd, job.frame); !p) {
        (void)device.submit();
        return fail(s, p.error());
    }
    s.cost = {};
    s.cost.prepare = ms_since(began);
    s.cost.cells = static_cast<int>(job.frame.cells.size());
    s.cost.objects = static_cast<int>(job.frame.objects.size());
    s.cost.meshes = static_cast<int>(job.frame.prelit.size());
    const auto draw_began = std::chrono::steady_clock::now();
    scene::View view;
    view.fs.fog[3] = 0.0f;
    if (job.world_look && !job.full_bright) world_look(job.frame, *r, &view, &job.clear);
    rhi::RenderPassDesc desc;
    desc.color = {s.color, rhi::LoadOp::Clear, rhi::StoreOp::Store, job.clear};
    desc.depthStencil = {s.depth, rhi::LoadOp::Clear, rhi::StoreOp::DontCare, 1.f, 0};
    desc.name = "preview";
    rhi::RenderPass* pass = cmd->beginRenderPass(desc);
    if (pass == nullptr) {
        (void)device.submit();
        return fail(s, "render pass");
    }
    pass->setViewport({0.f, 0.f, static_cast<float>(w), static_cast<float>(h), 0.f, 1.f});

    view.ortho = rhi::orthoProjection(0.f, static_cast<float>(w), static_cast<float>(h), 0.f, -1.f, 1.f);
    view.sz_max = job.depth_far;
    view.pixel_w = static_cast<float>(w);
    view.pixel_h = static_cast<float>(h);

    // The editor's world overrides are not this picture's: only its own wireframe applies while it is drawn.
    scene::ViewerOverrides kept = scene::viewer_overrides();
    scene::viewer_overrides() = scene::ViewerOverrides{};
    scene::viewer_overrides().active = job.wireframe || job.full_bright;
    scene::viewer_overrides().wireframe = job.wireframe;
    scene::viewer_overrides().full_bright = job.full_bright;
    (void)s.scene->draw(*pass, job.frame, view, -1);
    for (std::size_t i = 0; i < job.frame.prelit.size(); ++i) (void)s.scene->draw(*pass, job.frame, view, static_cast<int>(i));
    for (std::size_t i = 0; i < job.frame.objects.size(); ++i)
        (void)s.scene->draw(*pass, job.frame, view, scene::kObjectItem + static_cast<int>(i));
    scene::viewer_overrides() = std::move(kept);
    cmd->endRenderPass();
    s.cost.draw = ms_since(draw_began);
    const auto submit_began = std::chrono::steady_clock::now();
    if (auto sub = device.submit(); !sub) return fail(s, sub.error());
    s.cost.submit = ms_since(submit_began);
    s.drawn_w = w;
    s.drawn_h = h;
    ++s.drawn;
    if (job.read_back || !device.caps().fragCoordTopLeft) {
        const auto read_began = std::chrono::steady_clock::now();
        s.picture.resize(static_cast<std::size_t>(w) * h * 4);
        if (auto rb = device.readback(s.color, {0, 0, w, h}, std::as_writable_bytes(std::span(s.picture))); !rb)
            return fail(s, rb.error());
        s.cost.readback = ms_since(read_began);
        for (std::size_t i = 3; i < s.picture.size(); i += 4) s.picture[i] = 0xFF;
        s.picture_w = w;
        s.picture_h = h;
        s.fresh = true;
    }
    s.last_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
}

}  // namespace

void request_offscreen_scene(OffscreenScene job) {
    State& s = state();
    s.job = std::move(job);
    if (!s.listening) {
        add_frame_end_listener(&run);
        s.listening = true;
    }
}

rhi::TextureH offscreen_picture_target(int* width, int* height, std::uint64_t* serial) {
    State& s = state();
    if (width) *width = s.drawn_w;
    if (height) *height = s.drawn_h;
    if (serial) *serial = s.drawn;
    Renderer* r = renderer();
    if (r == nullptr || s.device != &r->device() || !s.color || !s.device->caps().fragCoordTopLeft) return {};
    return s.color;
}

double offscreen_scene_ms() { return state().last_ms; }
OffscreenCost offscreen_scene_cost() { return state().cost; }

bool take_offscreen_picture(std::vector<std::uint8_t>* rgba, int* width, int* height) {
    State& s = state();
    if (!s.fresh) return false;
    s.fresh = false;
    if (rgba) *rgba = s.picture;
    if (width) *width = s.picture_w;
    if (height) *height = s.picture_h;
    return true;
}

}  // namespace sh::gpu
