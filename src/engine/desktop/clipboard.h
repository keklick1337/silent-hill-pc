// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The system clipboard as text. What goes there is always valid UTF-8 without control characters: one bad byte (a
// name cut in the middle of a letter, a terminal colour in a log line) makes other programs show the whole text as
// another encoding or refuse it.

#pragma once

#include <string>
#include <string_view>

namespace sh::desktop {

// The text without its bad bytes and control characters; a tab and a line's end stay, "\r\n" becomes "\n".
std::string clean_clipboard_text(std::string_view text);

// False with a line in the log when the system did not take it. An empty text leaves the clipboard as it is.
bool clipboard_put(std::string_view text);

std::string clipboard_get();

}  // namespace sh::desktop
