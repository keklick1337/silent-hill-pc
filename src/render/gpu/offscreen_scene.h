// Scene pictures drawn off screen (the editor's model viewer): a scene frame the caller builds
// (posed meshes and library models in its own view space) is drawn by a scene renderer of its own into an RGBA
// target of the asked size, after the frame's present (a frame-end listener of the frame driver), and read back for the caller to show (an overlay texture).
// One job at a time: a new request replaces the one not yet drawn. Nothing runs while nobody asks.
#pragma once

#include "render/rhi/rhi.h"
#include "render/scene/scene.h"

#include <array>
#include <cstdint>
#include <vector>

namespace sh::gpu {

struct OffscreenScene {
    scene::Frame frame;            // camera, light and the meshes; frame.h and the centre are in target pixels
    int width = 0, height = 0;     // the target, pixels (clamped to 16..2048)
    std::array<float, 4> clear{0.12f, 0.12f, 0.14f, 1.0f};
    bool wireframe = false;
    bool full_bright = false;      // flat light instead of the frame's (scene::ViewerOverrides::full_bright)
    float depth_far = 65535.0f;    // view depth at the far end of the depth buffer
    // The world's look on the frame: the map's fog as the game has it now (its colour behind everything) and the
    // frame's map lights and sun, without their shadows. Off: no fog and the frame's own light only.
    bool world_look = false;
    // Off: the picture stays on the device (offscreen_picture_target) and nothing waits for it. The read back
    // waits until the device has drawn everything queued before it, which a busy frame makes long.
    bool read_back = true;
};

void request_offscreen_scene(OffscreenScene job);
// The last picture drawn: true once, when a new one came back since the last call (rows top first).
bool take_offscreen_picture(std::vector<std::uint8_t>* rgba, int* width, int* height);
// The device's texture the last picture was drawn into, to show it without a read back: empty where a target's
// rows are not top first (then every picture is read back). Its handle changes with the picture's size; `serial`
// counts the pictures drawn.
rhi::TextureH offscreen_picture_target(int* width, int* height, std::uint64_t* serial);
// How long the last picture took on the CPU side, milliseconds: its draw calls, the submit and the read back.
double offscreen_scene_ms();
// The parts of that time, milliseconds: preparing the frame's meshes, the draw calls, the submit, the read back.
struct OffscreenCost {
    double prepare = 0, draw = 0, submit = 0, readback = 0;
    int cells = 0, objects = 0, meshes = 0;
};
OffscreenCost offscreen_scene_cost();

}  // namespace sh::gpu
