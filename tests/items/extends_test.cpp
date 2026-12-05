// SPDX-License-Identifier: GPL-3.0-or-later
//
// "extends" in a mod's items/<Name>.json and weapons/<Name>.json: the file is laid on the thing it names. Keys
// replace, objects merge by key, a weapon's attacks by their input, arrays of objects element by element, the
// "description" (documentation) is the file's own; a missing thing or a circle leaves the file out with a warning.

#include "framework/sh_test.h"

#include "engine/ids/ids.h"
#include "engine/items/item_library.h"
#include "framework/mod_fixture.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;
using sh::items::ItemLibrary;
using sh::items::WeaponAttack;

namespace {

fs::path repo_gamedata() { return fs::path(SH_PROJECT_ROOT) / "gamedata"; }

struct Scratch {
    fs::path root;
    explicit Scratch(const char* name) : root(fs::path(SH_PROJECT_ROOT) / ".tmp" / "extends_test" / name) {
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void write(const fs::path& relative, std::string_view text) const {
        fs::create_directories(root / relative.parent_path());
        std::ofstream(root / relative, std::ios::binary) << text;
        sh::test::mod_file_written(root / relative);
    }
    void mod() const { write("mods/arms/mod.json", R"({"id": "arms", "version": "1.0.0", "gameplay": true})"); }
};

// Numbers of these tests' own: the game's numbering is global, and the things here must not take numbers other
// tests expect.
const sh::items::Numbering& local_numbers() {
    static int next_item = 240, next_weapon = 140;
    static const sh::items::Numbering numbering{
        [](std::string_view id, std::string_view group) {
            return sh::ids::is_base(id) ? ItemLibrary::default_numbering().item(id, group) : next_item++;
        },
        [](std::string_view id, std::string_view cls) {
            return sh::ids::is_base(id) ? ItemLibrary::default_numbering().weapon(id, cls) : next_weapon++;
        }};
    return numbering;
}

sh::Result<ItemLibrary> load(const fs::path& mods, std::vector<std::string>& warnings) {
    return ItemLibrary::load(repo_gamedata(), mods, warnings, nullptr, &local_numbers());
}

bool has_warning(const std::vector<std::string>& warnings, std::string_view part) {
    for (const std::string& w : warnings) {
        if (w.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

// A gun built on the handgun: only what differs is written; everything else is the handgun's.
SH_TEST(extends_lays_a_weapon_on_its_base) {
    Scratch dir("weapon");
    dir.mod();
    dir.write("mods/arms/items/Pistol.json", R"({"extends": "Handgun", "description": "A better pistol."})");
    dir.write("mods/arms/weapons/Pistol.json", R"({"extends": "Handgun", "item": "Pistol", "reload_on_raise": false,
        "muzzle_light": {"intensity": 9.0},
        "attacks": [{"input": "tap", "power": 115, "spread_q12": 40}],
        "rig": {"clips": [{"speed_q12": 1}, {"speed_q12": 2}], "sounds": {"reload": "handgun_empty"}}})");
    std::vector<std::string> warnings;
    const auto loaded = load(dir.root / "mods", warnings);
    SH_CHECK(loaded);
    const ItemLibrary& lib = loaded.value();
    const sh::items::WeaponDef* base = lib.find_weapon("Handgun");
    const sh::items::WeaponDef* gun = lib.find_weapon("arms:Pistol");
    SH_CHECK(base != nullptr && gun != nullptr);
    // its own keys
    SH_CHECK(gun->item == "arms:Pistol" && !gun->reload_on_raise);
    SH_CHECK(gun->muzzle_light && gun->muzzle_light->intensity == 9.0f);
    SH_CHECK(gun->muzzle_light->range == base->muzzle_light->range);  // the rest of the object is the handgun's
    // the barrel's end is the handgun's
    SH_CHECK(base->muzzle && gun->muzzle && gun->muzzle == base->muzzle);
    // the tap row merged with the handgun's tap row, the other rows the handgun's
    const WeaponAttack* tap = gun->attack(WeaponAttack::Input::Tap);
    SH_CHECK(tap != nullptr && tap->power == 115 && tap->spread_q12() == 40);
    SH_CHECK(tap->reach_q12 == base->attack(WeaponAttack::Input::Tap)->reach_q12);
    SH_CHECK(gun->attacks.size() == base->attacks.size());
    SH_CHECK(gun->attack(WeaponAttack::Input::Hold)->power == base->attack(WeaponAttack::Input::Hold)->power);
    // the rig: clips element by element (only the first two speeds), the sounds key by key
    SH_CHECK(gun->rig.clips.size() == base->rig.clips.size());
    SH_CHECK(gun->rig.clips[0].speed_q12 == 1 && gun->rig.clips[1].speed_q12 == 2);
    SH_CHECK(gun->rig.clips[0].status.anim == base->rig.clips[0].status.anim);
    SH_CHECK(gun->rig.clips[2].speed_q12 == base->rig.clips[2].speed_q12);
    SH_CHECK(gun->rig.anim_file == base->rig.anim_file && gun->rig.keyframes.size() == base->rig.keyframes.size());
    SH_CHECK(gun->rig.reload_sound == "handgun_empty" && gun->rig.attack_sound == base->rig.attack_sound);
    SH_CHECK(gun->cls == "gun" && gun->clip == base->clip && gun->ammo == base->ammo);
    // the item: the handgun's inventory rules, its own description
    const sh::items::ItemDef* item = lib.find_item("arms:Pistol");
    const sh::items::ItemDef* handgun = lib.find_item("Handgun");
    SH_CHECK(item != nullptr && handgun != nullptr && item->group == handgun->group);
    SH_CHECK(item->inventory == handgun->inventory);
    SH_CHECK(lib.held_as_gun(item->number));
    SH_CHECK(!has_warning(warnings, "extends"));
}

// A file may extend another mod file that comes later; a chain resolves.
SH_TEST(extends_chain_resolves) {
    Scratch dir("chain");
    dir.mod();
    dir.write("mods/arms/items/Alpha.json", R"({"extends": "Zulu"})");
    dir.write("mods/arms/items/Zulu.json", R"({"extends": "HealthDrink", "description": "Z."})");
    std::vector<std::string> warnings;
    const auto loaded = load(dir.root / "mods", warnings);
    SH_CHECK(loaded);
    const sh::items::ItemDef* alpha = loaded.value().find_item("arms:Alpha");
    const sh::items::ItemDef* drink = loaded.value().find_item("HealthDrink");
    SH_CHECK(alpha != nullptr && drink != nullptr);
    SH_CHECK(alpha->group == drink->group && alpha->inventory == drink->inventory);
    SH_CHECK(!has_warning(warnings, "extends"));
}

// A thing that does not exist, or a circle, leaves the file out with a warning that says why.
SH_TEST(extends_missing_and_circle) {
    Scratch dir("bad");
    dir.mod();
    dir.write("mods/arms/items/Lost.json", R"({"extends": "NoSuchThing"})");
    dir.write("mods/arms/items/Ping.json", R"({"extends": "Pong"})");
    dir.write("mods/arms/items/Pong.json", R"({"extends": "arms:Ping"})");
    dir.write("mods/arms/items/Self.json", R"({"extends": "Self"})");
    std::vector<std::string> warnings;
    const auto loaded = load(dir.root / "mods", warnings);
    SH_CHECK(loaded);
    SH_CHECK(loaded.value().find_item("arms:Lost") == nullptr);
    SH_CHECK(loaded.value().find_item("arms:Ping") == nullptr && loaded.value().find_item("arms:Pong") == nullptr);
    SH_CHECK(loaded.value().find_item("arms:Self") == nullptr);
    SH_CHECK(has_warning(warnings, "there is no item silenthill:NoSuchThing"));
    SH_CHECK(has_warning(warnings, "goes round in a circle: arms:Ping -> arms:Pong -> arms:Ping"));
    SH_CHECK(has_warning(warnings, "goes round in a circle: arms:Self -> arms:Self"));
}

// A file that changes a thing of the game (its own name) cannot extend: the key is ignored with a warning, and
// without "extends" nothing changes.
SH_TEST(extends_not_on_a_patch) {
    Scratch dir("patch");
    dir.mod();
    dir.write("mods/arms/weapons/Handgun.json", R"({"extends": "Shotgun", "clip": 9})");
    std::vector<std::string> warnings;
    const auto loaded = load(dir.root / "mods", warnings);
    SH_CHECK(loaded);
    const sh::items::WeaponDef* gun = loaded.value().find_weapon("Handgun");
    SH_CHECK(gun != nullptr && gun->clip == 9 && gun->rig.anim_file == "ANIM/HB_WEP4.ANM");
    SH_CHECK(has_warning(warnings, "\"extends\" ignored"));
}
