// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/coop/monster_sync.h"

#include <algorithm>
#include <cmath>

namespace sh::coop {

namespace {

constexpr double kTickMs = 1000.0 / 30.0;
constexpr double kTurn = 4096.0;  // Q12 turn
constexpr double kPi = 3.14159265358979323846;
// A copy facing further than this from the report turns towards it (Q12 turn, about 11 degrees): nearer, its own AI
// faces it.
constexpr int kYawDeadZone = 128;

std::uint32_t fnv(std::uint32_t h, std::string_view bytes) {
    for (const char c : bytes) {
        h ^= static_cast<std::uint8_t>(c);
        h *= 16777619u;
    }
    return h;
}

std::uint32_t fnv_word(std::uint32_t h, std::uint32_t w) {
    for (int b = 0; b < 4; ++b) {
        h ^= (w >> (8 * b)) & 0xFFu;
        h *= 16777619u;
    }
    return h;
}

int wrap_turn(int d) {
    d &= 0xFFF;
    return d >= 2048 ? d - 4096 : d;
}

}  // namespace

std::uint32_t monster_seed(std::uint32_t session_seed, std::string_view map, int group, std::string_view chara) {
    std::uint32_t h = 2166136261u;
    h = fnv_word(h, session_seed);
    h = fnv(h, map);
    h = fnv_word(h, static_cast<std::uint32_t>(group));
    h = fnv(h, chara);
    // A final mix: neighbouring groups get generators far apart.
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h != 0 ? h : 1u;
}

int engine_spawn_key(std::string_view chara, std::int32_t x, std::int32_t z, int state_step) {
    constexpr std::uint32_t kGroups = 32;
    std::uint32_t h = 2166136261u;
    h = fnv(h, chara);
    h = fnv_word(h, static_cast<std::uint32_t>(x));
    h = fnv_word(h, static_cast<std::uint32_t>(z));
    h = fnv_word(h, static_cast<std::uint32_t>(state_step));
    return static_cast<int>(kGroups + h % (65536u - kGroups));
}

MonsterSpot predicted_spot(const MonsterReport& report, int age_ms, int lead_ms) {
    MonsterSpot out = report.at;
    const int ms = std::clamp(age_ms, 0, std::max(lead_ms, 0));
    if (ms == 0 || report.speed == 0) return out;
    const double angle = static_cast<double>(report.heading) / kTurn * 2.0 * kPi;
    const double way = static_cast<double>(report.speed) * ms / 1000.0;
    out.x += static_cast<std::int32_t>(std::lround(way * std::sin(angle)));
    out.z += static_cast<std::int32_t>(std::lround(way * std::cos(angle)));
    return out;
}

int report_age_ms(std::uint64_t since_ms, int owner_ping_ms, int own_ping_ms) {
    const auto half = [](int ping) { return ping > 0 ? ping / 2 : 0; };
    const std::uint64_t age = since_ms + static_cast<std::uint64_t>(half(owner_ping_ms) + half(own_ping_ms));
    return static_cast<int>(std::min<std::uint64_t>(age, 60000));
}

CopyStep copy_step(const MonsterSpot& copy, const MonsterSpot& target, int elapsed_ms, const Rules& rules) {
    CopyStep out;
    out.at = copy;
    const double dx = static_cast<double>(target.x) - copy.x;
    const double dz = static_cast<double>(target.z) - copy.z;
    const double gap = std::sqrt(dx * dx + dz * dz);
    if (gap > rules.enemy_snap_distance) {
        out.at = target;
        out.snapped = true;
        out.moved = true;
        return out;
    }
    const double share = std::clamp(rules.enemy_blend / 4096.0, 0.0, 1.0);
    const double ticks = std::max(elapsed_ms, 0) / kTickMs;
    const double k = 1.0 - std::pow(1.0 - share, ticks);
    if (gap > rules.enemy_dead_zone) {
        // Only the part beyond the dead zone is closed: a copy that keeps up stays where its own AI put it. The share
        // grows with the gap up to the whole at enemy_snap: a copy whose AI keeps walking where the owner's monster
        // stopped (it reached its player there, a body blocks it here) would otherwise settle where its own step and
        // a fixed share of the gap cancel, metres off. The share changes as the gap closes, so a long frame is
        // taken in short steps (the same correction at any frame rate).
        const double reach = std::max(1.0, static_cast<double>(rules.enemy_snap_distance - rules.enemy_dead_zone));
        double x = copy.x, z = copy.z;
        for (double left = ticks; left > 1e-9;) {
            const double dt = std::min(left, 0.25);
            left -= dt;
            const double gx = target.x - x, gz = target.z - z;
            const double g = std::sqrt(gx * gx + gz * gz);
            if (g <= rules.enemy_dead_zone) break;
            const double far = std::clamp((g - rules.enemy_dead_zone) / reach, 0.0, 1.0);
            const double near_share = share + (1.0 - share) * far;
            const double part = (g - rules.enemy_dead_zone) / g * (1.0 - std::pow(1.0 - near_share, dt));
            x += gx * part;
            z += gz * part;
        }
        out.at.x = static_cast<std::int32_t>(std::lround(x));
        out.at.z = static_cast<std::int32_t>(std::lround(z));
        out.at.y = copy.y + static_cast<std::int32_t>(std::lround((static_cast<double>(target.y) - copy.y) * k));
        out.moved = out.at.x != copy.x || out.at.z != copy.z || out.at.y != copy.y;
    }
    const int turn = wrap_turn(target.yaw - copy.yaw);
    if (std::abs(turn) > kYawDeadZone) {
        const int by = static_cast<int>(std::lround(turn * k));
        out.at.yaw = static_cast<std::int16_t>(copy.yaw + by);
        out.moved = out.moved || by != 0;
    }
    return out;
}

Handover handover(int copy_control, int copy_clip, int report_control, int report_clip, const MonsterSpot& copy,
                  const MonsterSpot& predicted, const Rules& rules) {
    Handover h;
    h.behaviour = copy_control != report_control || copy_clip != report_clip;
    h.random = h.behaviour;
    const double dx = static_cast<double>(predicted.x) - copy.x;
    const double dz = static_cast<double>(predicted.z) - copy.z;
    h.place = std::sqrt(dx * dx + dz * dz) > rules.enemy_snap_distance;
    return h;
}

std::int32_t clip_time_after(const ClipSpan& clip, std::int32_t time, int ms) {
    constexpr std::int64_t kOne = 4096;
    if (clip.kind == ClipSpan::Kind::Other || ms <= 0 || clip.speed == 0) return time;
    const std::int64_t moved = static_cast<std::int64_t>(clip.speed) * ms / 1000;
    if (clip.kind == ClipSpan::Kind::Once) {
        const std::int64_t lo = std::min(clip.start_keyframe, clip.end_keyframe) * kOne;
        const std::int64_t hi = std::max(clip.start_keyframe, clip.end_keyframe) * kOne;
        return static_cast<std::int32_t>(std::clamp(static_cast<std::int64_t>(time) + moved, lo, hi));
    }
    // A loop without a start of its own continues from wherever the model is: nothing to set.
    if (clip.start_keyframe < 0 || clip.end_keyframe < clip.start_keyframe) return time;
    const std::int64_t start = clip.start_keyframe * kOne;
    const std::int64_t length = (static_cast<std::int64_t>(clip.end_keyframe) + 1 - clip.start_keyframe) * kOne;
    std::int64_t t = static_cast<std::int64_t>(time) + moved - start;
    t %= length;
    if (t < 0) t += length;
    return static_cast<std::int32_t>(start + t);
}

MonsterSpot short_of_wall(const MonsterSpot& from, const MonsterSpot& to, std::int32_t wall, std::int32_t margin) {
    if (wall < 0) return to;
    const double dx = static_cast<double>(to.x) - from.x;
    const double dz = static_cast<double>(to.z) - from.z;
    const double way = std::sqrt(dx * dx + dz * dz);
    const double reach = static_cast<double>(wall) - std::max(margin, 0);
    if (way < 1.0 || reach >= way) return to;
    const double share = std::max(reach, 0.0) / way;
    MonsterSpot out = to;
    out.x = from.x + static_cast<std::int32_t>(std::lround(dx * share));
    out.z = from.z + static_cast<std::int32_t>(std::lround(dz * share));
    out.y = from.y + static_cast<std::int32_t>(std::lround((static_cast<double>(to.y) - from.y) * share));
    return out;
}

std::uint32_t roster_sum(std::vector<RosterLine> lines) {
    std::sort(lines.begin(), lines.end(), [](const RosterLine& a, const RosterLine& b) {
        return a.key != b.key ? a.key < b.key : a.chara < b.chara;
    });
    std::uint32_t h = 2166136261u;
    for (const RosterLine& l : lines) {
        h = fnv_word(h, static_cast<std::uint32_t>(l.key));
        h = fnv(h, l.chara);
        h = fnv_word(h, static_cast<std::uint32_t>(l.owner));
        h = fnv_word(h, l.dead ? 1u : 0u);
    }
    return h;
}

}  // namespace sh::coop
