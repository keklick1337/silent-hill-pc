// SPDX-License-Identifier: GPL-3.0-or-later
//
// Small text panels drawn over the picture: the free camera's key list, the frame-rate counter, the profiler.
// A panel is a few rows of "key<TAB>description" (a row without a tab is a heading over both columns): the keys
// are right-aligned so the descriptions start in one column. The text is white with a dark outline. Each character is
// drawn once per text height into a shared picture (an atlas) and the rows are quads over it: the profiler's figures
// change twice a second, and drawing a whole panel again at 4K took longer than a frame.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace sh::hud {

struct PanelBitmap {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;  // straight alpha, rows top to bottom

    bool empty() const { return rgba.empty(); }
};

// Where the rows put their characters: the top left corner of each character's coverage, in pixels of the panel.
struct PanelLayout {
    struct Glyph {
        unsigned char c = 0;
        int x = 0;
        int y = 0;
    };
    int width = 0;
    int height = 0;
    int outline = 0;  // thickness of the outline in pixels
    std::vector<Glyph> glyphs;

    bool empty() const { return width <= 0 || height <= 0; }
};

// How much of each pixel a character covers, 0..255, rows top to bottom.
struct GlyphCoverage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> cells;

    bool empty() const { return cells.empty(); }
};

// Every character of a text height twice, as an alpha-only picture: its coverage, and its outline's (the coverage
// widened by the outline's thickness). Both cells of a character have its coverage's size plus the outline on each
// side, so the two are drawn over the same rectangle.
struct PanelAtlas {
    struct Cell {
        int x = 0;
        int y = 0;
        int w = 0;  // 0: nothing to draw
        int h = 0;
    };
    int width = 0;
    int height = 0;
    int outline = 0;
    std::vector<std::uint8_t> alpha;
    std::array<Cell, 256> text{};
    std::array<Cell, 256> edge{};

    bool empty() const { return alpha.empty(); }
};

// The typeface of the panels. Rows are read byte by byte: the panels' text is Latin.
class PanelFont {
public:
    PanelFont();
    ~PanelFont();
    PanelFont(const PanelFont&) = delete;
    PanelFont& operator=(const PanelFont&) = delete;

    // Reads a TrueType file. False (the font stays unusable) when it cannot be read or is no font.
    bool load(const std::filesystem::path& file);
    bool ready() const;

    // The rows as one picture at the given text height in pixels; empty when the font is not ready or the
    // picture would be degenerate or wider or taller than 4096 pixels.
    PanelBitmap render(std::span<const std::string> rows, float pixel_height) const;
    // The places of the characters of render(), and its size; empty where render() would be.
    PanelLayout layout(std::span<const std::string> rows, float pixel_height) const;
    // One character's coverage; empty for a blank one, or one much larger than the text height.
    GlyphCoverage glyph(unsigned char c, float pixel_height) const;
    // Every byte's character at this text height; empty when the font is not ready or the picture would be too big.
    PanelAtlas atlas(float pixel_height) const;

private:
    struct Face;
    std::unique_ptr<Face> face_;
};

// The font all panels share (gamedata/font/BarlowSemiCondensed-Regular.ttf), read on the first call. Call it from
// the game loop: the panels are drawn in the middle of a frame, where a file read would race the loader.
PanelFont& shared_font();
void load_shared_font();

// A panel on the screen: a translucent dark box with the rows on it.
class TextPanel {
public:
    // Where the box goes, in pixels of the picture, from its top left corner.
    struct Box {
        float x = 0.0f;
        float y = 0.0f;
    };

    // Lays the rows out again when they or the text height changed; the atlas is drawn again only for a new text
    // height. False when there is nothing to draw.
    bool set(std::span<const std::string> rows, int pixel_height);
    // Size of the box with `padding` pixels around the text.
    float box_width(float padding) const { return static_cast<float>(width_) + 2.0f * padding; }
    float box_height(float padding) const { return static_cast<float>(height_) + 2.0f * padding; }
    void draw(Box box, float padding) const;

private:
    std::uint32_t texture_ = 0;  // the atlas
    PanelAtlas atlas_;           // its cells; the pixels went to the texture
    int atlas_height_ = 0;       // the text height it was drawn at
    PanelLayout layout_;
    int width_ = 0;
    int height_ = 0;
    int pixel_height_ = 0;
    bool ready_ = false;
    std::string text_;
};

}  // namespace sh::hud
