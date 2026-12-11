// SPDX-License-Identifier: GPL-3.0-or-later
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
// The on-screen keyboard: its layouts from keyboard.json, the cursor, the keys, and a Text row typed with the pad.

#include <fstream>
#include <sstream>

#include "engine/menu/menu_model.h"
#include "engine/menu/screen_keyboard.h"
#include "framework/sh_test.h"

using namespace sh::menu;

namespace {

constexpr const char* kJson = R"({
  "layouts": {
    "abc": { "label": "ABC", "rows": [["a", "b", "c"], ["d", "e"]] },
    "num": { "label": "123", "rows": [["1", "2"]], "shifted": [["!", "@"]] }
  },
  "languages": { "default": ["abc", "num"], "xx": ["num"] }
})";

KeyboardInput keys(void (*set)(KeyboardInput&)) {
    KeyboardInput k;
    set(k);
    return k;
}

}  // namespace

SH_TEST(keyboard_layouts_follow_the_language) {
    const auto all = parse_keyboards(kJson, "en");
    SH_CHECK(all && all.value().size() == 2 && all.value()[0].id == "abc" && all.value()[1].label == "123");
    const auto own = parse_keyboards(kJson, "xx");
    SH_CHECK(own && own.value().size() == 1 && own.value()[0].id == "num");
    SH_CHECK(!parse_keyboards(R"({"layouts": {}, "languages": {"default": ["nope"]}})", "en"));
    SH_CHECK(!parse_keyboards(R"({"layouts": {"a": {"rows": [["x"]], "shifted": [["X", "Y"]]}},
                                   "languages": {"default": ["a"]}})",
                              "en"));
    SH_CHECK(keyboard_upper("abz\xC3\xA9\xD1\x8F\xD1\x91\xC5\x82") == "ABZ\xC3\x89\xD0\xAF\xD0\x81\xC5\x81");
}

SH_TEST(keyboard_cursor_keys_and_actions) {
    ScreenKeyboard kb(parse_keyboards(kJson, "en").value());
    // Two rows of letters and the action row.
    SH_CHECK(kb.keys().size() == 3 && kb.keys()[2].size() == 5);
    KeyboardResult r = kb.update(keys([](KeyboardInput& k) { k.press = true; }));
    SH_CHECK(r.typed == "a" && r.changed);
    kb.update(keys([](KeyboardInput& k) { k.left = true; }));  // wraps to the row's end
    SH_CHECK(kb.column() == 2);
    kb.update(keys([](KeyboardInput& k) { k.down = true; }));  // "c" over a shorter row: its last key
    SH_CHECK(kb.row() == 1 && kb.column() == 1);
    kb.update(keys([](KeyboardInput& k) { k.shift = true; }));
    r = kb.update(keys([](KeyboardInput& k) { k.press = true; }));
    SH_CHECK(r.typed == "E" && kb.shifted());
    r = kb.update(keys([](KeyboardInput& k) {
        k.erase = true;
        k.space = true;
    }));
    SH_CHECK(r.erase == 1 && r.typed == " ");
    // The next layout: its own Shift row; the cursor stays inside it.
    kb.update(keys([](KeyboardInput& k) { k.layout = true; }));
    SH_CHECK(kb.layout().id == "num" && kb.row() == 1 && kb.keys()[0][0] == "!");
    // The action row: Done keeps the line.
    kb.place(1, 4);
    r = kb.update(keys([](KeyboardInput& k) { k.press = true; }));
    SH_CHECK(r.accept);
    SH_CHECK(kb.update(keys([](KeyboardInput& k) { k.cancel = true; })).cancel);
}

SH_TEST(keyboard_types_a_text_row_from_the_pad) {
    Registry reg;
    std::string kept;
    MenuDef m;
    m.id = "say";
    m.title = "t";
    m.rows.push_back(RowDef{.kind = RowKind::Text, .id = "line", .label = "Say", .max_length = 2});
    m.rows.back().get = [] { return Value{std::string()}; };
    m.rows.back().set = [&kept](const Value& v) { kept = as_string(v); };
    reg.define(m);
    Controller c(reg);
    c.set_keyboard_layouts(parse_keyboards(kJson, "en").value());
    c.open("say");
    // A keyboard and a mouse type as before: no on-screen keyboard.
    MenuInput confirm;
    confirm.confirm = true;
    c.update(confirm);
    SH_CHECK(c.editing() && c.keyboard() == nullptr);
    MenuInput esc;
    esc.cancel = true;
    c.update(esc);
    SH_CHECK(!c.editing());
    // The pad opens it; A types, the row's max_length holds, Start keeps the line.
    MenuInput pad = confirm;
    pad.pad = true;
    c.update(pad);
    SH_CHECK(c.editing() && c.keyboard() != nullptr);
    c.update(pad);
    c.update(pad);
    c.update(pad);
    SH_CHECK(c.editing_line() == "aa");
    MenuInput start;
    start.pad = true;
    start.key_accept = true;
    c.update(start);
    SH_CHECK(!c.editing() && c.keyboard() == nullptr && kept == "aa");
    // B drops it.
    c.update(pad);
    c.update(pad);
    MenuInput b;
    b.pad = true;
    b.cancel = true;
    c.update(b);
    SH_CHECK(!c.editing() && kept == "aa");
}

SH_TEST(keyboard_json_of_the_game_parses_for_every_language) {
    std::ifstream in(std::string(SH_PROJECT_ROOT) + "/gamedata/menus/keyboard.json");
    std::stringstream text;
    text << in.rdbuf();
    for (const char* lang : {"en", "ru", "de", "fr", "es", "it", "pt", "pl", "tr", "ja", "ko", "zh", "zh-Hant", "ar"}) {
        const auto layouts = parse_keyboards(text.str(), lang);
        SH_CHECK(layouts && !layouts.value().empty());
    }
    SH_CHECK(parse_keyboards(text.str(), "ru").value()[0].id == "cyrillic");
}
