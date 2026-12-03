/* A mod's own map events (maps/<map>/mod_events.json, formats/convert/mapdata/mapdata.h read_mod_events): the
 * words of the file become the event data's fields, a broken entry names its field. */
#include "formats/convert/mapdata/mapdata.h"
#include "framework/sh_test.h"

#include <string>
#include <vector>

namespace {

namespace md = sh::convert::mapdata;

md::ModEvent one(const std::string& entry, std::string* error = nullptr) {
    std::vector<std::string> warnings;
    const auto read = md::read_mod_events("{\"events\": [" + entry + "]}", warnings);
    if (error != nullptr) {
        *error = read ? std::string() : read.error();
    }
    return read && read.value().size() == 1 ? read.value()[0] : md::ModEvent{};
}

bool refused(const std::string& entry, const std::string& part) {
    std::string error;
    one(entry, &error);
    return error.find(part) != std::string::npos;
}

}  // namespace

SH_TEST(mod_events_item_event_at_a_map_point) {
    std::string error;
    const md::ModEvent e = one(R"({"id": "mod:gate", "point": 14, "shape": "facing_segment", "trigger": "item",
        "item": 7, "required_flag": 300, "forbidden_flag": 301, "once": true, "handler": "GateOpen"})", &error);
    SH_CHECK(error.empty());
    SH_CHECK(e.id == "mod:gate");
    SH_CHECK(e.handler == "GateOpen");
    SH_CHECK(!e.own_point && e.point_index == 14);
    SH_CHECK(e.record.triggerType == 3 && e.record.activationType == 3);
    SH_CHECK(e.record.requiredItemId == 7);
    SH_CHECK(e.record.requiredFlag == 300 && e.record.completeFlag == 301);
    SH_CHECK(e.record.sysState == 10 && e.record.transitionFlags == 1);
}

SH_TEST(mod_events_point_of_its_own) {
    const md::ModEvent box = one(R"({"id": "mod:walk", "x": -1.5, "z": 2, "shape": "box", "trigger": "walk_in",
        "half_x_q2": 4, "half_z_q2": 8})");
    SH_CHECK(box.own_point);
    SH_CHECK(box.point.positionX == -6144 && box.point.positionZ == 8192);
    SH_CHECK(box.point.triggerParam0 == 4 && box.point.triggerParam1 == 8);
    SH_CHECK(box.record.triggerType == 1 && box.record.activationType == 0);
    SH_CHECK(box.record.transitionFlags == 0 && box.handler.empty());

    const md::ModEvent look = one(R"({"id": "mod:look", "x": 0, "z": 0, "shape": "facing_point", "trigger": "action"})");
    SH_CHECK(look.own_point && look.record.triggerType == 2 && look.record.activationType == 2);
}

SH_TEST(mod_events_refused_entries) {
    SH_CHECK(refused(R"({"point": 1, "shape": "box", "trigger": "action"})", "missing \"id\""));
    SH_CHECK(refused(R"({"id": "event_3", "point": 1, "shape": "box", "trigger": "action"})", "events[0].id"));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "circle", "trigger": "action"})", "events[0].shape"));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "box", "trigger": "item"})", "missing \"item\""));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "box", "trigger": "action", "item": 3})", "events[0].item"));
    SH_CHECK(refused(R"({"id": "m:a", "shape": "box", "trigger": "action"})", "either \"point\""));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "x": 0, "z": 0, "shape": "box", "trigger": "action"})",
                     "either \"point\""));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "box", "trigger": "action", "half_x_q2": 2})",
                     "events[0].half_x_q2"));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "box", "trigger": "action", "once": true})",
                     "forbidden_flag"));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "box", "trigger": "action", "handler": "a.b"})",
                     "events[0].handler"));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "always", "trigger": "action"})", "walk_in"));
    SH_CHECK(refused(R"({"id": "m:a", "point": 1, "shape": "box", "trigger": "action", "required_flag": "no:such"})",
                     "unknown event flag"));
    std::string error;
    one(R"({"id": "m:a", "point": 1, "shape": "box", "trigger": "action"},
           {"id": "m:a", "point": 2, "shape": "box", "trigger": "action"})",
        &error);
    SH_CHECK(error.find("a second event") != std::string::npos);
}
