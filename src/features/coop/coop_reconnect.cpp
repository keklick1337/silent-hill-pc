// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/coop/coop_reconnect.h"

#include <fstream>
#include <sstream>
#include <system_error>

#include "formats/common/json.h"

namespace sh::features::coop {

namespace json = sh::json;

HostSilence host_silence(std::uint64_t silent_ms, int silent_after_ms, int wait_ms) {
    HostSilence s;
    if (silent_ms < static_cast<std::uint64_t>(silent_after_ms)) return s;
    s.lost = true;
    if (silent_ms >= static_cast<std::uint64_t>(wait_ms)) {
        s.over = true;
        return s;
    }
    s.seconds_left = static_cast<int>((static_cast<std::uint64_t>(wait_ms) - silent_ms + 999) / 1000);
    return s;
}

namespace {

bool hex_id(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (const char c : id) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

std::string text_of(const json::Value& v, const char* key) {
    const json::Value* m = v.find(key);
    return m != nullptr && m->is_string() ? m->string() : std::string();
}

}  // namespace

std::string seat_text(const Seat& seat) {
    json::Value v = json::Value::empty_object();
    v.set("player_id", json::Value::from_string(seat.player_id));
    v.set("address", json::Value::from_string(seat.address));
    v.set("lobby", json::Value::from_string(seat.lobby));
    v.set("code", json::Value::from_string(seat.code));
    v.set("seat", json::Value::from_string(seat.seat));
    v.set("password_key", json::Value::from_string(seat.password_key));
    v.set("password_verifier", json::Value::from_string(seat.password_verifier));
    v.set("character", json::Value::from_string(seat.character));
    v.set("ready", json::Value::from_bool(seat.ready));
    v.set("until", json::Value::from_integer(seat.until_s));
    return json::write(v);
}

std::optional<Seat> parse_seat(const std::string& text) {
    const Result<json::Value> doc = json::parse(text);
    if (!doc || !doc.value().is_object()) return std::nullopt;
    const json::Value& v = doc.value();
    Seat s;
    s.player_id = text_of(v, "player_id");
    s.address = text_of(v, "address");
    s.lobby = text_of(v, "lobby");
    s.code = text_of(v, "code");
    s.seat = text_of(v, "seat");
    s.password_key = text_of(v, "password_key");
    s.password_verifier = text_of(v, "password_verifier");
    s.character = text_of(v, "character");
    if (const json::Value* r = v.find("ready"); r != nullptr && r->is_bool()) s.ready = r->boolean();
    const json::Value* until = v.find("until");
    if (until == nullptr || !until->is_integer() || !hex_id(s.player_id)) return std::nullopt;
    s.until_s = until->integer();
    // Something to join: a master's lobby, or a host's address.
    if (s.lobby.empty() || (s.lobby == "direct" && s.address.empty())) return std::nullopt;
    return s;
}

std::filesystem::path seat_path(const std::filesystem::path& dir, const std::string& player_id) {
    if (!hex_id(player_id)) return {};
    return dir / ("seat-" + player_id + ".json");
}

bool write_seat(const std::filesystem::path& dir, const Seat& seat) {
    const std::filesystem::path path = seat_path(dir, seat.player_id);
    if (path.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path temp = path;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << seat_text(seat);
        if (!out.good()) return false;
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) std::filesystem::remove(temp, ec);
    return !ec;
}

std::optional<Seat> take_seat(const std::filesystem::path& dir, const std::string& player_id, std::int64_t now_s,
                              std::string* why) {
    const std::filesystem::path path = seat_path(dir, player_id);
    if (path.empty()) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    in.close();
    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::optional<Seat> seat = parse_seat(text.str());
    if (!seat || seat->player_id != player_id) {
        if (why != nullptr) *why = "unreadable";
        return std::nullopt;
    }
    if (seat->until_s < now_s) {
        if (why != nullptr) *why = "stale";
        return std::nullopt;
    }
    return seat;
}

void clear_seat(const std::filesystem::path& dir, const std::string& player_id) {
    const std::filesystem::path path = seat_path(dir, player_id);
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

}  // namespace sh::features::coop
