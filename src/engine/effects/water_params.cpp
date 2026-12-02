// SPDX-License-Identifier: GPL-3.0-or-later
// gamedata/effects/water.json.

#include <stdexcept>

#include "engine/effects/effects_file.h"
#include "engine/effects/water.h"
#include "formats/common/json.h"

namespace sh::effects {

namespace {

using json::Value;

const Value& array_of(const Value& parent, std::string_view key, std::size_t size) {
    const Value& v = parse::member(parent, key);
    if (!v.is_array() || (size != 0 && v.array().size() != size)) {
        parse::fail(v, size != 0 ? "a list of " + std::to_string(size) + " is expected" : "a list is expected");
    }
    return v;
}

double real_of(const Value& parent, std::string_view key, double lo, double hi) {
    const Value& v = parse::member(parent, key);
    if (!v.is_number() || v.number() < lo || v.number() > hi) {
        parse::fail(v, "a number from " + std::to_string(lo) + " to " + std::to_string(hi) + " is expected");
    }
    return v.number();
}

WaterCurve curve_of(const Value& root, std::string_view key) {
    const Value& c = parse::member(root, key);
    parse::reject_unknown(c, {"values", "range"});
    WaterCurve out;
    const Value& values = array_of(c, "values", 0);
    if (values.array().size() < 2) {
        parse::fail(values, "a curve needs at least two values");
    }
    for (const Value& e : values.array()) {
        out.values.push_back(parse::integer(e, -(1 << 24), 1 << 24));
    }
    const Value& range = array_of(c, "range", 2);
    out.min_x = parse::integer(range.array()[0], -(1 << 24), 1 << 24);
    out.max_x = parse::integer(range.array()[1], -(1 << 24), 1 << 24);
    if (out.max_x <= out.min_x || (out.max_x - out.min_x) < static_cast<std::int32_t>(out.values.size() - 1)) {
        parse::fail(range, "the range is too short for the values");
    }
    return out;
}

}  // namespace

Result<WaterParams> parse_water_params(std::string_view json_text) try {
    const Result<json::Value> doc = json::parse(json_text);
    if (!doc) {
        return Result<WaterParams>::fail(doc.error());
    }
    const Value& root = doc.value();
    if (!root.is_object()) {
        throw std::runtime_error("the file must be an object");
    }
    parse::reject_unknown(root, {"flare_intensity", "flare_distance", "flare_angle", "flare_max", "ray_angles",
                                 "ray_shape", "hidden_depth", "glint_slot", "octagon", "scroll", "surface", "original"});
    WaterParams p;
    p.flare_intensity = curve_of(root, "flare_intensity");
    p.flare_distance = curve_of(root, "flare_distance");
    p.flare_angle = curve_of(root, "flare_angle");
    p.flare_max = parse::integer_of(root, "flare_max", 0, 1 << 20);
    const Value& angles = array_of(root, "ray_angles", p.ray_angles.size());
    for (std::size_t i = 0; i < p.ray_angles.size(); i++) {
        p.ray_angles[i] = parse::integer(angles.array()[i], -32768, 32767);
    }
    const Value& shape = array_of(root, "ray_shape", 4);
    for (std::size_t i = 0; i < 4; i++) {
        const Value& pt = shape.array()[i];
        if (!pt.is_array() || pt.array().size() != 2) {
            parse::fail(pt, "a point is [x, y]");
        }
        p.ray_shape[i] = {parse::integer(pt.array()[0], -4096, 4096), parse::integer(pt.array()[1], -4096, 4096)};
    }
    p.hidden_depth = parse::integer_of(root, "hidden_depth", 0, 1 << 20);
    p.glint_slot = parse::integer_of(root, "glint_slot", 0, 4095);

    const Value& oct = parse::member(root, "octagon");
    parse::reject_unknown(oct, {"centre_z", "inner_radius", "inner_z", "outer_radius", "outer_z", "outer_top",
                                "ring_slot", "band_slot", "colors"});
    p.octagon_centre_z = parse::integer_of(oct, "centre_z", -32768, 32767);
    p.inner_radius = parse::integer_of(oct, "inner_radius", 0, 32767);
    p.inner_z = parse::integer_of(oct, "inner_z", -32768, 32767);
    p.outer_radius = parse::integer_of(oct, "outer_radius", 0, 32767);
    p.outer_z = parse::integer_of(oct, "outer_z", -32768, 32767);
    p.outer_top = parse::integer_of(oct, "outer_top", -32768, 32767);
    p.ring_slot = parse::integer_of(oct, "ring_slot", 0, 4095);
    p.band_slot = parse::integer_of(oct, "band_slot", 0, 4095);
    const Value& colors = array_of(oct, "colors", 4);
    for (std::size_t i = 0; i < 4; i++) {
        const Value& prim = colors.array()[i];
        if (!prim.is_array() || prim.array().size() != 4) {
            parse::fail(prim, "a primitive's colours are four [r, g, b] corners");
        }
        for (std::size_t k = 0; k < 4; k++) {
            std::uint8_t c[3];
            parse::rgb(prim.array()[k], c);
            p.octagon_colors[i][k] = Rgb{c[0], c[1], c[2]};
        }
    }

    const Value& scroll = parse::member(root, "scroll");
    parse::reject_unknown(scroll, {"tick", "period"});
    p.scroll_tick = parse::integer_of(scroll, "tick", 1, 1 << 16);
    p.scroll_period = parse::integer_of(scroll, "period", 1, 1 << 16);

    const Value& surface = parse::member(root, "surface");
    parse::reject_unknown(surface, {"material", "reflection"});
    const Value& material = parse::member(surface, "material");
    if (!material.is_string() || material.string().empty()) {
        parse::fail(material, "a material name is expected");
    }
    p.surface_material = material.string();
    const Value& reflection = parse::member(surface, "reflection");
    parse::reject_unknown(reflection, {"strength", "tint", "blur", "plane_offset", "lines"});
    p.reflection_strength = real_of(reflection, "strength", 0.0, 8.0);
    parse::rgb(parse::member(reflection, "tint"), p.reflection_tint.data());
    p.reflection_blur = real_of(reflection, "blur", 0.0, 16.0);
    p.reflection_plane_offset = real_of(reflection, "plane_offset", -100.0, 100.0);
    p.reflection_lines = parse::integer_of(reflection, "lines", 16, 2160);

    const Value& original = parse::member(root, "original");
    parse::reject_unknown(original, {"sheet_page", "sheet_palette", "target", "surface_color", "surface_slot", "texel_scale",
                                     "hole_bias", "glint_step", "glint_color_step", "size_step", "first_shift",
                                     "second_shift", "second_lead", "second_row", "dither"});
    OriginalSurface& o = p.original;
    o.sheet_page = parse::integer_of(original, "sheet_page", 0, 0x1FF);
    if (((o.sheet_page >> 7) & 3) == 3) {
        parse::fail(parse::member(original, "sheet_page"), "a page of 4, 8 or 16-bit texels is expected");
    }
    const auto place = [&](std::string_view key, std::int32_t max_x, std::array<std::int32_t, 2>& out) {
        const Value& v = array_of(original, key, 2);
        out = {parse::integer(v.array()[0], 0, max_x), parse::integer(v.array()[1], 0, 511)};
    };
    place("sheet_palette", 1023, o.sheet_palette);
    place("target", 1024 - kSurfacePictureSize, o.target);
    o.surface_color = parse::integer_of(original, "surface_color", 0, 255);
    o.surface_slot = parse::integer_of(original, "surface_slot", 0, 4095);
    o.texel_scale = real_of(original, "texel_scale", 0.25, 8.0);
    o.hole_bias = parse::integer_of(original, "hole_bias", 0, 255);
    o.glint_step = parse::integer_of(original, "glint_step", 0, 255);
    o.glint_color_step = real_of(original, "glint_color_step", 0.0, 0.3);
    o.size_step = real_of(original, "size_step", 0.0, 0.19);
    o.first_shift = parse::integer_of(original, "first_shift", 0, 15);
    o.second_shift = parse::integer_of(original, "second_shift", 0, 15);
    o.second_lead = parse::integer_of(original, "second_lead", 0, 1 << 16);
    o.second_row = parse::integer_of(original, "second_row", 0, 255);
    o.dither = parse::boolean_of(original, "dither");
    return Result<WaterParams>::ok(std::move(p));
} catch (const std::exception& e) {
    return Result<WaterParams>::fail(e.what());
}

Result<WaterParams> load_water_params(const std::filesystem::path& gamedata_dir,
                                      const std::filesystem::path& mods_dir, std::string* source) {
    const Result<std::string> text = read_effect_file(gamedata_dir, mods_dir, "effects/water.json", source);
    if (!text) {
        return Result<WaterParams>::fail(text.error());
    }
    Result<WaterParams> parsed = parse_water_params(text.value());
    if (!parsed) {
        return Result<WaterParams>::fail((source != nullptr ? *source + ": " : std::string()) + parsed.error());
    }
    return parsed;
}

}  // namespace sh::effects
