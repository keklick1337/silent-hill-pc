// SPDX-License-Identifier: GPL-3.0-or-later
//
// A simulated bad network for tests of the multiplayer mode: what arrives is held back by a delay and a random
// jitter, and messages of the unreliable channel are dropped at a rate (config coop_debug_delay_ms,
// coop_debug_jitter_ms, coop_debug_loss_percent; all 0 by default, and then nothing is held). The reliable channel
// keeps its order: its messages never overtake each other, as the real channel guarantees.
#pragma once

#include <cstdint>
#include <deque>
#include <random>
#include <vector>

namespace sh::net {

struct NetemSettings {
    int delay_ms = 0;
    int jitter_ms = 0;
    int loss_percent = 0;
    bool active() const { return delay_ms > 0 || jitter_ms > 0 || loss_percent > 0; }
};

template <typename Item>
class Netem {
public:
    explicit Netem(NetemSettings settings = {}, std::uint32_t seed = 1) : settings_(settings), rng_(seed) {}
    void set(NetemSettings settings) { settings_ = settings; }
    const NetemSettings& settings() const { return settings_; }

    // An item arrived at `now_ms`; false when it is dropped.
    bool push(Item item, bool reliable, std::uint64_t now_ms) {
        if (!reliable && settings_.loss_percent > 0 &&
            static_cast<int>(rng_() % 100u) < settings_.loss_percent) {
            return false;
        }
        std::uint64_t due = now_ms + static_cast<std::uint64_t>(settings_.delay_ms > 0 ? settings_.delay_ms : 0);
        if (settings_.jitter_ms > 0) {
            due += rng_() % static_cast<std::uint32_t>(settings_.jitter_ms + 1);
        }
        if (reliable && due < last_reliable_due_) {
            due = last_reliable_due_;
        }
        if (reliable) last_reliable_due_ = due;
        held_.push_back(Held{due, std::move(item)});
        return true;
    }

    // Everything due at `now_ms`, in the order it becomes due (ties: arrival order).
    std::vector<Item> take(std::uint64_t now_ms) {
        std::vector<Item> out;
        // Few items are ever held: a scan keeps unreliable items free to overtake each other.
        for (;;) {
            auto best = held_.end();
            for (auto it = held_.begin(); it != held_.end(); ++it) {
                if (it->due <= now_ms && (best == held_.end() || it->due < best->due)) best = it;
            }
            if (best == held_.end()) break;
            out.push_back(std::move(best->item));
            held_.erase(best);
        }
        return out;
    }

    std::size_t held() const { return held_.size(); }

private:
    struct Held {
        std::uint64_t due;
        Item item;
    };
    NetemSettings settings_;
    std::mt19937 rng_;
    std::deque<Held> held_;
    std::uint64_t last_reliable_due_ = 0;
};

}  // namespace sh::net
