// SPDX-License-Identifier: GPL-3.0-or-later
//
// The developer keys of the running game (engine/input/dev_actions.h; the keys move with devkey_* in config.cfg or
// the console's devbind). They work with allow_debug_controls, in game; the main loop's debug camera chain decides
// when to call. The animation inspector's keys act while the inspector is on (the console's `anim`, the debug
// panel); the pose it shows is applied by the player's and the characters' updates.

#include <cstdint>
#include <vector>

#include <SDL3/SDL_timer.h>

#include "engine/debug/dbg_trace.h"
#include "engine/devtools/dev_keys.h"
#include "engine/entities/character_record.h"
#include "engine/entities/clip_record.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/save_record.h"
#include "engine/game_state/session.h"
#include "engine/log/sh_log.h"
#include "input/camera_style.h"
#include "input/dev_bindings.h"
#include "engine/app/game_view.h"
#include "engine/devtools/free_camera_api.h"

namespace {

using sh::entities::ClipRecord;
using sh::entities::Vec3;

}  // namespace

extern "C" {
extern int g_freeCameraOn;
extern int g_animInspectOn;
extern int g_animInspectKeyframe;
extern int g_animInspectLooping;
extern int g_animInspectLoopStart;
extern int g_animInspectLoopEnd;
extern std::int32_t g_animInspectLoopRate;
extern int g_animInspectSlot;
extern int g_animInspectLoopGeneration;
extern Vec3 g_firstPersonEyeOffset;
extern Vec3 g_cameraAppliedPosition;
// Harry's base clips (the equipped weapon's clips overwrite entries 56..75).
extern ClipRecord HARRY_BASE_ANIM_INFOS[];
}

namespace {

namespace dt = ::sh::devtools;
namespace gs = ::sh::game_state;
using sh::game::save_record;
using sh::game::session;

constexpr int kWeaponAnimFirst = 56;
constexpr int kWeaponAnimEnd = 76;
constexpr int kHarryAnimCount = 76;
constexpr int kNpcAnimCountMax = 64;  // NPC tables carry no length: capped and validated
constexpr int kHarryViewKeyframe = 588;
constexpr int kLoopKeyframeMax = 2048;
constexpr std::int32_t kDefaultLoopRate = 15 * 4096;
constexpr int kCharaNone = 0;
constexpr int kCharaPadlock = 44;
constexpr std::int32_t kRescuePush = static_cast<std::int32_t>(2.5f * 4096.0f);
constexpr std::int32_t kVoidCellHeight = 8 * 4096;  // the ground height of a cell with no floor

sh::entities::CharacterSlots& characters() { return session().system.characters; }

bool inspector() { return g_animInspectOn != 0; }

bool echo_keyframe = false;

void scrub(const dt::KeyEvent& ev, int step) {
    if (ev.fire) {
        if (step < 0) {
            if (g_animInspectKeyframe > 0) g_animInspectKeyframe--;
        } else {
            g_animInspectKeyframe++;
        }
        g_animInspectLooping = 0;
    }
    // The amber panel is the live readout; the journal gets the tap and the landed frame only.
    echo_keyframe = echo_keyframe || ev.pressed() || ev.released();
}

// The next animation start above the current keyframe: among the weapon animations when a weapon is equipped (they
// replace entries 56..75), else among all of Harry's; wraps to the lowest.
void next_anim_start() {
    bool weapon = false;
    for (int i = kWeaponAnimFirst; i < kWeaponAnimEnd; i++) {
        if (HARRY_BASE_ANIM_INFOS[i].start_keyframe >= 0) {
            weapon = true;
            break;
        }
    }
    const int lo = weapon ? kWeaponAnimFirst : 0;
    const int hi = weapon ? kWeaponAnimEnd : 256;
    int best = -1;
    int lowest = -1;
    for (int i = lo; i < hi; i++) {
        const int start = HARRY_BASE_ANIM_INFOS[i].start_keyframe;
        if (start < 0) {
            continue;
        }
        if (lowest < 0 || start < lowest) lowest = start;
        if (start > g_animInspectKeyframe && (best < 0 || start < best)) best = start;
    }
    if (best < 0) best = lowest;
    if (best >= 0) {
        g_animInspectKeyframe = best;
        g_animInspectLooping = 0;
        SH_ECHO("Inspector: start of the next %s clip, keyframe %d", weapon ? "weapon" : "body", g_animInspectKeyframe);
    }
}

void next_viewed_character() {
    int next = -1;
    for (int i = g_animInspectSlot + 1; i < sh::entities::kNpcSlotCount; i++) {
        const int id = characters().npcs[i].model.chara_id;
        if (id != kCharaNone && id != kCharaPadlock) {
            next = i;
            break;
        }
    }
    g_animInspectSlot = next;
    g_animInspectLooping = 0;
    if (next < 0) {
        g_animInspectKeyframe = kHarryViewKeyframe;
        SH_ECHO("Inspector: back on Harry at keyframe %d", g_animInspectKeyframe);
    } else {
        g_animInspectKeyframe = 0;
        SH_ECHO("Inspector: character slot %d (%s)", next,
                DbgTrace_CharaName(static_cast<int>(characters().npcs[next].model.chara_id)));
    }
}

void toggle_loop() {
    if (g_animInspectLooping) {
        g_animInspectLooping = 0;
        SH_ECHO("Inspector: loop stopped at keyframe %d", g_animInspectKeyframe);
        return;
    }
    const ClipRecord* table = HARRY_BASE_ANIM_INFOS;
    int count = kHarryAnimCount;
    if (g_animInspectSlot >= 0 && g_animInspectSlot < sh::entities::kNpcSlotCount) {
        const sh::entities::CharacterRecord& npc = characters().npcs[g_animInspectSlot];
        table = npc.model.chara_id != kCharaNone ? static_cast<const ClipRecord*>(npc.model.anim.clip_table) : nullptr;
        count = kNpcAnimCountMax;
    }
    int lo = -1, hi = -1;
    std::int32_t rate = kDefaultLoopRate;
    for (int i = 0; table != nullptr && i < count; i++) {
        const std::int32_t start = table[i].start_keyframe;
        const std::int32_t end = table[i].end_keyframe;
        if (table[i].playback == nullptr || start < 0 || end <= start || end >= kLoopKeyframeMax) {
            continue;
        }
        if (g_animInspectKeyframe >= start && g_animInspectKeyframe <= end) {
            lo = start;
            hi = end;
            rate = table[i].variable_duration ? kDefaultLoopRate : table[i].duration.constant;
            break;
        }
    }
    if (lo < 0) {
        SH_ECHO("Inspector: keyframe %d is in no clip that can loop", g_animInspectKeyframe);
        return;
    }
    g_animInspectLoopStart = lo;
    g_animInspectLoopEnd = hi;
    g_animInspectLoopRate = rate;
    g_animInspectLoopGeneration++;
    g_animInspectLooping = 1;
    SH_ECHO("Inspector: looping keyframes %d..%d at %.1f a second", lo, hi, rate / 4096.0);
}

// In first person the eye's resting offset (the head sway comes on top), which fps_head_x/y/z of config.cfg hold;
// with any other camera the camera's place in Harry's own frame (x to his right, z ahead), to set a view from.
void log_eye_offset() {
    if (sh::input::camera_styles().first_person() && !g_freeCameraOn) {
        SH_ECHO("First-person eye rests at %d %d %d (fps_head_x/y/z)", (int)g_firstPersonEyeOffset.x,
                (int)g_firstPersonEyeOffset.y, (int)g_firstPersonEyeOffset.z);
        return;
    }
    const sh::entities::CharacterRecord& harry = characters().player;
    Vec3 cam = g_cameraAppliedPosition;
    if (g_freeCameraOn) {
        std::int32_t free_cam[3];
        sh::devtools::free_camera_position(free_cam);
        cam = {free_cam[0], free_cam[1], free_cam[2]};
    }
    const std::int32_t dx = cam.x - harry.position.x;
    const std::int32_t dy = cam.y - harry.position.y;
    const std::int32_t dz = cam.z - harry.position.z;
    const std::int32_t s = gs::sin_q12(harry.rotation.y);
    const std::int32_t c = gs::cos_q12(harry.rotation.y);
    const auto local_x = static_cast<std::int32_t>(((std::int64_t)dx * c - (std::int64_t)dz * s) >> 12);
    const auto local_z = static_cast<std::int32_t>(((std::int64_t)dx * s + (std::int64_t)dz * c) >> 12);
    SH_ECHO("Camera seen from Harry: %d %d %d (right, down, ahead; Harry at %d %d %d facing %d)", local_x, dy, local_z,
            harry.position.x, harry.position.y, harry.position.z, (int)harry.rotation.y);
}

// The height Harry had when he entered the room is the last known good floor: a mid-fall frame can also show a zero
// fall speed, so the snapshot is taken on room and map changes only.
struct FallRescue {
    std::int32_t safe_y = 0;
    bool have_safe_y = false;
    std::int32_t room = -1;
    std::int32_t map = -1;
} s_rescue;

void track_room() {
    const std::int32_t room = save_record().room;
    const std::int32_t map = save_record().map;
    if (map != s_rescue.map || room != s_rescue.room) {
        s_rescue.safe_y = characters().player.position.y;
        s_rescue.have_safe_y = true;
        s_rescue.map = map;
        s_rescue.room = room;
    }
}

// Back to the safe height and 2.5 units against the facing, or he lands on the same broken spot.
void rescue_fall() {
    sh::entities::CharacterRecord& harry = characters().player;
    sh::entities::Vec3& p = harry.position;
    const std::int32_t facing = harry.rotation.y;
    const std::int32_t s = gs::sin_q12(facing);
    const std::int32_t c = gs::cos_q12(facing);
    // Where he landed, with the ground under it.
    const gs::GroundSample ground = gs::ground_sample(p.x, p.z);
    SH_LOG_INFO(GAME,
                "fall rescue: Harry lay at map %d room %d, %ld %ld %ld facing %d; ground %ld slope %d %d, "
                "ground type %d, no ground %d",
                (int)save_record().map, (int)save_record().room, (long)p.x, (long)p.y, (long)p.z, (int)facing,
                (long)ground.height, ground.tilt_x, ground.tilt_z, ground.type,
                (int)(ground.height == kVoidCellHeight));
    p.y = s_rescue.safe_y;
    harry.fall_speed = 0;
    p.x -= static_cast<std::int32_t>((std::int64_t)s * kRescuePush >> 12);
    p.z -= static_cast<std::int32_t>((std::int64_t)c * kRescuePush >> 12);
}

bool game_running() { return session().game.game_state == static_cast<std::int32_t>(gs::GameState::InGame); }

using sh::input::DevAction;

dt::DevKeys& keys() {
    static dt::DevKeys k = [] {
        dt::DevKeys d;
        const auto action = [](DevAction a) { return std::vector<int>{static_cast<int>(a)}; };
        d.bind(action(DevAction::FreeCameraToggle), false, {}, [](const dt::KeyEvent& ev) {
            if (ev.fire) sh::devtools::set_free_camera(!sh::devtools::free_camera_on());
        });
        d.bind(action(DevAction::AnimStepBack), true, inspector, [](const dt::KeyEvent& ev) { scrub(ev, -1); });
        d.bind(action(DevAction::AnimStepForward), true, inspector, [](const dt::KeyEvent& ev) {
            scrub(ev, 1);
            if (echo_keyframe) {
                SH_ECHO("Inspector: keyframe %d", g_animInspectKeyframe);
                echo_keyframe = false;
            }
        });
        d.bind(action(DevAction::AnimNextClip), false, inspector, [](const dt::KeyEvent& ev) {
            if (ev.fire) next_anim_start();
        });
        d.bind(action(DevAction::AnimNextFigure), false, inspector, [](const dt::KeyEvent& ev) {
            if (ev.fire) next_viewed_character();
        });
        d.bind(action(DevAction::AnimLoop), false, inspector, [](const dt::KeyEvent& ev) {
            if (ev.fire) toggle_loop();
        });
        d.bind(action(DevAction::LogCameraOffset), false, {}, [](const dt::KeyEvent& ev) {
            if (ev.fire) log_eye_offset();
        });
        d.bind(action(DevAction::LogPosition), false, game_running, [](const dt::KeyEvent& ev) {
            if (ev.fire) sh::app::view::log_player_position(sh::devtools::free_camera_on());
        });
        // The room is followed every frame in game, so the rescue knows the floor Harry entered on.
        d.bind(action(DevAction::FallRescue), false, game_running, [](const dt::KeyEvent& ev) {
            track_room();
            if (ev.fire && s_rescue.have_safe_y && !sh::input::camera_styles().first_person()) rescue_fall();
        });
        return d;
    }();
    return k;
}

}  // namespace

extern "C" void Pc_DevKeys_Update(void) {
    keys().update([](int action) { return sh::input::dev_bindings().held(static_cast<DevAction>(action)); },
                  SDL_GetTicks());
}
