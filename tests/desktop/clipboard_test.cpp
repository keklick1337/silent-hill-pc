// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/desktop/clipboard.h"

#include "framework/sh_test.h"

using sh::desktop::clean_clipboard_text;

SH_TEST(clipboard_text_is_clean) {
    SH_CHECK(clean_clipboard_text("{ x = -215010, z = 1 } -- -52.4927 m") == "{ x = -215010, z = 1 } -- -52.4927 m");
    SH_CHECK(clean_clipboard_text("\xD0\x94\xD0\xB0 90\xC2\xB0") == "\xD0\x94\xD0\xB0 90\xC2\xB0");
    SH_CHECK(clean_clipboard_text("a\r\n\tb\n") == "a\n\tb\n");
    // half a letter, a lone continuation byte, a zero, a terminal's colour
    SH_CHECK(clean_clipboard_text("ab\xD0") == "ab");
    SH_CHECK(clean_clipboard_text("\x94z\xD0 q") == "z q");
    SH_CHECK(clean_clipboard_text(std::string_view("a\0b", 3)) == "ab");
    SH_CHECK(clean_clipboard_text("\x1B[1;31mred\x1B[0m") == "red");
    SH_CHECK(clean_clipboard_text("\x1B[").empty());
}
