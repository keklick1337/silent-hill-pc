// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parts of a session's voice and text chat that need neither the network, the sound device nor the game
// (docs/coop/api.md, section 4): the voice activation gate, the jitter buffer of one speaker, the rate change
// to the mixer's rate, the cleaning of a chat line, and the file of the partners' voice volumes. coop_voice.cpp and
// coop_chat.cpp put them to work; tests/coop/comms_test.cpp checks them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sh::features::coop {

// Voice activation: a frame whose level reaches the threshold opens the gate, and it stays open `hold_frames` after
// the last such frame, so the quiet ends of words are sent too.
class VoiceGate {
public:
    void set(float threshold_db, int hold_frames) {
        threshold_db_ = threshold_db;
        hold_frames_ = hold_frames;
    }
    // One frame of samples: true when it is to be sent.
    bool frame(std::span<const std::int16_t> samples);
    bool open() const { return left_ > 0; }
    void close() { left_ = 0; }

    // The frame's RMS level in dB of full scale; -96 for silence.
    static float level_db(std::span<const std::int16_t> samples);

private:
    float threshold_db_ = -40.0f;
    int hold_frames_ = 20;
    int left_ = 0;
};

// The packets of one speaker on their way to the decoder: in the order of the speaker's sequence, played out a few
// frames after the first of a run arrives, so a packet late by less than that is still in time. A packet missing
// when its turn comes is a loss the decoder conceals; a run ends with its last packet or after a few losses in a row.
class JitterBuffer {
public:
    static constexpr int kStartFrames = 3;  // frames buffered before a run plays (60 ms)
    static constexpr int kMaxFrames = 12;   // more than this waiting: the oldest are dropped (a stall caught up)
    static constexpr int kMaxLosses = 5;    // losses in a row with nothing buffered before the run ends

    enum class Kind { None, Packet, Lost };
    struct Out {
        Kind kind = Kind::None;
        std::vector<std::uint8_t> bytes;
    };

    void push(std::uint16_t sequence, std::vector<std::uint8_t> bytes, bool last);
    // The next 20 ms: a packet to decode, a loss to conceal, or nothing (no run plays). Without `may_conceal` a packet
    // that has not come yet is waited for (nothing, and its turn stays), so it is not thrown away when it comes.
    Out pop(bool may_conceal = true);
    // After pop() gave a loss: the packet that follows the lost one, when it is already here. The encoder puts a
    // coarse copy of the frame before into each packet, so the decoder restores the lost frame from it.
    const std::vector<std::uint8_t>* recovery() const {
        const bool here = !packets_.empty() && packets_.front().sequence == next_ && !packets_.front().bytes.empty();
        return here ? &packets_.front().bytes : nullptr;
    }
    void reset();

    bool playing() const { return playing_; }
    int queued() const { return static_cast<int>(packets_.size()); }
    std::uint64_t late() const { return late_; }        // came after their turn
    std::uint64_t dropped() const { return dropped_; }  // dropped to catch up

private:
    struct Packet {
        std::uint16_t sequence = 0;
        std::vector<std::uint8_t> bytes;
        bool last = false;
    };
    std::vector<Packet> packets_;  // in order of sequence, from next_
    bool playing_ = false;
    bool ending_ = false;  // the run's last packet arrived
    std::uint16_t next_ = 0;
    int losses_ = 0;
    std::uint64_t late_ = 0, dropped_ = 0;
};

// Mono samples at `from` Hz to `to` Hz by linear interpolation, the position carried from one call to the next so
// frames join without a click.
class Resampler {
public:
    Resampler(int from, int to) : from_(from), to_(to) {}
    void run(std::span<const std::int16_t> in, std::vector<std::int16_t>& out);

private:
    int from_, to_;
    std::int64_t phase_ = 0;  // the next output's place after `last_`, in units of 1/to_ of an input sample
    std::int16_t last_ = 0;
};

// A chat line as it may be sent or drawn: well-formed UTF-8 (other bytes dropped), no control characters (C0, DEL,
// C1, and the bidirectional overrides and isolates that would turn the rest of the screen round), runs of spaces
// made one and none at the ends, at most `max_bytes` cut between characters.
std::string clean_chat_text(std::string_view text, std::size_t max_bytes);
// Takes the last character (not byte) off a line being typed.
void erase_last_character(std::string& text);

// The chat's line being typed, edited as a text field: a caret and a selection (from `anchor` to `caret`, byte
// offsets on character boundaries), moves by character or by word, typing and pasting over the selection. What is
// typed or pasted loses its control characters (a line break or a tab becomes a space) and stops at `max_bytes`.
class ChatEdit {
public:
    explicit ChatEdit(std::size_t max_bytes) : max_(max_bytes) {}

    const std::string& text() const { return text_; }
    std::size_t caret() const { return caret_; }
    std::size_t anchor() const { return anchor_; }
    bool has_selection() const { return caret_ != anchor_; }
    std::string selection() const;

    void clear();
    void insert(std::string_view typed);
    // Backspace and Delete: the selection, else the character (by_word: the word) before or after the caret.
    void erase_back(bool by_word);
    void erase_forward(bool by_word);
    // Left (-1) or Right (+1) by a character or a word; `select` moves the caret alone, keeping the anchor.
    void move(int dir, bool by_word, bool select);
    void home(bool select);
    void end(bool select);
    void select_all();

private:
    std::size_t step(std::size_t at, int dir, bool by_word) const;
    void erase_selection();

    std::size_t max_;
    std::string text_;
    std::size_t caret_ = 0, anchor_ = 0;
};

// How loud each partner's voice plays here, by his player name, kept for the next sessions: lines of
// "<percent> <muted 0|1> <name>". A line that does not read is left out.
struct VoicePrefs {
    int volume = 100;  // percent, 0..200
    bool muted = false;
    bool operator==(const VoicePrefs&) const = default;
};
inline constexpr int kMaxVoiceVolume = 200;
std::map<std::string, VoicePrefs> parse_voice_prefs(std::string_view text);
std::string format_voice_prefs(const std::map<std::string, VoicePrefs>& prefs);

}  // namespace sh::features::coop
