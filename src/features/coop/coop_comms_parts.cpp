// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/coop/coop_comms_parts.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sh::features::coop {

// ---- the voice activation gate ------------------------------------------------------------------------------------

float VoiceGate::level_db(std::span<const std::int16_t> samples) {
    if (samples.empty()) return -96.0f;
    double sum = 0.0;
    for (const std::int16_t s : samples) sum += static_cast<double>(s) * static_cast<double>(s);
    const double rms = std::sqrt(sum / static_cast<double>(samples.size())) / 32768.0;
    return rms <= 1.6e-5 ? -96.0f : static_cast<float>(20.0 * std::log10(rms));
}

bool VoiceGate::frame(std::span<const std::int16_t> samples) {
    if (level_db(samples) >= threshold_db_) {
        left_ = hold_frames_ + 1;
    } else if (left_ > 0) {
        --left_;
    }
    return left_ > 0;
}

// ---- the jitter buffer --------------------------------------------------------------------------------------------

namespace {

// How far `a` is after `b` on the 16-bit sequence's circle (negative: before).
int ahead(std::uint16_t a, std::uint16_t b) { return static_cast<std::int16_t>(static_cast<std::uint16_t>(a - b)); }

}  // namespace

void JitterBuffer::push(std::uint16_t sequence, std::vector<std::uint8_t> bytes, bool last) {
    if (playing_ && ahead(sequence, next_) < 0) {
        ++late_;
        return;
    }
    const std::uint16_t origin = playing_ ? next_ : packets_.empty() ? sequence : packets_.front().sequence;
    auto at = packets_.begin();
    while (at != packets_.end() && ahead(at->sequence, origin) < ahead(sequence, origin)) ++at;
    if (at != packets_.end() && at->sequence == sequence) return;  // a copy
    packets_.insert(at, Packet{sequence, std::move(bytes), last});
    while (static_cast<int>(packets_.size()) > kMaxFrames) {
        packets_.erase(packets_.begin());
        ++dropped_;
        if (playing_) next_ = packets_.front().sequence;
    }
    if (!playing_) {
        const bool run_ends = std::any_of(packets_.begin(), packets_.end(), [](const Packet& p) { return p.last; });
        if (static_cast<int>(packets_.size()) >= kStartFrames || run_ends) {
            playing_ = true;
            next_ = packets_.front().sequence;
            losses_ = 0;
        }
    }
}

JitterBuffer::Out JitterBuffer::pop(bool may_conceal) {
    Out out;
    if (!playing_) return out;
    if (!packets_.empty() && packets_.front().sequence == next_) {
        Packet p = std::move(packets_.front());
        packets_.erase(packets_.begin());
        ++next_;
        losses_ = 0;
        if (p.last) {
            playing_ = false;
            // What is still buffered belongs to the next run, which starts on its own terms.
            if (static_cast<int>(packets_.size()) >= kStartFrames) {
                playing_ = true;
                next_ = packets_.front().sequence;
            }
        }
        if (!p.bytes.empty()) {
            out.kind = Kind::Packet;
            out.bytes = std::move(p.bytes);
        }
        return out;
    }
    if (!may_conceal) return out;
    if (packets_.empty() && ++losses_ > kMaxLosses) {
        playing_ = false;
        return out;
    }
    // A gap wider than the buffer is not filled frame by frame: the run goes on from what arrived.
    if (!packets_.empty() && ahead(packets_.front().sequence, next_) > kMaxFrames) {
        next_ = packets_.front().sequence;
    } else {
        ++next_;
    }
    out.kind = Kind::Lost;
    return out;
}

void JitterBuffer::reset() {
    packets_.clear();
    playing_ = false;
    losses_ = 0;
}

// ---- the rate change ----------------------------------------------------------------------------------------------

void Resampler::run(std::span<const std::int16_t> in, std::vector<std::int16_t>& out) {
    const auto n = static_cast<std::int64_t>(in.size());
    if (n == 0 || from_ <= 0 || to_ <= 0) return;
    // Place 0 is the sample before this chunk (last_), place j is in[j - 1].
    while (phase_ / to_ < n) {
        const std::int64_t i = phase_ / to_;
        const std::int64_t frac = phase_ % to_;
        const std::int32_t a = i == 0 ? last_ : in[static_cast<std::size_t>(i - 1)];
        const std::int32_t b = in[static_cast<std::size_t>(i)];
        out.push_back(static_cast<std::int16_t>(a + (b - a) * frac / to_));
        phase_ += from_;
    }
    phase_ -= n * to_;
    last_ = in.back();
}

// ---- chat text ----------------------------------------------------------------------------------------------------

namespace {

// The next character of `s` from `i`: its code point and length, or length 0 for a byte that starts none.
std::uint32_t next_code_point(std::string_view s, std::size_t i, std::size_t& length) {
    const auto c = static_cast<unsigned char>(s[i]);
    length = 0;
    int extra = 0;
    std::uint32_t cp = 0;
    std::uint32_t least = 0;
    if (c < 0x80) {
        length = 1;
        return c;
    } else if ((c & 0xE0) == 0xC0) {
        extra = 1, cp = c & 0x1Fu, least = 0x80;
    } else if ((c & 0xF0) == 0xE0) {
        extra = 2, cp = c & 0x0Fu, least = 0x800;
    } else if ((c & 0xF8) == 0xF0) {
        extra = 3, cp = c & 0x07u, least = 0x10000;
    } else {
        return 0;
    }
    if (i + static_cast<std::size_t>(extra) >= s.size()) return 0;
    for (int k = 1; k <= extra; ++k) {
        const auto d = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
        if ((d & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (d & 0x3Fu);
    }
    if (cp < least || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    length = static_cast<std::size_t>(extra) + 1;
    return cp;
}

bool control_character(std::uint32_t cp) {
    return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0x061C || cp == 0x200E || cp == 0x200F ||
           (cp >= 0x2028 && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0xFEFF ||
           (cp >= 0xFFF9 && cp <= 0xFFFB);
}

}  // namespace

std::string clean_chat_text(std::string_view text, std::size_t max_bytes) {
    std::string out;
    bool space = false;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t length = 0;
        const std::uint32_t cp = next_code_point(text, i, length);
        if (length == 0) {
            ++i;
            continue;
        }
        const std::string_view piece = text.substr(i, length);
        i += length;
        if (cp == ' ' || cp == '\t' || cp == 0x3000) {
            space = !out.empty();
            continue;
        }
        if (control_character(cp)) continue;
        const std::size_t need = piece.size() + (space ? 1 : 0);
        if (out.size() + need > max_bytes) break;
        if (space) out += ' ';
        space = false;
        out += piece;
    }
    return out;
}

void erase_last_character(std::string& text) {
    while (!text.empty()) {
        const auto c = static_cast<unsigned char>(text.back());
        text.pop_back();
        if ((c & 0xC0) != 0x80) break;
    }
}

namespace {

std::size_t next_boundary(const std::string& s, std::size_t at) {
    if (at >= s.size()) return s.size();
    ++at;
    while (at < s.size() && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) ++at;
    return at;
}

std::size_t previous_boundary(const std::string& s, std::size_t at) {
    if (at == 0) return 0;
    --at;
    while (at > 0 && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) --at;
    return at;
}

}  // namespace

std::string ChatEdit::selection() const {
    const std::size_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
    return text_.substr(a, b - a);
}

void ChatEdit::clear() {
    text_.clear();
    caret_ = anchor_ = 0;
}

void ChatEdit::erase_selection() {
    const std::size_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
    text_.erase(a, b - a);
    caret_ = anchor_ = a;
}

void ChatEdit::insert(std::string_view typed) {
    erase_selection();
    std::string piece;
    for (std::size_t i = 0; i < typed.size();) {
        std::size_t length = 0;
        const std::uint32_t cp = next_code_point(typed, i, length);
        if (length == 0) {
            ++i;
            continue;
        }
        const std::string_view one = typed.substr(i, length);
        i += length;
        if (cp == '\n' || cp == '\r' || cp == '\t') {
            if ((piece.empty() || piece.back() != ' ') && text_.size() + piece.size() < max_) piece += ' ';
            continue;
        }
        if (control_character(cp)) continue;
        if (text_.size() + piece.size() + one.size() > max_) break;
        piece += one;
    }
    text_.insert(caret_, piece);
    caret_ = anchor_ = caret_ + piece.size();
}

std::size_t ChatEdit::step(std::size_t at, int dir, bool by_word) const {
    const auto space = [this](std::size_t i) { return text_[i] == ' '; };
    if (dir < 0) {
        if (!by_word) return previous_boundary(text_, at);
        while (at > 0 && space(at - 1)) --at;
        while (at > 0 && !space(at - 1)) at = previous_boundary(text_, at);
        return at;
    }
    if (!by_word) return next_boundary(text_, at);
    while (at < text_.size() && !space(at)) at = next_boundary(text_, at);
    while (at < text_.size() && space(at)) ++at;
    return at;
}

void ChatEdit::erase_back(bool by_word) {
    if (!has_selection()) caret_ = step(caret_, -1, by_word);
    erase_selection();
}

void ChatEdit::erase_forward(bool by_word) {
    if (!has_selection()) caret_ = step(caret_, 1, by_word);
    erase_selection();
}

void ChatEdit::move(int dir, bool by_word, bool select) {
    if (!select && has_selection() && !by_word) {
        // An arrow on a selection lands at its end that way.
        caret_ = anchor_ = dir < 0 ? std::min(caret_, anchor_) : std::max(caret_, anchor_);
        return;
    }
    caret_ = step(caret_, dir, by_word);
    if (!select) anchor_ = caret_;
}

void ChatEdit::home(bool select) {
    caret_ = 0;
    if (!select) anchor_ = caret_;
}

void ChatEdit::end(bool select) {
    caret_ = text_.size();
    if (!select) anchor_ = caret_;
}

void ChatEdit::select_all() {
    anchor_ = 0;
    caret_ = text_.size();
}

// ---- the partners' voice volumes ----------------------------------------------------------------------------------

std::map<std::string, VoicePrefs> parse_voice_prefs(std::string_view text) {
    std::map<std::string, VoicePrefs> prefs;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string line(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t a = line.find(' ');
        const std::size_t b = a == std::string::npos ? std::string::npos : line.find(' ', a + 1);
        if (b == std::string::npos || b + 1 >= line.size()) continue;
        char* stop = nullptr;
        const long volume = std::strtol(line.c_str(), &stop, 10);
        if (stop != line.c_str() + a) continue;
        const std::string muted = line.substr(a + 1, b - a - 1);
        if (muted != "0" && muted != "1") continue;
        VoicePrefs p;
        p.volume = static_cast<int>(std::clamp<long>(volume, 0, kMaxVoiceVolume));
        p.muted = muted == "1";
        prefs[line.substr(b + 1)] = p;
    }
    return prefs;
}

std::string format_voice_prefs(const std::map<std::string, VoicePrefs>& prefs) {
    std::string out;
    for (const auto& [name, p] : prefs) {
        if (name.empty() || name.find('\n') != std::string::npos) continue;
        out += std::to_string(std::clamp(p.volume, 0, kMaxVoiceVolume)) + (p.muted ? " 1 " : " 0 ") + name + "\n";
    }
    return out;
}

}  // namespace sh::features::coop
