// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/menu/screen_keyboard.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "formats/common/json.h"

namespace sh::menu {

namespace {

using sh::json::Value;

// The action row under every layout.
const std::vector<std::string>& action_row() {
    static const std::vector<std::string> row = {"@shift", "@layout", "@space", "@erase", "@done"};
    return row;
}

Result<std::vector<std::vector<std::string>>> rows_of(const Value& v, const std::string& where) {
    std::vector<std::vector<std::string>> out;
    if (!v.is_array()) return Result<std::vector<std::vector<std::string>>>::fail(where + " is not a list of rows");
    for (const Value& r : v.array()) {
        if (!r.is_array()) return Result<std::vector<std::vector<std::string>>>::fail(where + ": a row is not a list");
        std::vector<std::string> keys;
        for (const Value& k : r.array()) {
            if (!k.is_string() || k.string().empty()) {
                return Result<std::vector<std::vector<std::string>>>::fail(where + ": a key is not a text");
            }
            keys.push_back(k.string());
        }
        if (!keys.empty()) out.push_back(std::move(keys));
    }
    if (out.empty()) return Result<std::vector<std::vector<std::string>>>::fail(where + " has no keys");
    return Result<std::vector<std::vector<std::string>>>::ok(std::move(out));
}

// One UTF-8 character at `i` as a code point; `i` moves past it. Bytes that are no character stand for themselves.
std::uint32_t next_code(std::string_view s, std::size_t& i) {
    const auto b = [&](std::size_t k) { return static_cast<std::uint32_t>(static_cast<unsigned char>(s[k])); };
    const std::uint32_t c = b(i);
    std::size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    if (i + len > s.size()) len = 1;
    std::uint32_t code = len == 1 ? c : len == 2 ? c & 0x1F : len == 3 ? c & 0x0F : c & 0x07;
    for (std::size_t k = 1; k < len; ++k) code = (code << 6) | (b(i + k) & 0x3F);
    i += len;
    return code;
}

void put_code(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

std::uint32_t upper_code(std::uint32_t c) {
    if (c >= 'a' && c <= 'z') return c - 0x20;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 0x20;  // Latin-1
    // Latin Extended-A pairs: the lower case is odd in most runs, even in two.
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) return (c & 1) != 0 ? c - 1 : c;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) == 0 ? c - 1 : c;
    if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) return c - 0x20;  // Greek
    if (c >= 0x430 && c <= 0x44F) return c - 0x20;                // Cyrillic
    if (c >= 0x450 && c <= 0x45F) return c - 0x50;
    return c;
}

}  // namespace

std::string keyboard_upper(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) put_code(out, upper_code(next_code(text, i)));
    return out;
}

Result<std::vector<KeyboardLayout>> parse_keyboards(std::string_view json, std::string_view language) {
    using Out = Result<std::vector<KeyboardLayout>>;
    const Result<Value> parsed = sh::json::parse(json);
    if (!parsed) return Out::fail(parsed.error());
    const Value& root = parsed.value();
    const Value* layouts = root.find("layouts");
    const Value* languages = root.find("languages");
    if (layouts == nullptr || !layouts->is_object()) return Out::fail("\"layouts\" is not an object of layouts");
    if (languages == nullptr || !languages->is_object()) return Out::fail("\"languages\" is not an object");
    const Value* order = languages->find(language);
    if (order == nullptr) order = languages->find("default");
    if (order == nullptr || !order->is_array()) return Out::fail("no layouts for \"" + std::string(language) + "\"");
    std::vector<KeyboardLayout> out;
    for (const Value& name : order->array()) {
        if (!name.is_string()) return Out::fail("a language lists a layout that is not a name");
        const Value* l = layouts->find(name.string());
        if (l == nullptr || !l->is_object()) return Out::fail("no layout \"" + name.string() + "\"");
        KeyboardLayout k;
        k.id = name.string();
        const Value* label = l->find("label");
        k.label = label != nullptr && label->is_string() ? label->string() : k.id;
        const Value* rows = l->find("rows");
        if (rows == nullptr) return Out::fail("layout \"" + k.id + "\" has no \"rows\"");
        Result<std::vector<std::vector<std::string>>> keys = rows_of(*rows, "layout \"" + k.id + "\"");
        if (!keys) return Out::fail(keys.error());
        k.rows = std::move(keys.value());
        if (const Value* shifted = l->find("shifted")) {
            Result<std::vector<std::vector<std::string>>> upper = rows_of(*shifted, "layout \"" + k.id + "\" shifted");
            if (!upper) return Out::fail(upper.error());
            k.shifted = std::move(upper.value());
            bool same = k.shifted.size() == k.rows.size();
            for (std::size_t r = 0; same && r < k.rows.size(); ++r) same = k.shifted[r].size() == k.rows[r].size();
            if (!same) return Out::fail("layout \"" + k.id + "\": \"shifted\" has other rows than \"rows\"");
        }
        out.push_back(std::move(k));
    }
    if (out.empty()) return Out::fail("no layouts for \"" + std::string(language) + "\"");
    return Out::ok(std::move(out));
}

ScreenKeyboard::ScreenKeyboard(std::vector<KeyboardLayout> layouts) : layouts_(std::move(layouts)) {
    if (layouts_.empty()) layouts_.push_back(KeyboardLayout{"none", "", {{"?"}}, {}});
}

KeyAction ScreenKeyboard::action_of(const std::string& key) {
    if (key == "@shift") return KeyAction::Shift;
    if (key == "@layout") return KeyAction::Layout;
    if (key == "@space") return KeyAction::Space;
    if (key == "@erase") return KeyAction::Erase;
    if (key == "@done") return KeyAction::Done;
    return KeyAction::Type;
}

std::vector<std::vector<std::string>> ScreenKeyboard::keys() const {
    const KeyboardLayout& l = layouts_[layout_];
    std::vector<std::vector<std::string>> out;
    if (!shift_) {
        out = l.rows;
    } else if (!l.shifted.empty()) {
        out = l.shifted;
    } else {
        for (const std::vector<std::string>& r : l.rows) {
            std::vector<std::string> up;
            for (const std::string& k : r) up.push_back(keyboard_upper(k));
            out.push_back(std::move(up));
        }
    }
    out.push_back(action_row());
    return out;
}

void ScreenKeyboard::place(int row, int column) {
    const std::vector<std::vector<std::string>> k = keys();
    row_ = std::clamp(row, 0, static_cast<int>(k.size()) - 1);
    column_ = std::clamp(column, 0, static_cast<int>(k[static_cast<std::size_t>(row_)].size()) - 1);
}

void ScreenKeyboard::move(int dx, int dy) {
    const std::vector<std::vector<std::string>> k = keys();
    const int rows = static_cast<int>(k.size());
    if (dy != 0) {
        // Up and down keep the place across the row: rows of other lengths meet at the same share of the width.
        const double share = (column_ + 0.5) / static_cast<double>(k[static_cast<std::size_t>(row_)].size());
        row_ = ((row_ + dy) % rows + rows) % rows;
        const int n = static_cast<int>(k[static_cast<std::size_t>(row_)].size());
        column_ = std::clamp(static_cast<int>(std::floor(share * n)), 0, n - 1);
    }
    if (dx != 0) {
        const int n = static_cast<int>(k[static_cast<std::size_t>(row_)].size());
        column_ = ((column_ + dx) % n + n) % n;
    }
}

KeyboardResult ScreenKeyboard::update(const KeyboardInput& in) {
    KeyboardResult out;
    if (in.cancel) {
        out.cancel = out.changed = true;
        return out;
    }
    if (in.accept) {
        out.accept = out.changed = true;
        return out;
    }
    const auto switch_layout = [&] {
        if (layouts_.size() < 2) return;
        layout_ = (layout_ + 1) % layouts_.size();
        place(row_, column_);
        out.changed = true;
    };
    const auto switch_shift = [&] {
        shift_ = !shift_;
        out.changed = true;
    };
    if (in.up || in.down || in.left || in.right) {
        move((in.right ? 1 : 0) - (in.left ? 1 : 0), (in.down ? 1 : 0) - (in.up ? 1 : 0));
        out.changed = true;
    }
    if (in.shift) switch_shift();
    if (in.layout) switch_layout();
    if (in.erase) {
        ++out.erase;
        out.changed = true;
    }
    if (in.space) {
        out.typed += ' ';
        out.changed = true;
    }
    if (in.press) {
        const std::vector<std::vector<std::string>> k = keys();
        const std::string& key = k[static_cast<std::size_t>(row_)][static_cast<std::size_t>(column_)];
        switch (action_of(key)) {
            case KeyAction::Type:
                out.typed += key;
                break;
            case KeyAction::Shift:
                switch_shift();
                break;
            case KeyAction::Layout:
                switch_layout();
                break;
            case KeyAction::Space:
                out.typed += ' ';
                break;
            case KeyAction::Erase:
                ++out.erase;
                break;
            case KeyAction::Done:
                out.accept = true;
                break;
            case KeyAction::None:
                break;
        }
        out.changed = true;
    }
    return out;
}

}  // namespace sh::menu
