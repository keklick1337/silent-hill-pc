// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/screens/credits_veil.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <random>
#include <stdexcept>

#include "engine/mods/data_merge.h"
#include "formats/common/json.h"

namespace sh::screens {

namespace {

using json::Value;

constexpr float kTwoPi = 6.28318530718f;

[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }

std::string at(const Value& v, std::string_view what) {
    return "line " + std::to_string(v.line()) + ", column " + std::to_string(v.column()) + ": " + std::string(what);
}

void reject_unknown(const Value& object, std::initializer_list<std::string_view> known) {
    for (const auto& [key, value] : object.members()) {
        bool found = key.rfind("_", 0) == 0 || key == "description";  // notes for people
        for (std::string_view k : known) {
            found = found || key == k;
        }
        if (!found) {
            fail(at(value, "unknown key \"" + key + "\""));
        }
    }
}

void read_real(const Value& parent, std::string_view key, float lo, float hi, float& out) {
    const Value* v = parent.find(key);
    if (v == nullptr) {
        return;
    }
    if (!v->is_number() || v->number() < lo || v->number() > hi) {
        fail(at(*v, "\"" + std::string(key) + "\" must be a number in " + json::format_number(lo) + ".." +
                        json::format_number(hi)));
    }
    out = static_cast<float>(v->number());
}

std::array<std::uint8_t, 3> color_of(const Value& v) {
    if (!v.is_array() || v.array().size() != 3) {
        fail(at(v, "a color is [r, g, b]"));
    }
    std::array<std::uint8_t, 3> rgb{};
    for (std::size_t i = 0; i < 3; i++) {
        const Value& c = v.array()[i];
        if (!c.is_integer() || c.integer() < 0 || c.integer() > 255) {
            fail(at(c, "color components are 0..255"));
        }
        rgb[i] = static_cast<std::uint8_t>(c.integer());
    }
    return rgb;
}

void read_color(const Value& parent, std::string_view key, std::array<std::uint8_t, 3>& out) {
    if (const Value* v = parent.find(key); v != nullptr) {
        out = color_of(*v);
    }
}

void read_string(const Value& parent, std::string_view key, std::string& out) {
    if (const Value* v = parent.find(key); v != nullptr) {
        if (!v->is_string()) {
            fail(at(*v, "\"" + std::string(key) + "\" must be a string"));
        }
        out = v->string();
    }
}

float smooth(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// Brightness of the roll at a height of the picture: nothing at the very top and bottom, full between the bands.
float edge_alpha(float y, float edge) {
    if (edge <= 0.0f) {
        return y >= 0.0f && y <= 1.0f ? 1.0f : 0.0f;
    }
    return smooth(y / edge) * smooth((1.0f - y) / edge);
}

float line_step(const VeilCreditsData& d, const VeilLine& line) { return d.line_height * line.size * d.spacing; }

}  // namespace

Result<VeilCreditsData> parse_veil_credits(std::string_view json_text) try {
    const Result<Value> parsed = json::parse(json_text);
    if (!parsed) {
        return Result<VeilCreditsData>::fail(parsed.error());
    }
    const Value& root = parsed.value();
    if (!root.is_object()) {
        fail("the file must be an object");
    }
    reject_unknown(root, {"font", "duration", "line_height", "spacing", "tracking", "edge", "drift", "color", "backdrop", "veil",
                          "shadow", "end_clear", "background", "backgrounds", "lines"});
    VeilCreditsData d;
    read_string(root, "font", d.font);
    read_real(root, "duration", 1.0f, 3600.0f, d.duration);
    read_real(root, "end_clear", 0.0f, 600.0f, d.end_clear);
    read_real(root, "shadow", 0.0f, 1.0f, d.shadow);
    read_real(root, "line_height", 0.01f, 0.5f, d.line_height);
    read_real(root, "spacing", 0.5f, 10.0f, d.spacing);
    read_real(root, "tracking", -0.2f, 1.0f, d.tracking);
    read_real(root, "edge", 0.0f, 0.5f, d.edge);
    read_color(root, "color", d.color);
    if (const Value* v = root.find("backdrop"); v != nullptr) {
        if (!v->is_bool()) {
            fail(at(*v, "\"backdrop\" must be true or false"));
        }
        d.backdrop = v->boolean();
    }
    if (const Value* drift = root.find("drift"); drift != nullptr) {
        if (!drift->is_object()) {
            fail(at(*drift, "\"drift\" must be an object"));
        }
        reject_unknown(*drift, {"sway", "sway_period", "breath", "breath_period"});
        read_real(*drift, "sway", 0.0f, 0.25f, d.sway);
        read_real(*drift, "sway_period", 0.5f, 600.0f, d.sway_period);
        read_real(*drift, "breath", 0.0f, 1.0f, d.breath);
        read_real(*drift, "breath_period", 0.5f, 600.0f, d.breath_period);
    }
    if (const Value* veil = root.find("veil"); veil != nullptr) {
        if (!veil->is_object()) {
            fail(at(*veil, "\"veil\" must be an object"));
        }
        reject_unknown(*veil, {"color", "strength", "period"});
        read_color(*veil, "color", d.veil_color);
        read_real(*veil, "strength", 0.0f, 1.0f, d.veil_strength);
        read_real(*veil, "period", 1.0f, 3600.0f, d.veil_period);
    }
    if (const Value* bg = root.find("background"); bg != nullptr) {
        if (!bg->is_object()) {
            fail(at(*bg, "\"background\" must be an object"));
        }
        reject_unknown(*bg, {"shuffle", "lead", "gap", "dim"});
        if (const Value* v = bg->find("shuffle"); v != nullptr) {
            if (!v->is_bool()) {
                fail(at(*v, "\"shuffle\" must be true or false"));
            }
            d.shuffle = v->boolean();
        }
        read_real(*bg, "lead", 0.0f, 600.0f, d.lead);
        read_real(*bg, "gap", 0.0f, 600.0f, d.gap);
        read_real(*bg, "dim", 0.0f, 1.0f, d.dim);
    }
    if (const Value* clips = root.find("backgrounds"); clips != nullptr) {
        if (!clips->is_array()) {
            fail(at(*clips, "\"backgrounds\" must be an array"));
        }
        for (const Value& c : clips->array()) {
            if (!c.is_object()) {
                fail(at(c, "a background is an object {movie, from, to, fade_in, fade_out, tail}"));
            }
            reject_unknown(c, {"movie", "from", "to", "fade_in", "fade_out", "tail"});
            VeilClip clip;
            read_string(c, "movie", clip.movie);
            if (clip.movie.empty()) {
                fail(at(c, "a background needs \"movie\""));
            }
            read_real(c, "from", 0.0f, 36000.0f, clip.from);
            if (c.find("to") != nullptr) {
                read_real(c, "to", 0.0f, 36000.0f, clip.to);
                if (clip.to <= clip.from) {
                    fail(at(c, "\"to\" must be after \"from\""));
                }
            }
            read_real(c, "fade_in", 0.0f, 600.0f, clip.fade_in);
            read_real(c, "fade_out", 0.0f, 600.0f, clip.fade_out);
            if (const Value* v = c.find("tail"); v != nullptr) {
                if (!v->is_bool()) {
                    fail(at(*v, "\"tail\" must be true or false"));
                }
                clip.tail = v->boolean();
            }
            d.backgrounds.push_back(std::move(clip));
        }
    }
    const Value* lines = root.find("lines");
    if (lines == nullptr || !lines->is_array()) {
        fail(at(root, "\"lines\" must be an array"));
    }
    for (const Value& l : lines->array()) {
        VeilLine line;
        if (l.is_string()) {
            line.text = l.string();
        } else if (l.is_object()) {
            reject_unknown(l, {"text", "size", "color"});
            read_string(l, "text", line.text);
            read_real(l, "size", 0.1f, 10.0f, line.size);
            if (const Value* c = l.find("color"); c != nullptr) {
                line.color = color_of(*c);
            }
        } else {
            fail(at(l, "a line is a string or an object {text, size, color}"));
        }
        d.lines.push_back(std::move(line));
    }
    return Result<VeilCreditsData>::ok(std::move(d));
} catch (const std::exception& e) {
    return Result<VeilCreditsData>::fail(e.what());
}

Result<VeilCreditsData> load_veil_credits(const std::filesystem::path& gamedata_dir,
                                          const std::filesystem::path& mods_dir, const std::string& relative,
                                          std::string* source) {
    const std::filesystem::path file(relative);
    bool inside = !relative.empty() && file.is_relative();
    for (const std::filesystem::path& part : file) {
        inside = inside && part != "..";
    }
    if (!inside) {
        return Result<VeilCreditsData>::fail("\"" + relative + "\" is not a file of the game data");
    }
    std::string where;
    const Result<std::string> read = mods::read_data_text(gamedata_dir, mods_dir, file, &where);
    if (source != nullptr) {
        *source = where;
    }
    if (!read) {
        return Result<VeilCreditsData>::fail(read.error());
    }
    Result<VeilCreditsData> parsed = parse_veil_credits(read.value());
    if (!parsed) {
        return Result<VeilCreditsData>::fail(where + ": " + parsed.error());
    }
    return parsed;
}

float veil_content_height(const VeilCreditsData& data) {
    float h = 0.0f;
    for (const VeilLine& line : data.lines) {
        h += line_step(data, line);
    }
    return h;
}

std::vector<VeilRow> layout_veil(const VeilCreditsData& data, float time, float duration) {
    std::vector<VeilRow> rows;
    if (duration <= 0.0f || time < 0.0f || time > duration) {
        return rows;
    }
    // The first line enters at the bottom edge at time 0, the last one has left the top at the end.
    const float content = veil_content_height(data);
    const float scrolled = (1.0f + content) * (time / duration);
    float top = 1.0f - scrolled;
    for (std::size_t i = 0; i < data.lines.size(); i++) {
        const VeilLine& line = data.lines[i];
        const float step = line_step(data, line);
        const float y = top;
        top += step;
        const float height = data.line_height * line.size;
        if (line.text.empty() || y + height <= 0.0f || y >= 1.0f) {
            continue;
        }
        // Every line sways and breathes on its own phase, so the block never moves as one rigid sheet.
        const float phase = static_cast<float>(i) * 0.381966f;
        const float breath =
            1.0f - data.breath * (0.5f + 0.5f * std::sin(kTwoPi * (time / data.breath_period + phase * 1.7f)));
        VeilRow row;
        row.line = i;
        row.x_offset = data.sway * std::sin(kTwoPi * (time / data.sway_period + phase));
        row.y_top = y;
        row.height = height;
        row.alpha_top = edge_alpha(y, data.edge) * breath;
        row.alpha_bottom = edge_alpha(y + height, data.edge) * breath;
        if (row.alpha_top <= 0.0f && row.alpha_bottom <= 0.0f) {
            continue;
        }
        rows.push_back(row);
    }
    return rows;
}

std::vector<VeilSlot> schedule_veil_clips(const VeilCreditsData& data, std::uint32_t seed) {
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < data.backgrounds.size(); i++) {
        if (!data.backgrounds[i].tail && data.backgrounds[i].to > data.backgrounds[i].from) {
            order.push_back(i);
        }
    }
    if (data.shuffle) {
        // A generator of its own (xorshift), so the order is the same on every machine for a seed.
        std::uint32_t state = seed != 0 ? seed : 0x9E3779B9u;
        for (std::size_t i = order.size(); i > 1; i--) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            std::swap(order[i - 1], order[state % i]);
        }
    }
    for (std::size_t i = 0; i < data.backgrounds.size(); i++) {
        if (data.backgrounds[i].tail && data.backgrounds[i].to > data.backgrounds[i].from) {
            order.push_back(i);
        }
    }
    std::vector<VeilSlot> slots;
    float at = data.lead;
    for (const std::size_t clip : order) {
        slots.push_back({clip, at});
        at += data.backgrounds[clip].to - data.backgrounds[clip].from + data.gap;
    }
    return slots;
}

float veil_duration(const VeilCreditsData& data, const std::vector<VeilSlot>& slots) {
    if (data.duration > 0.0f) {
        return data.duration;
    }
    if (slots.empty()) {
        return 90.0f;
    }
    const VeilClip& last = data.backgrounds[slots.back().clip];
    return slots.back().start + last.to - last.from;
}

std::optional<VeilClipAt> veil_clip_at(const VeilCreditsData& data, const std::vector<VeilSlot>& slots, float time) {
    for (const VeilSlot& slot : slots) {
        const VeilClip& c = data.backgrounds[slot.clip];
        const float end = slot.start + c.to - c.from;
        if (time < slot.start || time >= end) {
            continue;
        }
        const float in = time - slot.start;
        const float out = end - time;
        float alpha = 1.0f;
        if (c.fade_in > 0.0f) {
            alpha = std::min(alpha, smooth(in / c.fade_in));
        }
        if (c.fade_out > 0.0f) {
            alpha = std::min(alpha, smooth(out / c.fade_out));
        }
        return VeilClipAt{slot.clip, c.from + in, alpha};
    }
    return std::nullopt;
}

bool VeilCredits::start(const std::string& file, float duration, std::string& error,
                        std::optional<std::uint32_t> seed) {
    if (!loader_) {
        error = "the credits cannot be read here";
        return false;
    }
    Result<VeilCreditsData> data = loader_(file);
    if (!data) {
        error = data.error();
        return false;
    }
    data_ = std::move(data.value());
    slots_ = schedule_veil_clips(data_, seed ? *seed : static_cast<std::uint32_t>(std::random_device{}()));
    duration_ = duration > 0.0f ? duration : veil_duration(data_, slots_);
    time_ = 0.0f;
    running_ = true;
    ++generation_;
    return true;
}

void VeilCredits::stop() { running_ = false; }

float VeilCredits::progress() const {
    if (!running_ || duration_ <= 0.0f) {
        return 1.0f;
    }
    return std::clamp(time_ / duration_, 0.0f, 1.0f);
}

void VeilCredits::advance(float seconds) {
    if (!running_) {
        return;
    }
    time_ += std::max(seconds, 0.0f);
    if (time_ >= duration_) {
        running_ = false;
    }
}

VeilCredits& veil_credits() {
    static VeilCredits credits;
    return credits;
}

}  // namespace sh::screens
