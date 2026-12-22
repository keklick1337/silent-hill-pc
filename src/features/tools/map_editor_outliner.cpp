// The Scene panel's outliner: the mod's things under the mod's rooms and their kinds, the author's own groups, and
// per thing whether it is drawn (eye) and whether a click in the picture takes it (lock). The groups, eyes and locks
// are the author's editor data: <mod>/.editor/outliner.json, by map (a hidden folder, never read by the game).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "features/tools/editor_style.h"
#include "features/tools/map_editor_internal.h"
#include "formats/common/json.h"

extern "C" const char* ShGameData_Path(void);

namespace sh::tools::mapedit {

namespace fs = std::filesystem;

namespace {

struct Group {
    std::string name;
    std::vector<std::string> keys;
};

struct Outliner {
    fs::path root;  // the mod's folder and the map the data below is of
    std::string map;
    std::set<std::string> hidden, locked;
    std::vector<Group> groups;
    int current = -1;  // the group last clicked: F2 renames it
    // Things renamed since the last save (before, after): the file keeps the names the saved map has, and an undone
    // rename finds its thing again by the name before.
    std::vector<std::pair<std::string, std::string>> renames;
    // A group's name being edited in its row, or a thing's (renaming_key).
    int renaming = -1;
    std::string renaming_key;
    char name[64] = {};
    bool focus = false;
};
Outliner s_out;

constexpr const char* kPayload = "SH_OUTLINER_KEYS";
constexpr const char* kGroupPayload = "SH_OUTLINER_GROUP";

fs::path data_path(const fs::path& root) { return root / ".editor" / "outliner.json"; }

json::Value read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return json::Value::empty_object();
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Result<json::Value> parsed = json::parse(text);
    return parsed && parsed.value().is_object() ? std::move(parsed.value()) : json::Value::empty_object();
}

std::vector<std::string> strings(const json::Value* list) {
    std::vector<std::string> out;
    if (list == nullptr || !list->is_array()) return out;
    for (const json::Value& v : list->array())
        if (v.is_string()) out.push_back(v.string());
    return out;
}

json::Value string_list(const auto& keys) {
    json::Value out = json::Value::empty_array();
    for (const std::string& k : keys) out.array_mut().push_back(json::Value::from_string(k));
    return out;
}

// The data of the chosen mod and map, read when either changes.
Outliner& outliner() {
    const State& s = state();
    if (s_out.root == s.mod_root && s_out.map == s.map) return s_out;
    s_out = {};
    s_out.root = s.mod_root;
    s_out.map = s.map;
    if (s.mod_root.empty() || s.map.empty()) return s_out;
    const json::Value root = read_file(data_path(s.mod_root));
    const json::Value* maps = root.find("maps");
    const json::Value* here = maps != nullptr && maps->is_object() ? maps->find(s.map) : nullptr;
    if (here == nullptr || !here->is_object()) return s_out;
    for (const std::string& k : strings(here->find("hidden"))) s_out.hidden.insert(k);
    for (const std::string& k : strings(here->find("locked"))) s_out.locked.insert(k);
    if (const json::Value* groups = here->find("groups"); groups != nullptr && groups->is_array())
        for (const json::Value& g : groups->array()) {
            const json::Value* name = g.find("name");
            if (name == nullptr || !name->is_string()) continue;
            s_out.groups.push_back({name->string(), strings(g.find("things"))});
        }
    return s_out;
}

// The name a key has in the saved map.
std::string saved_key(std::string key) {
    for (auto r = s_out.renames.rbegin(); r != s_out.renames.rend(); ++r)
        if (r->second == key) key = r->first;
    return key;
}

json::Value saved_list(const auto& keys) {
    std::vector<std::string> out;
    for (const std::string& k : keys) out.push_back(saved_key(k));
    return string_list(out);
}

// The key a thing of the outliner has in the document now: an undone rename gives it its name before.
std::string live_key(std::string key) {
    if (doc() == nullptr || doc()->find(key) != nullptr) return key;
    for (auto r = s_out.renames.rbegin(); r != s_out.renames.rend(); ++r)
        if (r->second == key && doc()->find(r->first) != nullptr) return r->first;
    return key;
}

void write_data() {
    const Outliner& o = s_out;
    if (o.root.empty() || o.map.empty()) return;
    const fs::path path = data_path(o.root);
    json::Value root = read_file(path);
    root.set("description",
             json::Value::from_string("The map editor's outliner of this mod, by map: the author's groups of things, "
                                      "the things not drawn in the editor (hidden) and those a click in the picture "
                                      "does not take (locked). Editor data only: the game never reads it."));
    if (root.find("maps") == nullptr || !root.find("maps")->is_object()) root.set("maps", json::Value::empty_object());
    json::Value here = json::Value::empty_object();
    json::Value groups = json::Value::empty_array();
    for (const Group& g : o.groups) {
        json::Value v = json::Value::empty_object();
        v.set("name", json::Value::from_string(g.name));
        v.set("things", saved_list(g.keys));
        groups.array_mut().push_back(std::move(v));
    }
    here.set("groups", std::move(groups));
    here.set("hidden", saved_list(o.hidden));
    here.set("locked", saved_list(o.locked));
    root.find_mut("maps")->set(o.map, std::move(here));
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << me::write_pretty(root);
    if (!out) state().status = "cannot write " + path.string();
}

// A name without the mod's own prefix ("cybil_story:room_1" in cybil_story reads "room_1").
std::string shown_name(const std::string& id) {
    const std::string& mod = state().mod_id;
    if (!mod.empty() && id.size() > mod.size() + 1 && id.starts_with(mod) && id[mod.size()] == ':')
        return id.substr(mod.size() + 1);
    return id;
}

int group_of(const std::string& key) {
    const Outliner& o = outliner();
    for (std::size_t i = 0; i < o.groups.size(); ++i)
        for (const std::string& k : o.groups[i].keys)
            if (k == key || live_key(k) == key) return static_cast<int>(i);
    return -1;
}

void ungroup(const std::vector<std::string>& keys) {
    for (Group& g : outliner().groups)
        std::erase_if(g.keys,
                      [&](const std::string& k) { return std::find(keys.begin(), keys.end(), k) != keys.end(); });
}

void move_to_group(const std::vector<std::string>& keys, int group) {
    Outliner& o = outliner();
    ungroup(keys);
    if (group >= 0 && group < static_cast<int>(o.groups.size()))
        for (const std::string& k : keys) o.groups[static_cast<std::size_t>(group)].keys.push_back(k);
    write_data();
}

// The things of a group that the map still has.
std::vector<std::string> group_keys(const Group& g) {
    std::vector<std::string> out;
    for (const std::string& k : g.keys)
        if (const std::string at = live_key(k); doc() != nullptr && doc()->find(at) != nullptr) out.push_back(at);
    return out;
}

void start_rename_group(int index) {
    Outliner& o = outliner();
    o.renaming = index;
    o.renaming_key.clear();
    std::snprintf(o.name, sizeof(o.name), "%s", o.groups[static_cast<std::size_t>(index)].name.c_str());
    o.focus = true;
}

void start_rename_thing(const me::Item& it) {
    Outliner& o = outliner();
    o.renaming = -1;
    o.renaming_key = it.key;
    std::snprintf(o.name, sizeof(o.name), "%s", shown_name(it.id).c_str());
    o.focus = true;
}

bool renamable(const me::Item& it) {
    return it.kind == me::Kind::Model || it.kind == me::Kind::Room || it.kind == me::Kind::Weather ||
           it.kind == me::Kind::Floor || it.kind == me::Kind::Wall || it.kind == me::Kind::Camera;
}

// A selection made in the tree: its row is where the pointer is, so the tree neither scrolls nor opens for it.
void select_here(const std::vector<std::string>& keys) {
    select(keys);
    state().reveal.clear();
}

// In a narrow panel the names need the width: the eye and the lock are drawn on the row under the pointer only, and
// where they say something (hidden, locked). `usual`: this row has nothing to say.
bool icons_shown(bool usual = true) {
    if (!usual || ImGui::GetWindowWidth() >= style::px(240)) return true;
    const ImVec2 mouse = ImGui::GetMousePos(), row = ImGui::GetCursorScreenPos();
    return mouse.y >= row.y && mouse.y < row.y + ImGui::GetTextLineHeightWithSpacing() &&
           ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
}

// Where the eye and the lock of the row about to be drawn begin (screen x): a click there is theirs, not the row's.
float icons_left() {
    if (!icons_shown()) return ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    return ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - ImGui::GetTextLineHeight() * 2.0f -
           8.0f * ui_scale();
}

// A row's name that the eye and the lock cover is read whole on the pointer.
void tooltip_if_cut(const char* name, float text_x, float icons_x) {
    const char* end = std::strstr(name, "###");
    if (text_x + ImGui::CalcTextSize(name, end).x <= icons_x) return;
    if (ImGui::IsItemHovered() && ImGui::GetMousePos().x < icons_x)
        ImGui::SetTooltip("%.*s", static_cast<int>(end != nullptr ? end - name : std::strlen(name)), name);
}

bool row_clicked(float icons_x) {
    return ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && ImGui::GetMousePos().x < icons_x;
}

// What every row's right-click menu offers for its things; `named` is the thing the row renames (nullptr: none),
// `group` the author's group the row is (-1: not a group's row).
void row_menu(const std::vector<std::string>& keys, const me::Item* named, int group) {
    Outliner& o = outliner();
    if (named != nullptr && renamable(*named) && ImGui::MenuItem("Rename", "F2")) start_rename_thing(*named);
    if (group >= 0 && ImGui::MenuItem("Rename", "F2")) start_rename_group(group);
    if (ImGui::MenuItem("Select", nullptr, false, !keys.empty())) select_here(keys);
    const bool hidden = !keys.empty() && std::all_of(keys.begin(), keys.end(),
                                                     [&](const std::string& k) { return o.hidden.count(k) != 0; });
    const bool locked = !keys.empty() && std::all_of(keys.begin(), keys.end(),
                                                     [&](const std::string& k) { return o.locked.count(k) != 0; });
    if (ImGui::MenuItem(hidden ? "Show" : "Hide", nullptr, false, !keys.empty())) {
        for (const std::string& k : keys) hidden ? (void)o.hidden.erase(k) : (void)o.hidden.insert(k);
        write_data();
    }
    if (ImGui::MenuItem(locked ? "Unlock" : "Lock", nullptr, false, !keys.empty())) {
        for (const std::string& k : keys) locked ? (void)o.locked.erase(k) : (void)o.locked.insert(k);
        write_data();
    }
    if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, !keys.empty()))
        defer([keys] { (void)duplicate_keys(keys, {state().step, 0.0, 0.0}); });
    if (ImGui::MenuItem(group >= 0 ? "Delete its things" : "Delete", nullptr, false, !keys.empty()))
        defer([keys] { (void)remove_keys(keys); });
    if (ImGui::BeginMenu("Move to group", !keys.empty())) {
        for (std::size_t g = 0; g < o.groups.size(); ++g)
            if (static_cast<int>(g) != group &&
                ImGui::MenuItem((o.groups[g].name + "##to" + std::to_string(g)).c_str()))
                move_to_group(keys, static_cast<int>(g));
        if (ImGui::MenuItem("A new group")) {
            o.groups.push_back({"Group " + std::to_string(o.groups.size() + 1), {}});
            move_to_group(keys, static_cast<int>(o.groups.size()) - 1);
            start_rename_group(static_cast<int>(o.groups.size()) - 1);
        }
        ImGui::EndMenu();
    }
    const bool grouped = std::any_of(keys.begin(), keys.end(), [](const std::string& k) { return group_of(k) >= 0; });
    if (group < 0 && ImGui::MenuItem("Out of its group", nullptr, false, grouped)) move_to_group(keys, -1);
    if (group >= 0 && ImGui::MenuItem("Delete the group (its things stay)")) outliner_ungroup(o.groups[group].name);
}

// The name field of a row being renamed: true while it is shown.
bool rename_field(const std::string& key) {
    Outliner& o = outliner();
    if (o.renaming_key != key) return false;
    if (o.focus) ImGui::SetKeyboardFocusHere(), o.focus = false;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    const bool enter = ImGui::InputText("##thing_name", o.name, sizeof(o.name),
                                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if (enter || ImGui::IsItemDeactivated()) {
        const std::string wanted = o.name;
        o.renaming_key.clear();
        if (enter && !wanted.empty())
            defer([key, wanted] {
                const Result<std::string> done = rename_thing(key, wanted);
                tell(static_cast<bool>(done), done ? "renamed: " + done.value() : done.error());
            });
    }
    return true;
}

// --- icons ---

// A small picture of a kind in its own colour, drawn in a square of the row's height.
void kind_icon(ImDrawList* dl, ImVec2 at, float side, int kind) {
    const float u = side / 16.0f;
    const auto p = [&](float x, float y) { return ImVec2(at.x + x * u, at.y + y * u); };
    const float w = std::max(1.0f, 1.3f * u);
    switch (kind) {
        case static_cast<int>(me::Kind::Model): {  // a box
            const ImU32 c = IM_COL32(240, 160, 70, 255);
            dl->AddQuad(p(3, 6), p(9, 3), p(14, 5), p(8, 8), c, w);
            dl->AddLine(p(3, 6), p(3, 12), c, w);
            dl->AddLine(p(8, 8), p(8, 14), c, w);
            dl->AddLine(p(14, 5), p(14, 11), c, w);
            dl->AddLine(p(3, 12), p(8, 14), c, w);
            dl->AddLine(p(8, 14), p(14, 11), c, w);
            break;
        }
        case static_cast<int>(me::Kind::Floor): {  // a slab
            const ImU32 c = IM_COL32(110, 200, 110, 255);
            dl->AddQuadFilled(p(1, 9), p(7, 6), p(15, 8), p(9, 11), c);
            dl->AddQuadFilled(p(1, 9), p(9, 11), p(9, 13), p(1, 11), IM_COL32(70, 140, 70, 255));
            dl->AddQuadFilled(p(9, 11), p(15, 8), p(15, 10), p(9, 13), IM_COL32(90, 170, 90, 255));
            break;
        }
        case static_cast<int>(me::Kind::Wall): {  // a wall standing on a line
            const ImU32 c = IM_COL32(150, 170, 230, 255);
            dl->AddRectFilled(p(4, 2), p(12, 13), IM_COL32(150, 170, 230, 110));
            dl->AddRect(p(4, 2), p(12, 13), c, 0.0f, 0, w);
            dl->AddLine(p(1, 14), p(15, 14), c, w * 1.5f);
            break;
        }
        case static_cast<int>(me::Kind::Foliage): {  // a leaf
            const ImU32 c = IM_COL32(120, 220, 80, 255);
            dl->AddBezierQuadratic(p(3, 13), p(3, 3), p(13, 3), c, w);
            dl->AddBezierQuadratic(p(3, 13), p(13, 13), p(13, 3), c, w);
            dl->AddLine(p(2, 14), p(10, 6), c, w);
            break;
        }
        case static_cast<int>(me::Kind::Camera): {  // a camera
            const ImU32 c = IM_COL32(90, 210, 230, 255);
            dl->AddRectFilled(p(1, 5), p(10, 12), c, 1.5f * u);
            dl->AddTriangleFilled(p(10, 8.5f), p(15, 5), p(15, 12), c);
            dl->AddCircleFilled(p(4, 3.5f), 1.6f * u, c);
            dl->AddCircleFilled(p(7.5f, 3.5f), 1.6f * u, c);
            break;
        }
        case static_cast<int>(me::Kind::Room): {  // a room's outline with its door
            const ImU32 c = IM_COL32(235, 210, 90, 255);
            dl->AddLine(p(2, 2), p(14, 2), c, w);
            dl->AddLine(p(14, 2), p(14, 14), c, w);
            dl->AddLine(p(2, 2), p(2, 14), c, w);
            dl->AddLine(p(2, 14), p(6, 14), c, w);
            dl->AddLine(p(10, 14), p(14, 14), c, w);
            dl->AddLine(p(6, 14), p(9, 11), c, w);
            break;
        }
        case static_cast<int>(me::Kind::Hidden): {  // a crossed box: a piece of the game taken away
            const ImU32 c = IM_COL32(230, 90, 80, 255);
            dl->AddRect(p(3, 3), p(13, 13), c, 0.0f, 0, w);
            dl->AddLine(p(3, 3), p(13, 13), c, w);
            dl->AddLine(p(13, 3), p(3, 13), c, w);
            break;
        }
        case static_cast<int>(me::Kind::Event): {  // a star: something the action button answers
            const ImU32 c = IM_COL32(230, 110, 230, 255);
            ImVec2 star[10];
            for (int i = 0; i < 10; ++i) {
                const float a = -1.5707963f + static_cast<float>(i) * 0.6283185f;
                const float r = (i % 2 == 0 ? 7.0f : 3.0f) * u;
                star[i] = ImVec2(at.x + 8 * u + std::cos(a) * r, at.y + 8.5f * u + std::sin(a) * r);
            }
            dl->AddConcavePolyFilled(star, 10, c);
            break;
        }
        case static_cast<int>(me::Kind::Weather): {  // a cloud
            const ImU32 c = IM_COL32(170, 200, 240, 255);
            dl->AddCircleFilled(p(5, 9), 3.5f * u, c);
            dl->AddCircleFilled(p(9, 6.5f), 4.0f * u, c);
            dl->AddCircleFilled(p(12, 10), 3.0f * u, c);
            dl->AddRectFilled(p(5, 9), p(12, 12.5f), c);
            break;
        }
        default: {  // a group: a folder
            const ImU32 c = IM_COL32(200, 185, 150, 255);
            dl->AddRectFilled(p(1, 3), p(7, 6), c, 1.0f * u);
            dl->AddRectFilled(p(1, 5), p(15, 13), c, 1.0f * u);
            break;
        }
    }
}

constexpr int kGroupIcon = -1;

void icon(int kind) {
    const float side = ImGui::GetTextLineHeight();
    kind_icon(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), side, kind);
    ImGui::Dummy(ImVec2(side, side));
    ImGui::SameLine(0.0f, 4.0f * ui_scale());
}

// A node of the tree: its arrow, the picture of its kind and its name, cut where the eye and the lock begin.
bool node(const char* title, int kind, ImGuiTreeNodeFlags flags) {
    const char* id = std::strstr(title, "###");
    const float side = ImGui::GetTextLineHeight(),
                text = ImGui::GetCursorScreenPos().x + ImGui::GetTreeNodeToLabelSpacing();
    const float gap = side + style::px(4);
    const int spaces = static_cast<int>(std::ceil(gap / std::max(1.0f, ImGui::CalcTextSize(" ").x)));
    const std::string name = style::shortened(std::string(title, id != nullptr ? id : title + std::strlen(title)),
                                              std::max(20.0f, icons_left() - text - gap - style::px(4)));
    const float y = ImGui::GetCursorScreenPos().y;
    const bool open = ImGui::TreeNodeEx(
        (std::string(static_cast<std::size_t>(spaces), ' ') + name + (id != nullptr ? id : "")).c_str(),
        flags | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow);
    kind_icon(ImGui::GetWindowDrawList(), ImVec2(text, y), side, kind);
    return open;
}

// The eye and the lock at the right end of a row, for all of `keys` at once.
void eye_and_lock(const std::vector<std::string>& keys, const char* id) {
    Outliner& o = outliner();
    if (keys.empty()) return;
    const auto all = [&](const std::set<std::string>& set) {
        return std::all_of(keys.begin(), keys.end(), [&](const std::string& k) { return set.count(k) != 0; });
    };
    const bool hidden = all(o.hidden), locked = all(o.locked);
    const float side = ImGui::GetTextLineHeight();
    ImGui::SameLine();
    if (!icons_shown(!hidden && !locked)) {
        ImGui::NewLine();
        return;
    }
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float y = ImGui::GetCursorScreenPos().y;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    for (int which = 0; which < 2; ++which) {
        if (which == 1) ImGui::SameLine();
        const ImVec2 at(
            right - side * static_cast<float>(2 - which) - 4.0f * ui_scale() * static_cast<float>(1 - which), y);
        ImGui::SetCursorScreenPos(at);
        ImGui::InvisibleButton(which == 0 ? "eye" : "lock", ImVec2(side, side));
        const bool hover = ImGui::IsItemHovered();
        const bool on = which == 0 ? !hidden : locked;
        const bool usual = which == 0 ? on : !on;
        draw_icon(dl, at, side, which == 0 ? (on ? Icon::View : Icon::Hidden) : (on ? Icon::Lock : Icon::Unlock),
                  hover   ? style::kText
                  : usual ? style::kDisabled
                          : style::kWarning);
        if (hover)
            style::tooltip(
                which == 0 ? (on ? "Hide" : "Show") : (on ? "Unlock" : "Lock"), nullptr,
                which == 0
                    ? (on ? "It is drawn in the editor's view." : "It is hidden in the editor's view.")
                    : (on ? "Locked: a click in the picture passes through it." : "A click in the picture takes it."));
        if (ImGui::IsItemClicked()) {
            std::set<std::string>& set = which == 0 ? o.hidden : o.locked;
            const bool add = which == 0 ? !hidden : !locked;
            for (const std::string& k : keys) {
                if (add)
                    set.insert(k);
                else
                    set.erase(k);
            }
            write_data();
        }
    }
    ImGui::PopID();
}

// What a row drags: the selection when the row is in it, else the row alone.
void drag_source(const std::string& key) {
    if (!ImGui::BeginDragDropSource()) return;
    const State& s = state();
    const bool in = std::find(s.selection.begin(), s.selection.end(), key) != s.selection.end();
    std::string keys;
    for (const std::string& k : in ? s.selection : std::vector<std::string>{key})
        if (doc() != nullptr && doc()->find(k) != nullptr) keys += k + '\n';
    ImGui::SetDragDropPayload(kPayload, keys.data(), keys.size());
    ImGui::Text("%s",
                in && s.selection.size() > 1 ? (std::to_string(s.selection.size()) + " things").c_str() : key.c_str());
    ImGui::EndDragDropSource();
}

// Dropped things go into the group (-1: out of every group).
void drop_target(int group) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayload)) {
        std::vector<std::string> keys;
        const std::string text(static_cast<const char*>(p->Data), static_cast<std::size_t>(p->DataSize));
        std::size_t from = 0;
        for (std::size_t at = text.find('\n'); at != std::string::npos; from = at + 1, at = text.find('\n', from))
            keys.push_back(text.substr(from, at - from));
        move_to_group(keys, group);
        state().status = std::to_string(keys.size()) +
                         (group >= 0 ? " thing(s) put in the group" : " thing(s) taken out of their group");
    }
    ImGui::EndDragDropTarget();
}

constexpr const char* kKindTitles[] = {"Placed models", "Floors", "Walls",         "Foliage",
                                       "Camera zones",  "Rooms",  "Hidden pieces", "Events of the mod",
                                       "Weather zones"};

struct Rows {
    std::string keyed;    // the keys of the list chose this row
    std::string clicked;  // a row clicked (after the rows: the selection remakes nothing they read)
    std::vector<std::string> shown;
};

bool contains(const me::Item& room, const me::Vec3& at) {
    if (room.points.size() != 2) return false;
    const double x0 = std::min(room.points[0][0], room.points[1][0]),
                 x1 = std::max(room.points[0][0], room.points[1][0]);
    const double z0 = std::min(room.points[0][1], room.points[1][1]),
                 z1 = std::max(room.points[0][1], room.points[1][1]);
    return at[0] >= x0 && at[0] <= x1 && at[2] >= z0 && at[2] <= z1;
}

void thing_row(const me::Item& it, Rows& rows, int group) {
    State& s = state();
    const bool selected = std::find(s.selection.begin(), s.selection.end(), it.key) != s.selection.end();
    if (it.key == s.reveal) {
        // Brought into view only when it is not wholly in it, and once.
        const float top = ImGui::GetCursorScreenPos().y, bottom = top + ImGui::GetTextLineHeightWithSpacing();
        const ImDrawList* dl = ImGui::GetWindowDrawList();
        if (top < dl->GetClipRectMin().y || bottom > dl->GetClipRectMax().y) ImGui::SetScrollHereY(0.5f);
        s.reveal.clear();
    }
    ImGui::PushID(it.key.c_str());
    icon(static_cast<int>(it.kind));
    const bool hidden = item_hidden(it.key);
    if (hidden) ImGui::PushStyleColor(ImGuiCol_Text, style::kDisabled);
    const std::string label = it.kind == me::Kind::Hidden ? it.detail : shown_name(it.id);
    const float keep = icons_shown(!hidden && !item_locked(it.key))
                           ? ImGui::GetTextLineHeight() * 2.0f + 12.0f * ui_scale()
                           : style::px(2);
    if (rename_field(it.key)) {
        if (hidden) ImGui::PopStyleColor();
        rows.shown.push_back(it.key);
        ImGui::PopID();
        return;
    }
    const float wide = std::max(20.0f, ImGui::GetContentRegionAvail().x - keep);
    if (ImGui::Selectable((style::shortened(label, wide) + "###name").c_str(), selected,
                          ImGuiSelectableFlags_AllowOverlap, ImVec2(wide, 0)))
        rows.clicked = it.key, outliner().current = -1;
    tooltip_if_cut(label.c_str(), ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().x);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && renamable(it))
        start_rename_thing(it);
    if (hidden) ImGui::PopStyleColor();
    drag_source(it.key);
    if (ImGui::BeginPopupContextItem("row")) {
        row_menu(selected ? s.selection : std::vector<std::string>{it.key}, &it, -1);
        ImGui::EndPopup();
    }
    if (list_row(selected && it.key == s.selection.back())) rows.keyed = it.key;
    rows.shown.push_back(it.key);
    eye_and_lock({it.key}, "el");
    ImGui::PopID();
}

// Things of several kinds: a node per kind that has any.
void kind_nodes(const std::vector<const me::Item*>& things, Rows& rows, const std::string& scope) {
    const State& s = state();
    const me::Item* revealed = s.reveal.empty() ? nullptr : doc()->find(s.reveal);
    for (int kind = 0; kind < 9; ++kind) {
        std::vector<const me::Item*> mine;
        std::vector<std::string> keys;
        for (const me::Item* it : things)
            if (static_cast<int>(it->kind) == kind) mine.push_back(it), keys.push_back(it->key);
        if (mine.empty()) continue;
        char title[96];
        std::snprintf(title, sizeof(title), "%s (%zu)###%s.kind%d", kKindTitles[kind], mine.size(), scope.c_str(),
                      kind);
        if (revealed != nullptr && std::find(mine.begin(), mine.end(), revealed) != mine.end())
            ImGui::SetNextItemOpen(true);
        const float icons_x = icons_left();
        const bool open = node(title, kind, mine.size() <= 40 ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        tooltip_if_cut(title,
                       ImGui::GetItemRectMin().x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::GetTextLineHeight(),
                       icons_x);
        // A click on the row takes all its things as one selection.
        if (row_clicked(icons_x)) select_here(keys), outliner().current = -1;
        if (ImGui::BeginPopupContextItem("kind")) {
            row_menu(keys, nullptr, -1);
            ImGui::EndPopup();
        }
        drop_target(-1);
        eye_and_lock(keys, title);
        if (!open) continue;
        for (const me::Item* it : mine) thing_row(*it, rows, -1);
        ImGui::TreePop();
    }
}

void group_rows(me::Document& d, Rows& rows, const char* filter) {
    Outliner& o = outliner();
    const State& s = state();
    int move_from = -1, move_to = -1;
    // F2 renames the group last clicked while this panel has the keyboard.
    if (o.current >= static_cast<int>(o.groups.size())) o.current = -1;
    // Else the one thing selected.
    const me::Item* single = o.current < 0 && s.selection.size() == 1 ? d.find(s.selection[0]) : nullptr;
    if ((o.current >= 0 || (single != nullptr && renamable(*single))) && o.renaming < 0 && o.renaming_key.empty() &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
        keep_f2_this_frame();
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
            if (o.current >= 0)
                start_rename_group(o.current);
            else
                start_rename_thing(*single);
        }
    }
    for (std::size_t gi = 0; gi < o.groups.size(); ++gi) {
        Group& g = o.groups[gi];
        const int index = static_cast<int>(gi);
        std::vector<const me::Item*> things;
        for (const std::string& k : g.keys)
            if (const me::Item* it = d.find(live_key(k)); it != nullptr && matches(it->id, filter))
                things.push_back(it);
        ImGui::PushID(index);
        if (o.renaming == index) {
            icon(kGroupIcon);
            if (o.focus) ImGui::SetKeyboardFocusHere(), o.focus = false;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            if (ImGui::InputText("##name", o.name, sizeof(o.name),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) ||
                ImGui::IsItemDeactivated()) {
                if (o.name[0] != '\0') g.name = o.name;
                o.renaming = -1;
                write_data();
            }
            ImGui::PopID();
            continue;
        }
        for (const me::Item* it : things)
            if (it->key == s.reveal) ImGui::SetNextItemOpen(true);
        char title[96];
        std::snprintf(title, sizeof(title), "%s (%zu)###group", g.name.c_str(), things.size());
        const float icons_x = icons_left();
        const bool open = node(title, kGroupIcon, o.current == index ? ImGuiTreeNodeFlags_Selected : 0);
        tooltip_if_cut(title,
                       ImGui::GetItemRectMin().x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::GetTextLineHeight(),
                       icons_x);
        // A click takes the whole group as one selection: the handles move, turn and size it together.
        if (row_clicked(icons_x)) {
            o.current = index;
            select_here(group_keys(g));
        }
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload(kGroupPayload, &index, sizeof(index));
            ImGui::Text("group %s", g.name.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kGroupPayload)) {
                int from = 0;
                std::memcpy(&from, p->Data, sizeof(from));
                move_from = from, move_to = index;
            }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
            ImGui::GetMousePos().x < icons_x)
            start_rename_group(index);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "a group of yours: a click selects all of it (the handles move, turn and size it as one);\n"
                "drag things onto it, or the group onto another to take that one's place;\n"
                "F2, a double click or the right button renames it");
        drop_target(index);
        if (ImGui::BeginPopupContextItem("group")) {
            const int before = static_cast<int>(o.groups.size());
            row_menu(group_keys(g), nullptr, index);
            ImGui::EndPopup();
            // The menu took a group away: the rows below are of the list before it.
            if (static_cast<int>(o.groups.size()) != before) {
                o.current = -1;
                ImGui::PopID();
                break;
            }
        }
        std::vector<std::string> keys;
        for (const me::Item* it : things) keys.push_back(it->key);
        eye_and_lock(keys, "group");
        if (open) {
            for (const me::Item* it : things) thing_row(*it, rows, index);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (move_from >= 0 && move_from != move_to && move_from < static_cast<int>(o.groups.size())) {
        Group moved = std::move(o.groups[static_cast<std::size_t>(move_from)]);
        o.groups.erase(o.groups.begin() + move_from);
        o.groups.insert(o.groups.begin() + move_to, std::move(moved));
        o.current = move_to;
        write_data();
        state().status = "group moved to place " + std::to_string(move_to + 1);
    }
}

}  // namespace

bool item_hidden(const std::string& key) {
    const Outliner& o = outliner();
    return !o.hidden.empty() && o.hidden.count(key) != 0;
}

bool item_locked(const std::string& key) {
    const Outliner& o = outliner();
    return !o.locked.empty() && o.locked.count(key) != 0;
}

void draw_kind_icon(int kind) { icon(kind); }

std::string outliner_group(const std::string& name, const std::vector<std::string>& keys) {
    Outliner& o = outliner();
    o.groups.push_back({name, {}});
    move_to_group(keys, static_cast<int>(o.groups.size()) - 1);
    return name;
}

bool outliner_ungroup(const std::string& name) {
    Outliner& o = outliner();
    const auto at = std::find_if(o.groups.begin(), o.groups.end(), [&](const Group& g) { return g.name == name; });
    if (at == o.groups.end()) return false;
    o.groups.erase(at);
    write_data();
    return true;
}

int outliner_selected_group() {
    const Outliner& o = outliner();
    const State& s = state();
    if (s.selection.empty()) return -1;
    const std::set<std::string> chosen(s.selection.begin(), s.selection.end());
    // The group last clicked first: two groups of the same things are told apart by it.
    for (int pass = 0; pass < 2; ++pass)
        for (std::size_t g = 0; g < o.groups.size(); ++g) {
            if ((pass == 0) != (static_cast<int>(g) == o.current)) continue;
            const std::vector<std::string> keys = group_keys(o.groups[g]);
            if (!keys.empty() && std::set<std::string>(keys.begin(), keys.end()) == chosen) return static_cast<int>(g);
        }
    return -1;
}

std::string outliner_group_name(int group) {
    const Outliner& o = outliner();
    return group >= 0 && group < static_cast<int>(o.groups.size()) ? o.groups[static_cast<std::size_t>(group)].name
                                                                   : std::string();
}

void outliner_rename_group(int group, const std::string& name) {
    Outliner& o = outliner();
    if (group < 0 || group >= static_cast<int>(o.groups.size()) || name.empty()) return;
    o.groups[static_cast<std::size_t>(group)].name = name;
    write_data();
}

Result<std::string> rename_thing(const std::string& key, const std::string& typed) {
    me::Document* d = doc();
    const me::Item* it = d != nullptr ? d->find(key) : nullptr;
    if (it == nullptr) return Result<std::string>::fail("no such thing: " + key);
    std::string name = typed;
    if (it->kind == me::Kind::Model) {
        // A record of the game's own object changes that object by its name: another name would make a new one.
        const fs::path base = fs::path(ShGameData_Path()) / "maps" / state().map / "world_objects.json";
        const json::Value game = read_file(base);
        if (const json::Value* list = game.find("objects"); list != nullptr && list->is_array())
            for (const json::Value& r : list->array())
                if (const json::Value* n = r.find("name"); n != nullptr && n->is_string() && n->string() == it->id)
                    return Result<std::string>::fail(it->id + " is an object of the game: it keeps the game's name");
    } else if (name.find(':') == std::string::npos) {
        // The namespaced form: a name typed without the mod's prefix gets it.
        name = state().mod_id + ":" + name;
    }
    const Result<std::string> renamed = d->rename(key, name);
    if (!renamed) return renamed;
    const std::string& now = renamed.value();
    if (now == key) return renamed;
    Outliner& o = outliner();
    o.renames.emplace_back(key, now);
    for (Group& g : o.groups)
        for (std::string& k : g.keys)
            if (k == key || live_key(k) == key) k = now;
    if (o.hidden.erase(key) != 0) o.hidden.insert(now);
    if (o.locked.erase(key) != 0) o.locked.insert(now);
    write_data();
    State& s = state();
    std::replace(s.selection.begin(), s.selection.end(), key, now);
    return renamed;
}

void outliner_saved() {
    Outliner& o = outliner();
    if (o.renames.empty()) return;
    for (Group& g : o.groups)
        for (std::string& k : g.keys) k = live_key(k);
    o.renames.clear();
    write_data();
}

void set_item_hidden(const std::vector<std::string>& keys, bool hidden, bool locked) {
    Outliner& o = outliner();
    for (const std::string& k : keys) {
        if (hidden)
            o.hidden.insert(k);
        else
            o.hidden.erase(k);
        if (locked)
            o.locked.insert(k);
        else
            o.locked.erase(k);
    }
    write_data();
}

bool can_rename_thing(const std::string& key) {
    const me::Item* it = doc() != nullptr && !key.empty() ? doc()->find(key) : nullptr;
    return it != nullptr && renamable(*it);
}

void rename_thing_in_tree(const std::string& key) {
    if (!can_rename_thing(key)) return;
    state().reveal = key;
    start_rename_thing(*doc()->find(key));
}

void outliner_new_group() {
    Outliner& o = outliner();
    o.groups.push_back({"Group " + std::to_string(o.groups.size() + 1), {}});
    move_to_group(state().selection, static_cast<int>(o.groups.size()) - 1);
    start_rename_group(static_cast<int>(o.groups.size()) - 1);
}

std::string draw_outliner(me::Document& d, const char* filter) {
    State& s = state();
    Outliner& o = outliner();
    Rows rows;
    group_rows(d, rows, filter);

    // The rest under the mod's rooms that hold them, then what is in none.
    std::vector<const me::Item*> rooms, rest;
    for (const me::Item& it : d.items())
        if (it.kind == me::Kind::Room) rooms.push_back(&it);
    std::vector<std::vector<const me::Item*>> in(rooms.size());
    for (const me::Item& it : d.items()) {
        if (it.kind == me::Kind::Room || group_of(it.key) >= 0 || !matches(it.id, filter)) continue;
        if (!room_shows(it.position[0], it.position[2]) && it.kind != me::Kind::Hidden) continue;
        std::size_t at = 0;
        while (at < rooms.size() && !contains(*rooms[at], it.position)) ++at;
        (at < rooms.size() ? in[at] : rest).push_back(&it);
    }
    const me::Item* revealed = s.reveal.empty() ? nullptr : d.find(s.reveal);
    for (std::size_t r = 0; r < rooms.size(); ++r) {
        const me::Item& room = *rooms[r];
        ImGui::PushID(room.key.c_str());
        const bool selected = std::find(s.selection.begin(), s.selection.end(), room.key) != s.selection.end();
        if (rename_field(room.key)) {
            ImGui::PopID();
            continue;
        }
        if (revealed != nullptr &&
            (revealed == &room || std::find(in[r].begin(), in[r].end(), revealed) != in[r].end()))
            ImGui::SetNextItemOpen(true);
        char title[96];
        std::snprintf(title, sizeof(title), "%s (%zu)###room", shown_name(room.id).c_str(), in[r].size());
        const float icons_x = icons_left();
        const bool open = node(title, static_cast<int>(me::Kind::Room), selected ? ImGuiTreeNodeFlags_Selected : 0);
        std::vector<std::string> keys{room.key};
        for (const me::Item* it : in[r]) keys.push_back(it->key);
        tooltip_if_cut(title,
                       ImGui::GetItemRectMin().x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::GetTextLineHeight(),
                       icons_x);
        // A click takes the room with what stands in it.
        if (row_clicked(icons_x)) select_here(keys), o.current = -1;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
            ImGui::GetMousePos().x < icons_x)
            start_rename_thing(room);
        rows.shown.push_back(room.key);
        drag_source(room.key);
        drop_target(-1);
        if (ImGui::BeginPopupContextItem("room")) {
            row_menu(keys, &room, -1);
            ImGui::EndPopup();
        }
        eye_and_lock(keys, "room");
        if (open) {
            kind_nodes(in[r], rows, room.key);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (!rooms.empty() && !rest.empty()) {
        if (revealed != nullptr && std::find(rest.begin(), rest.end(), revealed) != rest.end())
            ImGui::SetNextItemOpen(true);
        if (style::tree_node("outside", "Outside the rooms", ImGuiTreeNodeFlags_DefaultOpen)) {
            drop_target(-1);
            kind_nodes(rest, rows, "outside");
            ImGui::TreePop();
        }
    } else {
        kind_nodes(rest, rows, "all");
    }
    if (!rows.clicked.empty()) list_click(rows.shown, rows.clicked);
    return rows.keyed;
}

}  // namespace sh::tools::mapedit
