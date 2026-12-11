// SPDX-License-Identifier: GPL-3.0-or-later
//
// The master server's refusals as the player reads them (src/features/coop/coop_master_refusal.h).
#include "features/coop/coop_master_refusal.h"
#include "framework/sh_test.h"

namespace coop = sh::features::coop;

SH_TEST(coop_master_refusal_texts) {
    // The per-address connection limit has a text of its own, not a lost connection.
    coop::MasterRefusal r = coop::master_refusal("too_many_connections", "too_many_connections: too many", -1, 0);
    SH_CHECK(r.key == std::string("ui.coop.error.too_many_connections"));
    SH_CHECK(r.detail == std::string());
    r = coop::master_refusal("rate_limited", "", -1, 30);
    SH_CHECK(r.key == std::string("ui.coop.error.busy"));
    SH_CHECK(r.detail == std::string("30"));
    r = coop::master_refusal("rate_limited", "", -1, 0);
    SH_CHECK(r.detail == std::string("1"));
    r = coop::master_refusal("locked", "", 0, 3601);
    SH_CHECK(r.key == std::string("ui.coop.error.locked"));
    SH_CHECK(r.detail == std::string("61"));
    r = coop::master_refusal("not_found", "", 7, 0);
    SH_CHECK(r.key == std::string("ui.coop.error.not_found"));
    SH_CHECK(r.detail == std::string("7"));
    SH_CHECK(coop::master_refusal("full", "", -1, 0).key == std::string("ui.coop.error.full"));
    r = coop::master_refusal("disconnected", "no connection", -1, 0);
    SH_CHECK(r.key == std::string("ui.coop.error.master_unreachable"));
    SH_CHECK(r.detail == std::string("no connection"));
    r = coop::master_refusal("something_new", "something_new: what", -1, 0);
    SH_CHECK(r.key == std::string("ui.coop.error.master"));
    SH_CHECK(r.detail == std::string("something_new: what"));
}
