// SPDX-License-Identifier: GPL-3.0-or-later
//
// A session kept over a break (src/features/coop/coop_reconnect.h) and the partners' name marks stacked over their
// heads (coop_marks.h).
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "features/coop/coop_marks.h"
#include "features/coop/coop_reconnect.h"
#include "framework/sh_test.h"

namespace coop = sh::features::coop;
namespace fs = std::filesystem;

namespace {

fs::path fresh_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

coop::Seat sample_seat() {
    coop::Seat s;
    s.player_id = "0123456789abcdef0123456789abcdef";
    s.lobby = "l-4f2a";
    s.code = "ABCDEFGH";
    s.seat = "00112233445566778899aabbccddeeff";
    s.character = "Cybil";
    s.ready = true;
    s.until_s = 1000;
    return s;
}

}  // namespace

SH_TEST(coop_host_silence_counts_down_to_the_end) {
    // Heard lately: nothing to say.
    coop::HostSilence s = coop::host_silence(1999, 2000, 20000);
    SH_CHECK(!s.lost && !s.over);
    // Silent for 2 s: lost, 18 whole seconds left (counted up, so the screen never shows 0 while it still waits).
    s = coop::host_silence(2000, 2000, 20000);
    SH_CHECK(s.lost && !s.over && s.seconds_left == 18);
    s = coop::host_silence(18001, 2000, 20000);
    SH_CHECK(s.lost && !s.over && s.seconds_left == 2);
    s = coop::host_silence(19999, 2000, 20000);
    SH_CHECK(s.seconds_left == 1);
    s = coop::host_silence(20000, 2000, 20000);
    SH_CHECK(s.lost && s.over);
}

SH_TEST(coop_seat_file_round_trips_and_expires) {
    const fs::path dir = fresh_dir("sh_tests_coop_seat");
    const coop::Seat seat = sample_seat();
    SH_CHECK(coop::parse_seat(coop::seat_text(seat)) == seat);
    SH_CHECK(coop::write_seat(dir, seat));
    const fs::path path = coop::seat_path(dir, seat.player_id);
    SH_CHECK(fs::is_regular_file(path));
    // Another player's id finds nothing (two games beside one folder keep two files).
    SH_CHECK(!coop::take_seat(dir, "ffffffffffffffffffffffffffffffff", 999));
    SH_CHECK(fs::is_regular_file(path));
    // Taken while good: the same seat, and the file is gone (a join that fails is not tried at the next start).
    const std::optional<coop::Seat> taken = coop::take_seat(dir, seat.player_id, 1000);
    SH_CHECK(taken && *taken == seat);
    SH_CHECK(!fs::exists(path));
    // Past its time: nothing, and the file is gone too.
    SH_CHECK(coop::write_seat(dir, seat));
    std::string why;
    SH_CHECK(!coop::take_seat(dir, seat.player_id, 1001, &why));
    SH_CHECK(why == "stale");
    SH_CHECK(!fs::exists(path));
    // A clean leave deletes it.
    SH_CHECK(coop::write_seat(dir, seat));
    coop::clear_seat(dir, seat.player_id);
    SH_CHECK(!fs::exists(path));
    // A damaged file is no seat.
    {
        std::ofstream(path) << "{\"player_id\": \"" << seat.player_id << "\", \"until\": ";
    }
    why.clear();
    SH_CHECK(!coop::take_seat(dir, seat.player_id, 0, &why));
    SH_CHECK(why == "unreadable");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

SH_TEST(coop_seat_needs_somewhere_to_join_and_a_plain_id) {
    coop::Seat direct = sample_seat();
    direct.lobby = "direct";
    direct.seat.clear();
    SH_CHECK(!coop::parse_seat(coop::seat_text(direct)));  // a direct join without the host's address
    direct.address = "192.168.1.20:37017";
    SH_CHECK(coop::parse_seat(coop::seat_text(direct)) == direct);
    // The player id names the file: nothing but hex digits, so it never reaches outside the folder.
    SH_CHECK(coop::seat_path("/x", "../../etc").empty());
    SH_CHECK(coop::seat_path("/x", "").empty());
    coop::Seat odd = sample_seat();
    odd.player_id = "a/b";
    SH_CHECK(!coop::write_seat(fs::temp_directory_path(), odd));
}

SH_TEST(coop_marks_stack_only_while_they_overlap) {
    // Three partners in one spot: the first keeps its place, the others stand above it in the players' order.
    std::vector<coop::MarkLabel> marks = {
        {3, 100.f, 50.f, 40.f, 10.f}, {1, 100.f, 50.f, 30.f, 10.f}, {2, 101.f, 51.f, 50.f, 10.f}};
    coop::stack_marks(marks, 2.f);
    SH_CHECK(marks[0].player == 1 && marks[0].top == 50.f);
    SH_CHECK(marks[1].player == 2 && marks[1].top == 38.f);
    SH_CHECK(marks[2].player == 3 && marks[2].top == 26.f);
    // Apart on the screen: nobody moves.
    std::vector<coop::MarkLabel> apart = {{1, 100.f, 50.f, 30.f, 10.f}, {2, 200.f, 50.f, 30.f, 10.f}};
    coop::stack_marks(apart, 2.f);
    SH_CHECK(apart[0].top == 50.f && apart[1].top == 50.f);
    // A label moved above one may meet a third already higher up: it goes above that one as well.
    std::vector<coop::MarkLabel> chain = {
        {1, 100.f, 50.f, 30.f, 10.f}, {2, 140.f, 39.f, 60.f, 10.f}, {3, 100.f, 50.f, 30.f, 10.f}};
    coop::stack_marks(chain, 1.f);
    SH_CHECK(chain[0].top == 50.f && chain[1].top == 39.f);
    SH_CHECK(chain[2].top == 28.f);
    // The order follows the players, not the order they came in: the same layout every frame.
    std::vector<coop::MarkLabel> again = {
        {2, 101.f, 51.f, 50.f, 10.f}, {3, 100.f, 50.f, 40.f, 10.f}, {1, 100.f, 50.f, 30.f, 10.f}};
    coop::stack_marks(again, 2.f);
    SH_CHECK(again[0].player == 1 && again[1].player == 2 && again[2].player == 3);
    SH_CHECK(again[2].top == 26.f);
}
