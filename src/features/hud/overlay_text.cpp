// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/hud/overlay_text.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "engine/app/screen_kit/text_raster.h"
#include "i18n/localization.h"

extern "C" const char* ShGameData_Path(void);

namespace sh::hud {

namespace {

namespace ov = sh::overlay;

struct CachedLine {
    ov::TextureId texture = 0;
    int width = 0;
    int height = 0;
    int ink_top = 0, ink_bottom = 0;  // the rows with ink, [top, bottom)
    std::uint64_t used = 0;
};

// The cache outlives no language: a switch drops every line, since another language draws with other fonts.
class LineCache {
public:
    const CachedLine& get(std::string_view text, float px) {
        if (language_seen_ != sh::i18n::language_generation()) clear();
        std::string key(text);
        key += '\x1f';
        key += std::to_string(static_cast<int>(px * 4.0f));
        auto it = lines_.find(key);
        if (it == lines_.end()) {
            if (lines_.size() >= kMostLines) evict();
            it = lines_.emplace(std::move(key), make(text, px)).first;
        }
        it->second.used = ++clock_;
        return it->second;
    }

private:
    static constexpr std::size_t kMostLines = 512;

    CachedLine make(std::string_view text, float px) {
        CachedLine line;
        if (!raster_) {
            const char* data = ShGameData_Path();
            raster_ = std::make_unique<sh::screen_kit::TextRaster>(std::filesystem::path(data != nullptr ? data : ".") /
                                                                   "font");
        }
        const sh::i18n::Language& language = sh::i18n::language();
        std::vector<std::string> families = {"Barlow Semi Condensed"};
        families.insert(families.end(), language.fonts.begin(), language.fonts.end());
        const sh::screen_kit::TextBitmap bitmap =
            raster_->render(text, px, families, language.direction == sh::i18n::Direction::Rtl);
        line.width = bitmap.width;
        line.height = bitmap.height;
        line.ink_top = bitmap.height;
        for (int y = 0; y < bitmap.height; ++y) {
            const auto row = bitmap.alpha.begin() + static_cast<std::ptrdiff_t>(y) * bitmap.width;
            if (std::any_of(row, row + bitmap.width, [](std::uint8_t a) { return a >= 128; })) {
                line.ink_top = std::min(line.ink_top, y);
                line.ink_bottom = y + 1;
            }
        }
        if (line.ink_bottom <= line.ink_top) line.ink_top = line.ink_bottom = 0;
        if (bitmap.width > 0 && bitmap.height > 0) {
            line.texture = ov::overlay().textures().create(bitmap.width, bitmap.height, ov::Format::Alpha8,
                                                           ov::Filter::Linear, bitmap.alpha.data());
        }
        return line;
    }

    // The older half goes, so a panel that keeps changing a value does not refill the cache every frame.
    void evict() {
        std::vector<std::pair<std::uint64_t, std::string>> by_age;
        by_age.reserve(lines_.size());
        for (const auto& [key, line] : lines_) by_age.emplace_back(line.used, key);
        std::sort(by_age.begin(), by_age.end());
        for (std::size_t i = 0; i < by_age.size() / 2; ++i) drop(by_age[i].second);
    }

    void drop(const std::string& key) {
        const auto it = lines_.find(key);
        if (it == lines_.end()) return;
        if (it->second.texture != 0) ov::overlay().textures().destroy(it->second.texture);
        lines_.erase(it);
    }

    void clear() {
        for (const auto& [key, line] : lines_) {
            if (line.texture != 0) ov::overlay().textures().destroy(line.texture);
        }
        lines_.clear();
        language_seen_ = sh::i18n::language_generation();
    }

    std::unique_ptr<sh::screen_kit::TextRaster> raster_;
    std::map<std::string, CachedLine, std::less<>> lines_;
    std::uint64_t clock_ = 0;
    unsigned language_seen_ = ~0u;
};

LineCache& cache() {
    static LineCache c;
    return c;
}

// The byte length of the first `count` code points of a UTF-8 string.
std::size_t prefix_bytes(std::string_view text, std::size_t count) {
    std::size_t at = 0;
    while (at < text.size() && count > 0) {
        ++at;
        while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0u) == 0x80u) ++at;
        --count;
    }
    return at;
}

std::size_t code_points(std::string_view text) {
    std::size_t n = 0;
    for (const char c : text) n += (static_cast<unsigned char>(c) & 0xC0u) != 0x80u ? 1 : 0;
    return n;
}

}  // namespace

TextExtent OverlayText::measure(std::string_view utf8, float px) {
    if (utf8.empty()) return {0.0f, px};
    const CachedLine& line = cache().get(utf8, px);
    return {static_cast<float>(line.width), static_cast<float>(line.height)};
}

InkBand OverlayText::cap_band(float px) {
    const CachedLine& line = cache().get("H", px);
    if (line.ink_bottom <= line.ink_top) return {0.0f, px};
    return {static_cast<float>(line.ink_top), static_cast<float>(line.ink_bottom - line.ink_top)};
}

float OverlayText::draw(std::string_view utf8, float px, float x, float y, const ov::Color& color, TextAlign align) {
    if (utf8.empty()) return 0.0f;
    const CachedLine& line = cache().get(utf8, px);
    if (line.texture == 0) return 0.0f;
    const float w = static_cast<float>(line.width);
    const float left = align == TextAlign::Right ? x - w : align == TextAlign::Centre ? x - w * 0.5f : x;
    ov::overlay().quad(ov::Space::Picture, {left, y, w, static_cast<float>(line.height)}, color, line.texture);
    return w;
}

float OverlayText::draw_fitted(std::string_view utf8, float px, float x, float y, float max_width,
                               const ov::Color& color, TextAlign align) {
    if (measure(utf8, px).width <= max_width) return draw(utf8, px, x, y, color, align);
    // The longest start that fits with the dots after it, found by halving.
    static std::map<std::string, std::string, std::less<>> cut_cache;
    std::string key = std::string(utf8) + '\x1f' + std::to_string(static_cast<int>(px)) + '\x1f' +
                      std::to_string(static_cast<int>(max_width));
    auto hit = cut_cache.find(key);
    if (hit == cut_cache.end()) {
        std::size_t lo = 0, hi = code_points(utf8);
        while (lo < hi) {
            const std::size_t mid = (lo + hi + 1) / 2;
            const std::string candidate = std::string(utf8.substr(0, prefix_bytes(utf8, mid))) + "...";
            if (measure(candidate, px).width <= max_width) {
                lo = mid;
            } else {
                hi = mid - 1;
            }
        }
        if (cut_cache.size() > 256) cut_cache.clear();
        hit = cut_cache.emplace(std::move(key), std::string(utf8.substr(0, prefix_bytes(utf8, lo))) + "...").first;
    }
    return draw(hit->second, px, x, y, color, align);
}

std::vector<std::string> OverlayText::wrap(std::string_view utf8, float px, float max_width) {
    std::vector<std::string> lines;
    std::string line;
    std::size_t at = 0;
    while (at <= utf8.size()) {
        const std::size_t space = utf8.find(' ', at);
        const std::string_view word =
            utf8.substr(at, space == std::string_view::npos ? std::string_view::npos : space - at);
        const std::string tried = line.empty() ? std::string(word) : line + " " + std::string(word);
        if (!line.empty() && measure(tried, px).width > max_width) {
            lines.push_back(line);
            line = std::string(word);
        } else {
            line = tried;
        }
        if (space == std::string_view::npos) break;
        at = space + 1;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

OverlayText& overlay_text() {
    static OverlayText text;
    return text;
}

}  // namespace sh::hud
