// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The drawn inventory portrait of a multiplayer character (coop_portrait.h). The model is posed with the player's
// standing keyframe (his base animation file, the import's copy), lit from the upper left as the game's portrait is,
// framed on the head bone and drawn four times the size of the game's picture, then halved: the edges come out
// smooth and the background, a colour no model has, becomes transparent.

#include "features/coop/coop_portrait.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include "engine/app/loader/generated_pictures.h"
#include "engine/assets/glb_anims.h"
#include "engine/assets/skin_model.h"
#include "engine/chara/chara_library.h"
#include "engine/chara/runtime/chara_data.h"
#include "engine/chara/runtime/chara_models.h"
#include "engine/console/registry.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/debug/commands/frame_image.h"
#include "engine/log/sh_log.h"
#include "features/coop/coop_data.h"
#include "engine/vfs/vfs_c.h"
#include "formats/texture/picture.h"
#include "formats/convert/anim/anim_json.h"
#include "formats/convert/anim/anm_file.h"
#include "render/gpu/offscreen_scene.h"
#include "render/scene/scene.h"
#include "render/skinning/gltf_chara.h"

namespace sh::features::coop {
namespace {

namespace anim = sh::convert::anim;

// The game's portrait is 104 x 152; the picture is drawn at four times that and halved to twice that.
constexpr int kOutW = 208, kOutH = 304;
constexpr int kDrawW = kOutW * 2, kDrawH = kOutH * 2;
// The player's skeleton: the torso and the head.
constexpr int kTorsoBone = 1, kHeadBone = 2;
// The framing in geometry units (256 a metre, +Y down): the picture is this tall, its centre this far above the
// head bone's joint (which sits at the neck); a long lens, as a photograph of a face is taken.
constexpr double kSpan = 0.42 * 256.0, kCentreAbove = 0.07 * 256.0;
constexpr double kFovDeg = 16.0;
// The view turns the face a little towards the picture's left, as the game's portrait of Harry, and looks at it
// from slightly above.
constexpr double kYawDeg = 200.0, kPitchDeg = -6.0;
// Toward the light, view axes (y down, z away): up, left and in front of the face.
constexpr std::array<double, 3> kToLight{-0.5, -0.45, -0.74};
constexpr std::array<float, 4> kKey{1.0f, 0.0f, 1.0f, 1.0f};  // the background: magenta
constexpr int kRetryFrames = 90;
// The game's portrait is stored half as wide as it is seen: the inventory draws a texel two screen units wide over
// one line of a 480-line screen. A drawn portrait is stored the same way, so the inventory and the menus show it as
// they show Harry's.
constexpr double kStoredSqueeze = 0.5;

// How a picture is framed: the portrait (head and shoulders, squeezed as stored), or coop_profile's pictures.
struct View {
    enum class Kind { Portrait, Head, Body } kind = Kind::Portrait;
    int width = kDrawW, height = kDrawH;
};

struct State {
    std::map<std::string, Portrait> drawn;  // by character type id
    std::map<std::string, bool> failed;     // types that cannot be drawn
    std::string pending;                    // the type whose picture is on its way ("": none)
    int pending_frames = 0;
    std::vector<std::string> queue;  // types asked for while another is drawn
    std::string worn;                // the type the player wears, "" his own
    std::string worn_target;         // the disc picture the portrait stands in for
    const sh::chara::CharacterDef* worn_def = nullptr;  // what wear_portrait was told last
    std::string watched;             // watch_portrait: the character whose portrait shows now ("" the worn one's)
    std::string write_to;            // coop_portrait's file for the pending type
    std::uint64_t textures = 0;      // texture keys handed out
    std::map<std::string, Portrait> pictures;  // menu_portrait_of: a type's own picture, read once (empty: none)
    // coop_profile: pictures to draw into files, one at a time between the portraits.
    struct Profile {
        std::string type;
        View::Kind kind = View::Kind::Body;
        std::string path;
        int width = 0, height = 0;  // the file's size; drawn larger and made smaller, so its edges are smooth
    };
    std::vector<Profile> profiles;
    bool profile_pending = false;
    View profile_view;
};

State& state() {
    static State s;
    return s;
}

std::array<double, 9> orbit(double yaw_deg, double pitch_deg) {
    const double y = yaw_deg * std::numbers::pi / 180.0, p = pitch_deg * std::numbers::pi / 180.0;
    const double cy = std::cos(y), sy = std::sin(y), cp = std::cos(p), sp = std::sin(p);
    return {cy, 0, sy, sp * sy, cp, -sp * cy, -cp * sy, sp, cp * cy};
}

std::array<double, 3> mul(const std::array<double, 9>& m, const std::array<double, 3>& v) {
    return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
            m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
}

// A chara/ type by its name, or by the id config/coop.json gives a playable character ("Doctor": GhostDoctor).
const sh::chara::CharacterDef* type_named(const std::string& type) {
    int id = Pc_CharaIdFind(type.c_str());
    if (id <= 0) {
        for (const sh::coop::Playable& p : rules().characters) {
            if (p.id == type) id = Pc_CharaIdFind(p.chara.c_str());
        }
    }
    return id > 0 ? sh::chara::type_def(id) : nullptr;
}

// The player's base animation file: the import's JSON the player's type names, else the file packed in his glb.
std::optional<anim::AnmFile> player_animation(std::string* why) {
    const sh::chara::CharacterDef* player = sh::chara::type_def(sh::chara::kPlayerChara);
    if (player == nullptr) {
        *why = "no player character";
        return std::nullopt;
    }
    char host[1024];
    if (!player->animations.empty() && ShVfs_FindConverted(player->animations.c_str(), host, sizeof host)) {
        std::ifstream in(host, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (auto file = anim::anm_from_json(text); file && !file.value().extension()) return std::move(file.value());
    }
    std::string path = player->animations;
    constexpr std::string_view kDir = "anim/", kExt = ".anim.json";
    if (path.starts_with(kDir) && path.ends_with(kExt)) {
        path = path.substr(kDir.size(), path.size() - kDir.size() - kExt.size()) + ".ANM";
    }
    if (!player->model.empty() && ShVfs_FindConverted(player->model.c_str(), host, sizeof host)) {
        if (auto packed = sh::assets::packed_anm(host, path); packed && packed.value().base.empty()) {
            return std::move(packed.value().file);
        }
    }
    *why = "the player's animation file " + player->animations + " is not there";
    return std::nullopt;
}

// The model posed and framed into a scene frame; false with `why` when it cannot be.
bool build(const sh::chara::CharacterDef& def, const View& view, scene::Frame& frame, std::string* why) {
    // The player's own type (Harry) has no worn model: his own is that one.
    std::string key = !def.player_model.empty() ? def.player_model : def.model;
    if (key.starts_with("models/")) key.erase(0, 7);
    std::unique_ptr<sh::assets::SkinModel> model = sh::gltf_chara::read_model(key);
    if (model == nullptr) {
        *why = def.player_model + " cannot be read";
        return false;
    }
    std::optional<anim::AnmFile> anm = player_animation(why);
    if (!anm) return false;
    if (anm->keyframes().empty() || anm->bones().size() <= kHeadBone) {
        *why = "the player's animation file has no standing pose";
        return false;
    }
    // Keyframe 0: the player standing still.
    std::vector<anim::Pose> world = anm->world_poses(anm->local_poses(0, 0, 0));
    if (model->own_proportions) {
        // The model's own bone lengths under the pose's rotations, as the game draws it (gltf_chara.h).
        const std::vector<anim::AnmBone>& ab = anm->bones();
        const std::size_t n = std::min(world.size(), ab.size());
        std::vector<sh::assets::BoneRest> rest(n);
        for (std::size_t i = 0; i < n; ++i) {
            const int parent = ab[i].parent;
            rest[i].parent =
                parent >= 0 && static_cast<std::size_t>(parent) < n && static_cast<std::size_t>(parent) != i ? parent
                                                                                                             : -1;
            rest[i].animated = i == 0 || rest[i].parent < 0 || ab[i].translation >= 0;
            for (std::size_t c = 0; c < 3; ++c) {
                rest[i].offset[c] = static_cast<float>(ab[i].bind[c] * (1 << anm->header().scale_log2));
            }
        }
        std::vector<std::array<double, 3>> shift(n);
        model->joint_shifts(
            rest.data(), static_cast<int>(n), 4096.0,
            [&world](int bone, double rot[9]) {
                for (std::size_t k = 0; k < 9; ++k) rot[k] = world[static_cast<std::size_t>(bone)].m[k];
            },
            shift.data());
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t c = 0; c < 3; ++c) world[i].t[c] += static_cast<std::int32_t>(std::lround(shift[i][c]));
        }
    }
    std::vector<sh::assets::BoneTransform> bones(
        std::max<std::size_t>(world.size(), static_cast<std::size_t>(model->bone_count)));
    std::vector<std::uint8_t> have(bones.size(), 0);
    for (std::size_t i = 0; i < world.size(); ++i) {
        for (std::size_t k = 0; k < 9; ++k) bones[i].m[k] = static_cast<float>(world[i].m[k]) / 4096.0f;
        for (std::size_t k = 0; k < 3; ++k) bones[i].t[k] = static_cast<float>(world[i].t[k]);
        have[i] = 1;
    }
    std::vector<float> xyz;
    std::vector<std::uint8_t> ok;
    model->pose(bones, have, xyz, ok);

    // The face: the head bone's joint, raised to the picture's centre; the torso says which way is forward. The
    // whole body: the middle of what is drawn, seen from the front.
    const anim::Pose& head = world[kHeadBone];
    std::array<double, 3> centre{static_cast<double>(head.t[0]), head.t[1] - kCentreAbove,
                                 static_cast<double>(head.t[2])};
    double span = kSpan;
    const bool body = view.kind == View::Kind::Body;
    if (body) {
        double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
        for (std::size_t i = 0; i < ok.size(); ++i) {
            if (!ok[i]) continue;
            for (std::size_t c = 0; c < 3; ++c) {
                lo[c] = std::min(lo[c], static_cast<double>(xyz[i * 3 + c]));
                hi[c] = std::max(hi[c], static_cast<double>(xyz[i * 3 + c]));
            }
        }
        if (lo[1] > hi[1]) {
            *why = def.player_model + " has nothing to draw";
            return false;
        }
        for (std::size_t c = 0; c < 3; ++c) centre[c] = (lo[c] + hi[c]) * 0.5;
        span = (hi[1] - lo[1]) * 1.1;
    }
    const anim::Pose& torso = world[kTorsoBone];
    const double facing =
        std::atan2(static_cast<double>(torso.m[2]), static_cast<double>(torso.m[8])) * 180.0 / std::numbers::pi;
    const std::array<double, 9> rot = body ? orbit(180.0 + facing, 0.0) : orbit(kYawDeg + facing, kPitchDeg);
    const double half = std::tan(kFovDeg * 0.5 * std::numbers::pi / 180.0);
    const double distance = span * 0.5 / half;
    const double focal = view.height * 0.5 / half;
    const double squeeze = view.kind == View::Kind::Portrait ? kStoredSqueeze : 1.0;
    frame.h = static_cast<float>(focal);
    frame.geom_ofs_x = view.width * 0.5f;
    frame.geom_ofs_y = view.height * 0.5f;

    std::vector<std::uint64_t> keys(model->textures.size(), 0);
    for (std::size_t i = 0; i < model->textures.size(); ++i) {
        const sh::assets::SkinTexture& t = model->textures[i];
        if (t.rgba.empty()) continue;
        keys[i] = 0x9E3779B97F4A0000ull | ++state().textures;  // never a key of the game's own textures
        scene::add_prelit_texture(keys[i], t.width, t.height, t.rgba.data());
    }
    std::vector<std::int32_t> remap(model->vertices.size(), -1);
    for (const sh::assets::SkinGroup& g : model->groups) {
        const sh::assets::SkinMaterial* mat =
            g.material >= 0 && static_cast<std::size_t>(g.material) < model->materials.size()
                ? &model->materials[static_cast<std::size_t>(g.material)]
                : nullptr;
        scene::PrelitMesh mesh;
        if (mat != nullptr && mat->texture >= 0 && static_cast<std::size_t>(mat->texture) < keys.size()) {
            mesh.texture_key = keys[static_cast<std::size_t>(mat->texture)];
        }
        // Solid: a semi-transparent part (the doctor's coat as a ghost) is the character's look in the world only.
        mesh.blend = scene::Blend::Opaque;
        mesh.casts_shadow = false;
        std::fill(remap.begin(), remap.end(), -1);
        for (std::size_t t = 0; t + 2 < g.indices.size(); t += 3) {
            const std::uint32_t tri[3] = {g.indices[t], g.indices[t + 1], g.indices[t + 2]};
            bool good = true;
            for (std::uint32_t i : tri) good = good && i < ok.size() && ok[i];
            if (!good) continue;
            for (std::uint32_t i : tri) {
                if (remap[i] < 0) {
                    const sh::assets::SkinVertex& sv = model->vertices[i];
                    const std::array<double, 3> p =
                        mul(rot, {xyz[i * 3] - centre[0], xyz[i * 3 + 1] - centre[1], xyz[i * 3 + 2] - centre[2]});
                    scene::PrelitVertex pv;
                    pv.x = static_cast<float>(p[0] * squeeze);
                    pv.y = static_cast<float>(p[1]);
                    pv.z = static_cast<float>(p[2] + distance);
                    pv.u = sv.uv[0];
                    pv.v = sv.uv[1];
                    const sh::assets::BoneTransform& b =
                        bones[static_cast<std::size_t>(std::clamp(sv.dominant, 0, static_cast<int>(bones.size()) - 1))];
                    const std::array<double, 3> nb{
                        b.m[0] * sv.normal[0] + b.m[1] * sv.normal[1] + b.m[2] * sv.normal[2],
                        b.m[3] * sv.normal[0] + b.m[4] * sv.normal[1] + b.m[5] * sv.normal[2],
                        b.m[6] * sv.normal[0] + b.m[7] * sv.normal[1] + b.m[8] * sv.normal[2]};
                    const std::array<double, 3> nv = mul(rot, nb);
                    const double len = std::sqrt(nv[0] * nv[0] + nv[1] * nv[1] + nv[2] * nv[2]);
                    const double d =
                        len > 0 ? (nv[0] * kToLight[0] + nv[1] * kToLight[1] + nv[2] * kToLight[2]) / len : 0;
                    const double level = 0.38 + 0.78 * std::max(0.0, d);
                    const std::array<float, 4> base =
                        mat != nullptr ? mat->base_color : std::array<float, 4>{1, 1, 1, 1};
                    const auto channel = [level](float c) {
                        return static_cast<std::uint8_t>(std::clamp(128.0 * level * c, 0.0, 255.0));
                    };
                    pv.r = channel(base[0]);
                    pv.g = channel(base[1]);
                    pv.b = channel(base[2]);
                    remap[i] = static_cast<std::int32_t>(mesh.vertices.size());
                    mesh.vertices.push_back(pv);
                }
                mesh.indices.push_back(static_cast<std::uint32_t>(remap[i]));
            }
        }
        if (!mesh.indices.empty()) frame.prelit.push_back(std::move(mesh));
    }
    if (frame.prelit.empty()) {
        *why = def.player_model + " has nothing to draw";
        return false;
    }
    frame.light.fog = false;
    return true;
}

void start(const std::string& type) {
    State& s = state();
    const sh::chara::CharacterDef* def = type_named(type);
    std::string why;
    scene::Frame frame;
    if (def == nullptr || def->player_model.empty()) {
        why = "not a character a player can wear";
    } else if (build(*def, View{}, frame, &why)) {
        sh::gpu::OffscreenScene job;
        job.frame = std::move(frame);
        job.width = kDrawW;
        job.height = kDrawH;
        job.clear = kKey;
        sh::gpu::request_offscreen_scene(std::move(job));
        s.pending = type;
        s.pending_frames = 0;
        return;
    }
    s.failed[type] = true;
    SH_LOG_WARN(GAME, "[COOP] no portrait of %s: %s", type.c_str(), why.c_str());
}

// Halves the picture; a pixel is solid where most of its four were the model, coloured by those.
Portrait halve(const std::vector<std::uint8_t>& rgba) {
    Portrait p;
    p.width = kOutW;
    p.height = kOutH;
    p.rgba.assign(static_cast<std::size_t>(kOutW) * kOutH * 4, 0);
    for (int y = 0; y < kOutH; ++y) {
        for (int x = 0; x < kOutW; ++x) {
            int sum[3] = {0, 0, 0};
            int solid = 0;
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    const std::size_t at = (static_cast<std::size_t>(y * 2 + dy) * kDrawW + (x * 2 + dx)) * 4;
                    if (rgba[at] == 255 && rgba[at + 1] == 0 && rgba[at + 2] == 255) continue;
                    for (int c = 0; c < 3; ++c) sum[c] += rgba[at + static_cast<std::size_t>(c)];
                    ++solid;
                }
            }
            if (solid < 2) continue;
            std::uint8_t* out = &p.rgba[(static_cast<std::size_t>(y) * kOutW + x) * 4];
            for (int c = 0; c < 3; ++c) out[c] = static_cast<std::uint8_t>(sum[c] / solid);
            out[3] = 255;
        }
    }
    return p;
}

void show_worn() {
    State& s = state();
    if (s.worn.empty() || s.worn_target.empty()) return;
    const auto it = s.drawn.find(s.worn);
    if (it == s.drawn.end()) return;
    sh::app::set_generated_picture(s.worn_target, {it->second.rgba, it->second.width, it->second.height});
    SH_LOG_INFO(GAME, "[COOP] %s's drawn portrait stands in for %s", s.worn.c_str(), s.worn_target.c_str());
}

void ask(const std::string& type) {
    State& s = state();
    if (s.drawn.count(type) || s.failed.count(type) || s.pending == type) return;
    if (std::find(s.queue.begin(), s.queue.end(), type) != s.queue.end()) return;
    if (s.pending.empty() && !s.profile_pending) {
        start(type);
    } else {
        s.queue.push_back(type);
    }
}

const Portrait* own_picture(const sh::chara::CharacterDef& def, const std::string& type);

}  // namespace

void wear_portrait(const sh::chara::CharacterDef* worn) {
    State& s = state();
    s.worn_def = worn;
    s.watched.clear();
    if (!s.worn_target.empty()) sh::app::clear_generated_picture(s.worn_target);
    s.worn.clear();
    s.worn_target.clear();
    const sh::chara::CharacterDef* player = sh::chara::type_def(sh::chara::kPlayerChara);
    if (worn == nullptr || player == nullptr || worn == player || player->portrait.empty()) return;
    // "convert/textures/ITEM/HEROPIC2.png" -> "ITEM/HEROPIC2.TIM", the picture the inventory reads.
    std::string target = player->portrait;
    constexpr std::string_view kDir = "convert/textures/";
    if (!target.starts_with(kDir) || target.size() < kDir.size() + 5) return;
    target = target.substr(kDir.size(), target.size() - kDir.size() - 4) + ".TIM";
    if (!worn->player_portrait.empty()) {
        // His own picture: a mod's file stands in by the mods' override (coop_session), one of the game's data here.
        if (const Portrait* own = own_picture(*worn, worn->id)) {
            sh::app::set_generated_picture(target, {own->rgba, own->width, own->height});
            s.worn_target = target;
        }
        return;
    }
    s.worn = worn->id;
    s.worn_target = target;
    ask(worn->id);
    show_worn();
}

namespace {

// `rgba` (w x h) made `ow` x `oh`, each pixel the mean of the area it covers.
std::vector<std::uint8_t> shrink(const std::vector<std::uint8_t>& rgba, int w, int h, int ow, int oh) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(ow) * oh * 4);
    for (int y = 0; y < oh; ++y) {
        const int y0 = y * h / oh, y1 = std::max(y0 + 1, (y + 1) * h / oh);
        for (int x = 0; x < ow; ++x) {
            const int x0 = x * w / ow, x1 = std::max(x0 + 1, (x + 1) * w / ow);
            unsigned sum[4] = {0, 0, 0, 0};
            for (int sy = y0; sy < y1; ++sy) {
                for (int sx = x0; sx < x1; ++sx) {
                    for (int c = 0; c < 4; ++c) sum[c] += rgba[(static_cast<std::size_t>(sy) * w + sx) * 4 + c];
                }
            }
            const unsigned n = static_cast<unsigned>((y1 - y0) * (x1 - x0));
            for (int c = 0; c < 4; ++c) out[(static_cast<std::size_t>(y) * ow + x) * 4 + c] = sum[c] / n;
        }
    }
    return out;
}

void next_profile() {
    State& s = state();
    while (!s.profiles.empty() && !s.profile_pending && s.pending.empty()) {
        const State::Profile& p = s.profiles.front();
        const sh::chara::CharacterDef* def = type_named(p.type);
        const double up = std::min(2.0, 2048.0 / std::max(p.width, p.height));
        View view{p.kind, static_cast<int>(p.width * up), static_cast<int>(p.height * up)};
        scene::Frame frame;
        std::string why = "no such character";
        if (def != nullptr && build(*def, view, frame, &why)) {
            sh::gpu::OffscreenScene job;
            job.frame = std::move(frame);
            job.width = view.width;
            job.height = view.height;
            job.clear = {0.06f, 0.06f, 0.07f, 1.0f};
            sh::gpu::request_offscreen_scene(std::move(job));
            s.profile_pending = true;
            s.profile_view = view;
            s.pending_frames = 0;
            return;
        }
        SH_LOG_WARN(GAME, "[COOP] coop_profile: no picture of %s: %s", p.type.c_str(), why.c_str());
        s.profiles.erase(s.profiles.begin());
    }
}

void profile_frame() {
    State& s = state();
    if (!s.profile_pending) return;
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
    if (!sh::gpu::take_offscreen_picture(&rgba, &w, &h)) return;
    s.profile_pending = false;
    const State::Profile p = s.profiles.front();
    s.profiles.erase(s.profiles.begin());
    if (w == s.profile_view.width && h == s.profile_view.height) {
        for (std::size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
        sh::debug::FrameImage image{p.width, p.height, shrink(rgba, w, h, p.width, p.height)};
        const Result<std::size_t> written = sh::debug::write_png(image, p.path);
        if (written) {
            SH_LOG_INFO(GAME, "[COOP] coop_profile: %s (%dx%d)", p.path.c_str(), p.width, p.height);
        } else {
            SH_LOG_WARN(GAME, "[COOP] coop_profile: %s", written.error().c_str());
        }
    }
    next_profile();
}

}  // namespace

void watch_portrait(const std::string& character) {
    State& s = state();
    if (character == s.watched) return;
    const sh::chara::CharacterDef* player = sh::chara::type_def(sh::chara::kPlayerChara);
    if (character.empty() || player == nullptr || player->portrait.empty()) {
        s.watched.clear();
        wear_portrait(s.worn_def);
        return;
    }
    const sh::chara::CharacterDef* def = type_named(character);
    if (def == nullptr) return;
    constexpr std::string_view kDir = "convert/textures/";
    const std::string& path = player->portrait;
    if (!path.starts_with(kDir) || path.size() < kDir.size() + 5) return;
    const std::string target = path.substr(kDir.size(), path.size() - kDir.size() - 4) + ".TIM";
    if (def == player) {
        sh::app::clear_generated_picture(target);
    } else {
        // His own picture, else the one drawn from his model (asked for here, shown once it is drawn).
        const Portrait* p = own_picture(*def, character);
        if (p == nullptr) p = portrait_of(character);
        if (p == nullptr) return;
        sh::app::set_generated_picture(target, {p->rgba, p->width, p->height});
    }
    s.watched = character;
    s.worn_target = target;
    SH_LOG_INFO(GAME, "[COOP] the inventory shows %s's portrait", def->id.c_str());
}

void portrait_frame() {
    State& s = state();
    profile_frame();
    if (s.pending.empty()) {
        next_profile();
        if (!s.profile_pending && !s.queue.empty()) {
            const std::string next = s.queue.front();
            s.queue.erase(s.queue.begin());
            start(next);
        }
        return;
    }
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
    if (!sh::gpu::take_offscreen_picture(&rgba, &w, &h) || w != kDrawW || h != kDrawH ||
        rgba.size() < static_cast<std::size_t>(w) * h * 4) {
        // Another picture (the editor's model viewer) took the one job there is: draw again after a while.
        if (++s.pending_frames > kRetryFrames) {
            const std::string again = s.pending;
            s.pending.clear();
            start(again);
        }
        return;
    }
    const std::string type = s.pending;
    s.pending.clear();
    Portrait p = halve(rgba);
    SH_LOG_INFO(GAME, "[COOP] drew the portrait of %s (%dx%d)", type.c_str(), p.width, p.height);
    if (!s.write_to.empty()) {
        sh::debug::FrameImage image{p.width, p.height, p.rgba};
        const Result<std::size_t> written = sh::debug::write_png(image, s.write_to);
        if (!written) SH_LOG_WARN(GAME, "[COOP] coop_portrait: %s", written.error().c_str());
        s.write_to.clear();
    }
    s.drawn[type] = std::move(p);
    if (type == s.worn) show_worn();
    if (!s.queue.empty()) {
        const std::string next = s.queue.front();
        s.queue.erase(s.queue.begin());
        start(next);
    }
}

const Portrait* portrait_of(const std::string& type) {
    const sh::chara::CharacterDef* def = type_named(type);
    if (def == nullptr) return nullptr;
    const auto it = state().drawn.find(def->id);
    if (it != state().drawn.end()) return &it->second;
    ask(def->id);
    return nullptr;
}

namespace {

// The character's own portrait picture (character.json "portrait", or "as_player" "portrait"), read once; nullptr when
// he has none or it cannot be read.
const Portrait* own_picture(const sh::chara::CharacterDef& def, const std::string& type) {
    const std::string& own = !def.player_portrait.empty() ? def.player_portrait : def.portrait;
    if (own.empty()) return nullptr;
    auto [it, fresh] = state().pictures.try_emplace(def.id);
    if (fresh) {
        // An imported picture lies below convert/, which the import may keep apart from gamedata/.
        constexpr std::string_view kConvert = "convert/";
        char host[1024];
        std::string why = "no such file";
        const bool found = own.starts_with(kConvert)
                               ? ShVfs_FindConverted(own.c_str() + kConvert.size(), host, sizeof(host)) != 0
                               : ShVfs_FindDataFile(own.c_str(), host, sizeof(host)) != 0;
        std::vector<std::uint8_t> bytes;
        if (found) {
            std::ifstream in(host, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (bytes.empty()) why = std::string("cannot read ") + host;
        }
        if (!bytes.empty()) {
            Result<sh::formats::texture::RgbaImage> image = sh::formats::texture::decode_picture(bytes);
            if (image) {
                it->second.width = image.value().width;
                it->second.height = image.value().height;
                it->second.rgba = std::move(image.value().pixels);
            } else {
                why = image.error();
            }
        }
        if (it->second.rgba.empty()) {
            SH_LOG_WARN(GAME, "[COOP] cannot read %s's portrait %s: %s", type.c_str(), own.c_str(), why.c_str());
        }
    }
    return it->second.rgba.empty() ? nullptr : &it->second;
}

}  // namespace

const Portrait* menu_portrait_of(const std::string& type) {
    const sh::chara::CharacterDef* def = type_named(type);
    if (def == nullptr) return nullptr;
    const Portrait* own = own_picture(*def, type);
    return own != nullptr ? own : portrait_of(type);
}

void register_portrait_commands(sh::console::Registry& registry) {
    using sh::console::Args;
    using sh::console::ArgType;
    using sh::console::Context;
    using sh::debug::commands::arg;
    sh::debug::commands::add(
        registry, "coop_portrait", "coop", "draw a character's inventory portrait into a PNG file",
        {arg("type", ArgType::String, false, "a chara/ folder with an as_player model (Lisa)"),
         arg("png", ArgType::Rest, false, "the file to write")},
        [](Context& ctx, const Args& args) -> Result<void> {
            State& s = state();
            const sh::chara::CharacterDef* def = type_named(args.str(0));
            if (def == nullptr || def->player_model.empty()) {
                sh::debug::commands::say(ctx, "coop_portrait: %s is not a character a player can wear",
                                         args.str(0).c_str());
                return sh::debug::commands::done();
            }
            if (!s.pending.empty()) {
                sh::debug::commands::say(ctx, "coop_portrait: %s is being drawn; try again", s.pending.c_str());
                return sh::debug::commands::done();
            }
            s.drawn.erase(def->id);
            s.failed.erase(def->id);
            s.write_to = args.joined(1);
            start(def->id);
            sh::debug::commands::say(ctx, "coop_portrait: drawing %s into %s", def->id.c_str(), s.write_to.c_str());
            return sh::debug::commands::done();
        });
    sh::debug::commands::add(
        registry, "coop_profile", "coop",
        "draw every character of config/coop.json standing (<Name>_body.png, 768x1024) and his head and shoulders as "
        "the inventory's portrait sees them (<Name>_head.png, 1400x1024) into a folder",
        {arg("dir", ArgType::Rest, false, "the folder to write into")},
        [](Context& ctx, const Args& args) -> Result<void> {
            State& s = state();
            const std::string dir = args.joined(0);
            for (const sh::coop::Playable& p : rules().characters) {
                // The head as seen: the stored portrait's 104 x 152 shown twice as wide, 1.37 to 1.
                s.profiles.push_back({p.chara, View::Kind::Body, dir + "/" + p.id + "_body.png", 768, 1024});
                s.profiles.push_back({p.chara, View::Kind::Head, dir + "/" + p.id + "_head.png", 1400, 1024});
            }
            next_profile();
            sh::debug::commands::say(ctx, "coop_profile: %zu pictures into %s", s.profiles.size(), dir.c_str());
            return sh::debug::commands::done();
        });
}

}  // namespace sh::features::coop
