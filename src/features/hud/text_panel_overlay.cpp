// SPDX-License-Identifier: GPL-3.0-or-later
//
// The panels of text_panel.h on the engine's overlay, and the font they share.
#include "features/hud/text_panel.h"

#include "engine/log/sh_log.h"
#include "render/overlay/overlay.h"

extern "C" const char* ShGameData_Path(void);

namespace sh::hud {

PanelFont& shared_font() {
    static PanelFont font;
    return font;
}

void load_shared_font() {
    static bool tried = false;
    if (tried) {
        return;
    }
    tried = true;
    const std::filesystem::path file =
        std::filesystem::path(ShGameData_Path()) / "font" / "BarlowSemiCondensed-Regular.ttf";
    if (!shared_font().load(file)) {
        SH_LOG_WARN(RENDER, "text panels: %s is not a usable font, the panels are not drawn", file.string().c_str());
    }
}

bool TextPanel::set(std::span<const std::string> rows, int pixel_height) {
    std::string text;
    for (const std::string& row : rows) {
        text += row;
        text += '\n';
    }
    if (pixel_height == pixel_height_ && text == text_) {
        return ready_;
    }
    pixel_height_ = pixel_height;
    text_ = std::move(text);
    ready_ = false;
    const PanelFont& font = shared_font();
    if (texture_ == 0 || pixel_height != atlas_height_) {
        sh::overlay::TextureStore& textures = sh::overlay::overlay().textures();
        if (texture_ != 0) {
            textures.destroy(texture_);
            texture_ = 0;
        }
        atlas_ = font.atlas(static_cast<float>(pixel_height));
        atlas_height_ = pixel_height;
        if (atlas_.empty()) {
            return false;
        }
        // Nearest: the characters are drawn at their final size, one texel a pixel.
        texture_ = textures.create(atlas_.width, atlas_.height, sh::overlay::Format::Alpha8,
                                   sh::overlay::Filter::Nearest, atlas_.alpha.data());
        atlas_.alpha = {};
        if (texture_ == 0) {
            return false;
        }
    }
    layout_ = font.layout(rows, static_cast<float>(pixel_height));
    width_ = layout_.width;
    height_ = layout_.height;
    ready_ = !layout_.empty();
    return ready_;
}

void TextPanel::draw(Box box, float padding) const {
    if (!ready_ || texture_ == 0) {
        return;
    }
    sh::overlay::Overlay& overlay = sh::overlay::overlay();
    overlay.quad(sh::overlay::Space::Picture, {box.x, box.y, box_width(padding), box_height(padding)},
                 {0.0f, 0.0f, 0.0f, 0.45f});
    const float x0 = box.x + padding - static_cast<float>(atlas_.outline);
    const float y0 = box.y + padding - static_cast<float>(atlas_.outline);
    const float aw = static_cast<float>(atlas_.width);
    const float ah = static_cast<float>(atlas_.height);
    // Every outline first, then the text: a neighbour's outline never covers a character.
    const auto pass = [&](const std::array<PanelAtlas::Cell, 256>& cells, const sh::overlay::Color& color) {
        for (const PanelLayout::Glyph& g : layout_.glyphs) {
            const PanelAtlas::Cell& cell = cells[g.c];
            if (cell.w == 0) {
                continue;
            }
            const float w = static_cast<float>(cell.w);
            const float h = static_cast<float>(cell.h);
            overlay.quad(sh::overlay::Space::Picture,
                         {x0 + static_cast<float>(g.x), y0 + static_cast<float>(g.y), w, h}, color, texture_,
                         {static_cast<float>(cell.x) / aw, static_cast<float>(cell.y) / ah, w / aw, h / ah});
        }
    };
    pass(atlas_.edge, {0.0f, 0.0f, 0.0f, 0.95f});
    pass(atlas_.text, {1.0f, 1.0f, 1.0f, 0.95f});
}

}  // namespace sh::hud
