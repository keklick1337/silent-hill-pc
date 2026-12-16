// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/screens/staff_roll_screen.h"

#include "engine/screens/staff_roll_data.h"

#include <algorithm>

namespace sh::screens {
namespace {

namespace d2 = sh::draw2d;

// The ending index of the UFO ending's tilted roll (kEndingNames).
constexpr std::int32_t kUfoEnding = 5;
// More lines are dropped (the roll's row table of the original had this room).
constexpr std::size_t kLineCapacity = 1024;


// Packet code bytes of the original primitives (the shading and size flags are read back from them).
constexpr std::uint32_t kSpriteCode = 0x64;
constexpr std::uint32_t kQuadCode = 0x2C;

struct Texel {
    d2::TexCoord uv;
    std::uint16_t extra;
};
Texel texel(std::uint32_t word) {
    return {{static_cast<std::uint8_t>(word), static_cast<std::uint8_t>(word >> 8)},
            static_cast<std::uint16_t>(word >> 16)};
}
d2::Rgb rgb(std::uint32_t word) {
    return {static_cast<std::uint8_t>(word), static_cast<std::uint8_t>(word >> 8),
            static_cast<std::uint8_t>(word >> 16)};
}
d2::Shade shade(std::uint32_t code) { return {(code & 2) != 0, (code & 1) != 0}; }
std::uint32_t color_word(std::uint32_t code, const RollPrim& r) {
    return r.rgb | (code << 24) | ((r.semi_transparent ? 1u : 0u) << 25);
}

class Sink final : public RollSink {
public:
    Sink(const StaffRollScreen& screen, StaffRollScreenHost& host, bool bars) : screen_(screen), host_(host), bars_(bars) {}
    void prim(const RollPrim& r) override {
        if ((r.kind == RollPrim::Kind::Bar) != bars_) {
            return;
        }
        for (const d2::Command& c : screen_.commands(r)) {
            host_.submit(bars_ ? RollLayer::NextFrameBack : RollLayer::Text, c);
        }
    }

private:
    const StaffRollScreen& screen_;
    StaffRollScreenHost& host_;
    bool bars_;
};

}  // namespace

EndingTiming StaffRollScreen::ending_timing(std::int32_t ending) const {
    if (own_ && ending == kOwnRoll) {
        return own_->timing;
    }
    if (!roll_ || ending < 0 || static_cast<std::size_t>(ending) >= kEndingCount) {
        return {};
    }
    return roll_->data.endings[static_cast<std::size_t>(ending)].timing;
}

std::int32_t StaffRollScreen::ending_music(std::int32_t ending) const {
    if (own_ && ending == kOwnRoll) {
        return own_->music;
    }
    if (!roll_ || ending < 0 || static_cast<std::size_t>(ending) >= kEndingCount) {
        return -1;
    }
    return music_ids_[static_cast<std::size_t>(ending)];
}

std::string StaffRollScreen::ending_music_name(std::int32_t ending) const {
    if (own_ && ending == kOwnRoll) {
        return own_->music_name;
    }
    if (!roll_ || ending < 0 || static_cast<std::size_t>(ending) >= kEndingCount) {
        return {};
    }
    return roll_->data.endings[static_cast<std::size_t>(ending)].music;
}

void StaffRollScreen::set_font_image(std::uint8_t page_byte, std::int16_t clut_x, std::int16_t clut_y) {
    font_page_ = page_byte;
    font_tpage_ = static_cast<std::uint16_t>((page_byte & 0x10) | (page_byte & 0xF));
    font_clut_ = static_cast<std::uint16_t>((clut_y << 6) | ((clut_x >> 4) & 0x3F));
}

void StaffRollScreen::set_flat_blend_mode(std::uint32_t mode) {
    const std::uint32_t page = font_page_;
    font_tpage_ = static_cast<std::uint16_t>(((mode & 3) << 5) | (((page << 4) & (1u << 8)) >> 4) |
                                             static_cast<std::uint8_t>(page & 0xF));
}

void StaffRollScreen::plane_changed() {
    plane_tpage_ = font_tpage_;
    plane_clut_ = font_clut_;
}

std::vector<d2::Command> StaffRollScreen::commands(const RollPrim& r) const {
    switch (r.kind) {
        case RollPrim::Kind::Glyph:
        case RollPrim::Kind::LogoGlyph: {
            const bool logo = r.kind == RollPrim::Kind::LogoGlyph;
            const std::uint32_t color = color_word(kSpriteCode, r) ^ (logo ? (24u << 24) : 0u);
            const Texel tex = texel(static_cast<std::uint32_t>(r.uv[0]) + (static_cast<std::uint32_t>(font_clut_) << 16));
            d2::Sprite s;
            s.color = rgb(color);
            s.shade = shade(color >> 24);
            s.size = static_cast<d2::RectSize>((color >> 27) & 3);
            s.at = {static_cast<std::int16_t>(r.x[0]), static_cast<std::int16_t>(r.y[0])};
            s.uv = tex.uv;
            s.palette = d2::Palette::from_word(tex.extra);
            s.w = 24;
            s.h = 24;
            return {s};
        }
        case RollPrim::Kind::TexturePage: {
            d2::DrawMode mode;
            mode.page = d2::TexturePage::from_word(font_tpage_);
            mode.dither = true;
            return {mode};
        }
        case RollPrim::Kind::Quad: {
            const std::uint32_t color = color_word(kQuadCode, r);
            const Texel t0 = texel(static_cast<std::uint32_t>(r.uv[0]) + (static_cast<std::uint32_t>(plane_clut_) << 16));
            const Texel t1 = texel(static_cast<std::uint32_t>(r.uv[1]) + (static_cast<std::uint32_t>(plane_tpage_) << 16));
            d2::Polygon p;
            p.count = 4;
            p.textured = true;
            p.shade = shade(color >> 24);
            p.color[0] = rgb(color);
            p.uv[0] = t0.uv;
            p.uv[1] = t1.uv;
            p.uv[2] = texel(static_cast<std::uint32_t>(r.uv[2])).uv;
            p.uv[3] = texel(static_cast<std::uint32_t>(r.uv[3])).uv;
            p.palette = d2::Palette::from_word(t0.extra);
            p.page = d2::TexturePage::from_word(t1.extra);
            for (int i = 0; i < 4; ++i) {
                p.xy[i] = {static_cast<std::int16_t>(r.x[i]), static_cast<std::int16_t>(r.y[i])};
            }
            return {p};
        }
        case RollPrim::Kind::Bar: {
            d2::Fill f;
            f.at = {static_cast<std::int16_t>(r.x[0]), static_cast<std::int16_t>(r.y[0])};
            f.w = static_cast<std::uint16_t>(r.x[1]);
            f.h = static_cast<std::uint16_t>(r.y[1]);
            return {f};
        }
    }
    return {};
}

StaffRoll* StaffRollScreen::roll(StaffRollScreenHost& host) {
    if (mods::data_stale(epoch_)) {
        roll_.reset();
        load_tried_ = false;
    }
    if (roll_ || load_tried_) {
        return roll_ ? roll_->roll.get() : nullptr;
    }
    load_tried_ = true;
    std::string source;
    Result<StaffRollData> data = load_staff_roll(host.gamedata_dir(), host.mods_dir(), &source);
    if (!data) {
        host.log(true, "[CREDITS] " + data.error() + " - the staff roll draws nothing");
        return nullptr;
    }
    roll_.emplace();
    roll_->data = std::move(data.value());
    roll_->roll = std::make_unique<StaffRoll>(roll_->data.font, roll_->data.style);
    for (std::size_t i = 0; i < kEndingCount; i++) {
        const std::string& music = roll_->data.endings[i].music;
        music_ids_[i] = host.sound_number(music);
        if (music_ids_[i] < 0) {
            host.log(true, "[CREDITS] " + source + ": ending \"" + std::string(kEndingNames[i]) + "\" music \"" +
                               music + "\" is no sound - that roll plays silent");
        }
    }

    if (roll_->data.lines.size() > kLineCapacity) {
        host.log(false, "[CREDITS] " + source + ": more than " + std::to_string(kLineCapacity) +
                            " lines, the rest is dropped");
    }
    point_lines_at(own_ ? own_->lines : roll_->data.lines);
    host.log(false, "[CREDITS] " + source + ": " + std::to_string(std::min(roll_->data.lines.size(), kLineCapacity)) + " lines");
    return roll_->roll.get();
}

void StaffRollScreen::point_lines_at(std::vector<std::string>& lines) {
    lines_.clear();
    for (std::string& line : lines) {
        if (lines_.size() == kLineCapacity) {
            break;
        }
        lines_.push_back(line.data());
    }
    lines_.push_back(nullptr);
}

std::int32_t StaffRollScreen::roll_width(std::string_view text) const {
    if (!roll_) {
        return 0;
    }
    std::int32_t width = 0;
    for (const char c : text) {
        width += roll_->data.font.advance[static_cast<std::uint8_t>(c)];
    }
    return width;
}

bool StaffRollScreen::use_lines(const std::vector<std::string>& rows, const std::vector<std::string>& logo,
                                const std::string& music, std::int32_t length, StaffRollScreenHost& host) {
    if (roll(host) == nullptr) {
        return false;
    }
    // Printable ASCII is what the roll font has glyphs for; a row with anything else is drawn by the host.
    auto spellable = [](std::string_view text) {
        for (const char c : text) {
            if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) {
                return false;
            }
        }
        return true;
    };
    // Centred as the game's own lines are: the measured span, moved back by half of it. Braces are markup.
    auto encode = [&](std::string_view text) -> std::string {
        std::string markup = "{span}{back_half}";
        for (const char c : text) {
            if (c == '{' || c == '}') {
                static const char kHex[] = "0123456789ABCDEF";
                markup += "{x";
                markup += kHex[(static_cast<unsigned char>(c) >> 4) & 0xF];
                markup += kHex[static_cast<unsigned char>(c) & 0xF];
                markup += "}";
            } else {
                markup += c;
            }
        }
        markup += "{/span}";
        Result<std::string> bytes = encode_roll_markup(markup, roll_->data.font);
        return bytes ? bytes.value() : std::string();
    };

    OwnRoll own;
    own.lines.reserve(rows.size());
    own.texts.reserve(rows.size());
    for (const std::string& row : rows) {
        if (row.empty() || spellable(row)) {
            own.lines.push_back(row.empty() ? std::string() : encode(row));
            own.texts.emplace_back();
        } else {
            own.lines.emplace_back();
            own.texts.push_back(row);
        }
    }
    for (std::size_t i = 0; i < logo.size(); ++i) {
        // The font's line height is its glyphs' own: a blank line between keeps the rows' spacing.
        if (i > 0) {
            own.logo += "\n\n";
        }
        own.logo += spellable(logo[i]) ? encode(logo[i]) : std::string();
    }
    own.timing = {0, length};
    own.music = host.sound_number(music);
    own.music_name = music;
    if (own.music < 0) {
        host.log(true, "[CREDITS] music \"" + music + "\" is no sound - the roll plays silent");
    }
    own_ = std::move(own);
    point_lines_at(own_->lines);
    return true;
}

void StaffRollScreen::use_game_lines() {
    if (!own_) {
        return;
    }
    own_.reset();
    if (roll_) {
        point_lines_at(roll_->data.lines);
    } else {
        lines_.assign(1, nullptr);
    }
}

const std::string* StaffRollScreen::row_text(std::int32_t index) const {
    if (!own_ || index < 0 || static_cast<std::size_t>(index) >= own_->texts.size() ||
        own_->texts[static_cast<std::size_t>(index)].empty()) {
        return nullptr;
    }
    return &own_->texts[static_cast<std::size_t>(index)];
}

void StaffRollScreen::start_flat(std::int32_t ending, StaffRollScreenHost& host) {
    if (StaffRoll* r = roll(host)) {
        r->start_flat(ending, host);
    }
}

bool StaffRollScreen::music_started(StaffRollScreenHost& host) {
    StaffRoll* r = roll(host);
    return r != nullptr && r->music_started(host);
}

bool StaffRollScreen::finish(StaffRollScreenHost& host) {
    StaffRoll* r = roll(host);
    return r != nullptr && r->finish(host);
}

void StaffRollScreen::update(StaffRollScreenHost& host) {
    if (StaffRoll* r = roll(host)) {
        Sink text(*this, host, false);
        Sink bars(*this, host, true);
        r->update(host, text, bars);
    }
}

void StaffRollScreen::start_perspective(StaffRollScreenHost& host) {
    if (StaffRoll* r = roll(host)) {
        r->start_perspective(kUfoEnding, host);
    }
}

bool StaffRollScreen::update_perspective(StaffRollScreenHost& host) {
    StaffRoll* r = roll(host);
    if (r == nullptr) {
        return false;
    }
    Sink text(*this, host, false);
    return r->update_perspective(host, text);
}

}  // namespace sh::screens
