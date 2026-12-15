// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
#include "engine/camera/preview_camera.h"

#include <algorithm>
#include <vector>

#include "engine/camera/camera_config.h"
#include "engine/camera/camera_driver.h"
#include "engine/camera/camera_host.h"
#include "engine/camera/camera_map_rules.h"
#include "engine/camera/game_camera.h"
#include "engine/game_state/session.h"
#include "engine/maps/map_runtime.h"

namespace sh::camera {

namespace {

std::int16_t game_projection() { return static_cast<std::int16_t>(sh::game::session().game.screen_height); }

// A zone the state names from an earlier step is that entry of the list as it is now; one the list no longer has is
// the fallback zone (the list changes under the tools: a zone is added, deleted, switched off).
RoadRef current_ref(RoadRef ref, std::size_t count) {
    return ref < 0 || static_cast<std::size_t>(ref) >= count ? kDefaultRoad : ref;
}

Subject subject_for(const PreviewSubject& who, const CameraConfig& config, bool* inhibit_far_look) {
    SubjectSource src;
    src.position = who.position;
    src.ground_height = camera_host().ground_at(who.position.x, who.position.z).height;
    // No posed head to measure: the head of a standing character over his feet.
    src.head = Vec3{who.position.x, who.position.y + config.subject.connected_head_y, who.position.z};
    src.move_speed = who.move_speed;
    src.heading = who.heading;
    src.turn_speed = who.turn_speed;
    src.yaw = who.yaw;
    const SubjectFrame frame = subject_of(src, config.subject);
    *inhibit_far_look = frame.inhibit_far_look;
    return frame.subject;
}

}  // namespace

void PreviewCamera::start() {
    if (started_) return;
    started_ = true;
    rig_.init_system(camera_api_config().watch_max_y);
    rig_.start_system(game_projection());
}

void PreviewCamera::place(const PreviewSubject& who) {
    start();
    const Vec3 behind = first_camera_position(who.position, who.yaw, camera_api_config());
    rig_.set_first_camera(behind, who.yaw, false);
}

void PreviewCamera::step(const PreviewSubject& who, std::int32_t delta_time) {
    const bool fresh = !started_;
    start();
    if (fresh) place(who);
    const CameraConfig& config = camera_api_config();
    const sh::maps::MapRuntime& map = sh::maps::map_runtime();
    CameraHost& host = camera_host();

    std::vector<CameraRoad> roads;
    map.camera_zones_in_force(roads);
    CameraState& st = rig_.state();
    for (int i = 0; i < st.near_road_count && i < kNearRoadCapacity; ++i)
        st.near_roads[i].road = current_ref(st.near_roads[i].road, roads.size());
    st.current_road.road = current_ref(st.current_road.road, roads.size());

    bool inhibit_far_look = false;
    rig_.set_subject(subject_for(who, config, &inhibit_far_look));
    rig_.set_flags(inhibit_far_look ? camera_flags::inhibit_far_look : 0u,
                   inhibit_far_look ? 0u : camera_flags::inhibit_far_look);

    const sh::game::Session& s = sh::game::session();
    FrameInput in;
    in.delta_time = delta_time;
    in.tuning.follow_watch = game_camera().default_watch;
    in.tuning.follow_camera = game_camera().user_camera;
    in.screen_width = s.game.screen_width;
    in.screen_height = s.game.screen_height;
    in.ground_at = [](std::int32_t x, std::int32_t z) { return camera_host().ground_at(x, z); };
    in.before_walls_everywhere = map.camera_before_walls();
    in.wall_between = [](const Vec3& head, const Vec3& eye) { return camera_host().wall_between(head, eye); };
    // He looks straight ahead: the self view is the view button's, which nobody holds here.
    in.self_view_gaze = [](const GazeQuery&) { return Angles{}; };
    const MapCameraRules& rules = camera_config().map_rules;
    const MapPlace place = host.map_place();
    in.wide_shot = wide_shot(rules, place, host.hor_plus_widths(), st.geom_screen_dist);
    in.self_view_blocked = self_view_blocked(rules, place, st.chara_pos.x, st.chara_pos.z);
    in.tight_doorways = tight_doorways(rules, place);
    in.road_anchor_shifts = road_anchor_shifts(rules, place, roads);

    rig_.set_roads(roads, false);
    const bool placed = (st.flags & camera_flags::warp_camera) != 0;
    const FrameResult result = rig_.update(in);

    // A fixed camera's own lens is reached in steps, as in the game (camera_entry.cpp).
    const std::int16_t wanted = rig_.road(st.current_road.road).fixed.projection;
    if (wanted != 0 || zone_projection_) {
        const std::int16_t goal = wanted != 0 ? wanted : game_projection();
        const std::int32_t pace = std::max<std::int32_t>(1, (delta_time * 180) >> 12);
        std::int32_t now = st.geom_screen_dist;
        now = placed || result.zone.warp ? goal
              : now < goal               ? std::min<std::int32_t>(goal, now + pace)
                                         : std::max<std::int32_t>(goal, now - pace);
        rig_.set_projection(static_cast<std::int16_t>(now));
        zone_projection_ = wanted != 0 || now != game_projection();
    }
}

}  // namespace sh::camera
