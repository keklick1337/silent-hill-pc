// SPDX-License-Identifier: GPL-3.0-or-later
// Credits files: the reader and the layout into roll rows.

#include "engine/screens/credits_roll_file.h"

#include "engine/mods/data_merge.h"
#include "formats/common/json.h"

#include <initializer_list>

namespace sh::screens {

namespace {

using json::Value;

// The flat roll's travel from a row entering to leaving, and its speed (staff_roll.cpp).
constexpr std::int32_t kFlatSpan = 504;
constexpr std::int32_t kPixelsPerTick = 2;
constexpr std::int32_t kHeadingSpace = 2;  // empty rows under a heading
constexpr std::int32_t kEntrySpace = 1;    // empty rows between two entries

std::string at(const Value& v, std::string_view what) {
    return "line " + std::to_string(v.line()) + ", column " + std::to_string(v.column()) + ": " + std::string(what);
}

// Every key is checked: an unknown key is an error ("description" and "_..." are notes for people).
bool keys_known(const Value& object, std::initializer_list<std::string_view> known, std::string& error) {
    for (const auto& [key, value] : object.members()) {
        bool found = key == "description" || key.rfind('_', 0) == 0;
        for (std::string_view k : known) {
            found = found || key == k;
        }
        if (!found) {
            error = at(value, "unknown key \"" + key + "\"");
            return false;
        }
    }
    return true;
}

bool text_of(const Value& object, std::string_view key, std::string& out, std::string& error) {
    const Value* v = object.find(key);
    if (v == nullptr) {
        return true;
    }
    if (!v->is_string()) {
        error = at(*v, "\"" + std::string(key) + "\" must be a string");
        return false;
    }
    out = v->string();
    return true;
}

bool integer_of(const Value& object, std::string_view key, std::int32_t lo, std::int32_t hi, std::int32_t& out,
                std::string& error) {
    const Value* v = object.find(key);
    if (v == nullptr) {
        return true;
    }
    if (!v->is_integer() || v->integer() < lo || v->integer() > hi) {
        error = at(*v, "\"" + std::string(key) + "\" must be an integer in " + std::to_string(lo) + ".." +
                           std::to_string(hi));
        return false;
    }
    out = static_cast<std::int32_t>(v->integer());
    return true;
}

bool entry_of(const Value& v, CreditsEntry& out, std::string& error) {
    if (v.is_string()) {
        out.name = v.string();
        return true;
    }
    if (!v.is_object()) {
        error = at(v, "an entry is a name or {\"name\", \"key\"}");
        return false;
    }
    if (!keys_known(v, {"name", "key"}, error) || !text_of(v, "name", out.name, error) ||
        !text_of(v, "key", out.key, error)) {
        return false;
    }
    if (out.name.empty() && out.key.empty()) {
        error = at(v, "an entry needs a \"name\" or a \"key\"");
        return false;
    }
    return true;
}

void replace_all(std::string& text, std::string_view from, std::string_view to) {
    for (std::size_t p = text.find(from); p != std::string::npos; p = text.find(from, p + to.size())) {
        text.replace(p, from.size(), to);
    }
}

}  // namespace

Result<CreditsRollFile> parse_credits_roll(std::string_view json_text) {
    using R = Result<CreditsRollFile>;
    const Result<Value> doc = json::parse(json_text);
    if (!doc) {
        return R::fail(doc.error());
    }
    const Value& root = doc.value();
    if (!root.is_object()) {
        return R::fail("the file must be an object");
    }
    CreditsRollFile out;
    std::string error;
    if (!keys_known(root, {"music", "length", "row_pitch", "section_gap", "music_hold", "music_fade", "sections", "logo"},
                    error) ||
        !integer_of(root, "music_hold", 0, 1 << 20, out.music_hold, error) ||
        !integer_of(root, "music_fade", 1, 3600, out.music_fade, error) ||
        !text_of(root, "music", out.music, error) || !integer_of(root, "length", 0, 1 << 20, out.length, error) ||
        !integer_of(root, "row_pitch", 8, 448, out.row_pitch, error) ||
        !integer_of(root, "section_gap", 0, 64, out.section_gap, error)) {
        return R::fail(error);
    }
    const Value* sections = root.find("sections");
    if (sections == nullptr || !sections->is_array() || sections->array().empty()) {
        return R::fail("\"sections\" must be a list of one section or more");
    }
    for (const Value& s : sections->array()) {
        if (!s.is_object()) {
            return R::fail(at(s, "a section must be an object"));
        }
        CreditsSection section;
        if (!keys_known(s, {"heading", "entries"}, error) || !text_of(s, "heading", section.heading, error)) {
            return R::fail(error);
        }
        if (const Value* entries = s.find("entries"); entries != nullptr) {
            if (!entries->is_array()) {
                return R::fail(at(*entries, "\"entries\" must be a list"));
            }
            for (const Value& e : entries->array()) {
                CreditsEntry entry;
                if (!entry_of(e, entry, error)) {
                    return R::fail(error);
                }
                section.entries.push_back(std::move(entry));
            }
        }
        if (section.heading.empty() && section.entries.empty()) {
            return R::fail(at(s, "a section needs a \"heading\" or \"entries\""));
        }
        out.sections.push_back(std::move(section));
    }
    if (const Value* logo = root.find("logo"); logo != nullptr) {
        if (!logo->is_array()) {
            return R::fail(at(*logo, "\"logo\" must be a list of lines"));
        }
        for (const Value& line : logo->array()) {
            if (!line.is_string()) {
                return R::fail(at(line, "a logo line must be a string"));
            }
            out.logo.push_back(line.string());
        }
    }
    return R::ok(std::move(out));
}

Result<CreditsRollFile> load_credits_roll(const std::filesystem::path& gamedata_dir,
                                          const std::filesystem::path& mods_dir, const std::string& relative,
                                          std::string* source) {
    std::string where;
    const Result<std::string> read = mods::read_data_text(gamedata_dir, mods_dir, relative, &where);
    if (source != nullptr) {
        *source = where;
    }
    if (!read) {
        return Result<CreditsRollFile>::fail(read.error());
    }
    Result<CreditsRollFile> parsed = parse_credits_roll(read.value());
    if (!parsed) {
        return Result<CreditsRollFile>::fail(where + ": " + parsed.error());
    }
    return parsed;
}

std::int32_t credits_rows_for_length(std::int32_t length, std::int32_t pitch) {
    if (pitch <= 0 || length * kPixelsPerTick <= kFlatSpan) {
        return 0;
    }
    return (length * kPixelsPerTick - kFlatSpan) / pitch;
}

CreditsRollRows layout_credits_roll(const CreditsRollFile& file, const CreditsTranslate& translate,
                                    std::string_view version) {
    auto text = [&](const std::string& key) {
        std::string t = translate(key);
        replace_all(t, "{version}", version);
        return t;
    };
    auto add_lines = [](std::vector<std::string>& rows, const std::string& t) {
        std::size_t from = 0;
        for (std::size_t nl = t.find('\n'); nl != std::string::npos; nl = t.find('\n', from)) {
            rows.push_back(t.substr(from, nl - from));
            from = nl + 1;
        }
        rows.push_back(t.substr(from));
    };
    auto blank = [](std::vector<std::string>& rows, std::int32_t n) { rows.insert(rows.end(), n, std::string()); };

    std::vector<std::vector<std::string>> blocks;
    for (const CreditsSection& s : file.sections) {
        std::vector<std::string> rows;
        if (!s.heading.empty()) {
            add_lines(rows, text(s.heading));
            if (!s.entries.empty()) {
                blank(rows, kHeadingSpace);
            }
        }
        for (std::size_t i = 0; i < s.entries.size(); ++i) {
            const CreditsEntry& e = s.entries[i];
            if (i > 0) {
                blank(rows, kEntrySpace);
            }
            if (!e.name.empty()) {
                std::string name = e.name;
                replace_all(name, "{version}", version);
                add_lines(rows, name);
            }
            if (!e.key.empty()) {
                add_lines(rows, text(e.key));
            }
        }
        blocks.push_back(std::move(rows));
    }

    // The gaps between sections take the rows the music's length has over the text, spread evenly.
    std::int32_t content = 0;
    for (const auto& b : blocks) {
        content += static_cast<std::int32_t>(b.size());
    }
    const std::int32_t gaps = static_cast<std::int32_t>(blocks.size()) - 1;
    content += gaps * file.section_gap;
    std::int32_t extra = 0;
    if (file.length > 0 && gaps > 0) {
        // The roll counts one row past its last line.
        const std::int32_t want = credits_rows_for_length(file.length, file.row_pitch) - 1;
        extra = want > content ? want - content : 0;
    }

    CreditsRollRows out;
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        out.rows.insert(out.rows.end(), blocks[i].begin(), blocks[i].end());
        if (static_cast<std::int32_t>(i) < gaps) {
            const std::int32_t k = static_cast<std::int32_t>(i);
            const std::int32_t share = extra / gaps + (k < extra % gaps ? 1 : 0);
            blank(out.rows, file.section_gap + share);
        }
    }
    const std::int32_t rows = static_cast<std::int32_t>(out.rows.size()) + 1;
    out.length = file.length > 0 ? file.length : (rows * file.row_pitch + kFlatSpan) / kPixelsPerTick;
    return out;
}

}  // namespace sh::screens
