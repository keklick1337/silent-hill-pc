// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/achievements/achievements.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

#include "engine/ids/ids.h"
#include "formats/common/json.h"

namespace sh::achievements {

namespace {

namespace fs = std::filesystem;

constexpr int kMaxPoints = 1000;
constexpr int kMaxTarget = 1000000;
constexpr const char* kNoBadge = "NoBadge.png";

std::string read_text(const fs::path& file, bool* ok) {
    std::ifstream in(file, std::ios::binary);
    *ok = static_cast<bool>(in);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool read_int(const json::Value& doc, std::string_view key, int lo, int hi, int& out, std::string& error) {
    const json::Value* v = doc.find(key);
    if (v == nullptr) return true;
    if (!v->is_integer() || v->integer() < lo || v->integer() > hi) {
        error = "\"" + std::string(key) + "\" must be a whole number " + std::to_string(lo) + ".." + std::to_string(hi);
        return false;
    }
    out = static_cast<int>(v->integer());
    return true;
}

bool read_string(const json::Value& doc, std::string_view key, std::string& out, std::string& error) {
    const json::Value* v = doc.find(key);
    if (v == nullptr) return true;
    if (!v->is_string()) {
        error = "\"" + std::string(key) + "\" must be a string";
        return false;
    }
    out = v->string();
    return true;
}

// The text keys an achievement has when its file names none: the base game's "achievements.<Name>.title", a mod's
// "<mod>.achievements.<Name>.title".
std::string default_key(const std::string& name, const char* part) {
    const std::string_view ns = ids::namespace_of(name);
    std::string key = ids::is_base(name) ? std::string() : std::string(ns) + ".";
    key += "achievements.";
    key += ids::local_name(name);
    key += '.';
    key += part;
    return key;
}

struct Store {
    fs::path file;
    bool persist = false;
};
Store& store() {
    static Store s;
    return s;
}

}  // namespace

void Book::clear_definitions() { defs_.clear(); }

bool Book::define(Achievement a, std::string* error) {
    const auto fail = [&](std::string why) {
        if (error != nullptr) *error = std::move(why);
        return false;
    };
    if (!ids::valid_id(a.name) || ids::namespace_of(a.name).empty()) return fail("bad name '" + a.name + "'");
    a.owner = std::string(ids::namespace_of(a.name));
    if (a.points < 0 || a.points > kMaxPoints) return fail("points must be 0.." + std::to_string(kMaxPoints));
    if (a.target < 0 || a.target > kMaxTarget) return fail("target must be 0.." + std::to_string(kMaxTarget));
    if (a.title.empty()) a.title = default_key(a.name, "title");
    if (a.text.empty()) a.text = default_key(a.name, "text");
    const std::string key = a.name;
    defs_[key] = std::move(a);
    return true;
}

const Achievement* Book::find(std::string_view name) const {
    const auto it = defs_.find(name);
    return it != defs_.end() ? &it->second : nullptr;
}

std::vector<const Achievement*> Book::list() const {
    std::vector<const Achievement*> out;
    out.reserve(defs_.size());
    for (const auto& [name, a] : defs_) out.push_back(&a);
    const auto rank = [this](const std::string& owner) {
        if (owner == ids::kBaseNamespace) return -1;
        const auto it = std::find(owner_order_.begin(), owner_order_.end(), owner);
        return it != owner_order_.end() ? static_cast<int>(it - owner_order_.begin())
                                        : static_cast<int>(owner_order_.size());
    };
    std::stable_sort(out.begin(), out.end(), [&](const Achievement* x, const Achievement* y) {
        const int rx = rank(x->owner), ry = rank(y->owner);
        if (rx != ry) return rx < ry;
        if (x->owner != y->owner) return x->owner < y->owner;
        if (x->order != y->order) return x->order < y->order;
        return x->name < y->name;
    });
    return out;
}

bool Book::unlocked(std::string_view name) const {
    const auto it = states_.find(name);
    return it != states_.end() && it->second.time != 0;
}

std::int64_t Book::unlock_time(std::string_view name) const {
    const auto it = states_.find(name);
    return it != states_.end() ? it->second.time : 0;
}

bool Book::unlock(std::string_view name, std::int64_t now) {
    const Achievement* a = find(name);
    if (a == nullptr || unlocked(name)) return false;
    State& s = states_[std::string(name)];
    s.time = std::max<std::int64_t>(now, 1);
    if (a->target > 0) s.progress = a->target;
    dirty_ = true;
    popups_.push_back(Popup{a->name, false, progress(a->name)});
    for (const Listener& fn : listeners_) fn(*a);
    return true;
}

bool Book::lock(std::string_view name) {
    const auto it = states_.find(name);
    if (it == states_.end()) return false;
    states_.erase(it);
    dirty_ = true;
    return true;
}

int Book::progress(std::string_view name) const {
    const auto it = states_.find(name);
    return it != states_.end() ? it->second.progress : 0;
}

bool Book::set_progress(std::string_view name, int value, std::int64_t now) {
    const Achievement* a = find(name);
    if (a == nullptr || a->target <= 0 || unlocked(name)) return false;
    value = std::clamp(value, 0, a->target);
    State& s = states_[std::string(name)];
    const int before = s.progress;
    if (s.progress != value) {
        s.progress = value;
        dirty_ = true;
    }
    if (value >= a->target) return unlock(name, now);
    // One counter's card waits at a time: a step that moves several counters at once (a kill, a UFO place) shows
    // the first, not a row of cards.
    if (progress_milestone(before, value, a->target) &&
        std::none_of(popups_.begin(), popups_.end(), [](const Popup& p) { return p.progress; })) {
        popups_.push_back(Popup{a->name, true, value});
    }
    return false;
}

void Book::reset() {
    if (!states_.empty()) dirty_ = true;
    states_.clear();
    popups_.clear();
}

Totals Book::totals() const {
    Totals t;
    for (const auto& [name, a] : defs_) {
        ++t.total;
        t.points_total += a.points;
        if (unlocked(name)) {
            ++t.unlocked;
            t.points += a.points;
        }
    }
    return t;
}

std::string Book::to_json() const {
    json::Writer w(true);
    w.begin_object();
    w.member("description",
             "The achievements this player earned (unix time of the unlock) and the counters of those not earned yet, "
             "by name. Written by the game; deleting the file takes them all back.");
    w.member("version", 1);
    w.key("unlocked").begin_object();
    for (const auto& [name, s] : states_) {
        if (s.time != 0) w.member(name, s.time);
    }
    w.end_object();
    w.key("progress").begin_object();
    for (const auto& [name, s] : states_) {
        if (s.time == 0 && s.progress != 0) w.member(name, s.progress);
    }
    w.end_object();
    w.end_object();
    return w.take() + "\n";
}

bool Book::from_json(std::string_view text, std::string* error) {
    const Result<json::Value> doc = json::parse(text);
    if (!doc || !doc.value().is_object()) {
        if (error != nullptr) *error = doc ? "not a JSON object" : doc.error();
        return false;
    }
    std::map<std::string, State, std::less<>> states;
    if (const json::Value* u = doc.value().find("unlocked"); u != nullptr && u->is_object()) {
        for (const auto& m : u->members()) {
            if (m.second.is_integer() && m.second.integer() > 0 && ids::valid_id(m.first)) {
                states[ids::qualify(m.first)].time = m.second.integer();
            }
        }
    }
    if (const json::Value* p = doc.value().find("progress"); p != nullptr && p->is_object()) {
        for (const auto& m : p->members()) {
            if (m.second.is_integer() && m.second.integer() > 0 && m.second.integer() <= kMaxTarget &&
                ids::valid_id(m.first)) {
                State& s = states[ids::qualify(m.first)];
                if (s.time == 0) s.progress = static_cast<int>(m.second.integer());
            }
        }
    }
    states_ = std::move(states);
    dirty_ = false;
    return true;
}

bool progress_milestone(int before, int after, int target) {
    if (target <= 1 || after <= before || after >= target) return false;
    const auto quarter = [target](int v) { return static_cast<long long>(std::max(v, 0)) * 4 / target; };
    return quarter(after) > quarter(before);
}

bool Book::take_popup(Popup* popup) {
    if (popups_.empty()) return false;
    *popup = std::move(popups_.front());
    popups_.pop_front();
    return true;
}

bool parse_definition(std::string_view text, const std::string& name, const Achievement* over, Achievement& out,
                      std::string& error) {
    const Result<json::Value> parsed = json::parse(text);
    if (!parsed) {
        error = parsed.error();
        return false;
    }
    const json::Value& doc = parsed.value();
    if (!doc.is_object()) {
        error = "not a JSON object";
        return false;
    }
    out = over != nullptr ? *over : Achievement{};
    out.name = name;
    bool hidden = out.hidden;
    if (!read_string(doc, "title", out.title, error) || !read_string(doc, "text", out.text, error) ||
        !read_string(doc, "badge", out.badge, error) || !read_int(doc, "points", 0, kMaxPoints, out.points, error) ||
        !read_int(doc, "target", 0, kMaxTarget, out.target, error) ||
        !read_int(doc, "order", -1000000, 1000000, out.order, error)) {
        return false;
    }
    if (const json::Value* h = doc.find("hidden"); h != nullptr) {
        if (!h->is_bool()) {
            error = "\"hidden\" must be true or false";
            return false;
        }
        hidden = h->boolean();
    }
    out.hidden = hidden;
    return true;
}

int load_definitions(Book& book, const fs::path& base_dir, const std::vector<ModDir>& mods,
                     std::vector<std::string>& warnings) {
    int count = 0;
    const auto files_of = [](const fs::path& dir) {
        std::vector<fs::path> files;
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return files;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (e.is_regular_file(ec) && e.path().extension() == ".json") files.push_back(e.path());
        }
        std::sort(files.begin(), files.end());
        return files;
    };
    // A badge the data names none for: achievements/badges/<Name>.png beside the file, else the base game's picture
    // of a badge not drawn yet.
    const auto default_badge = [&](const fs::path& file, const std::string& local) {
        std::error_code ec;
        const std::string own = "achievements/badges/" + local + ".png";
        if (fs::is_regular_file(file.parent_path() / "badges" / (local + ".png"), ec)) return own;
        if (fs::is_regular_file(base_dir / "achievements" / "badges" / (local + ".png"), ec)) return own;
        return std::string("achievements/badges/") + kNoBadge;
    };
    const auto one = [&](const fs::path& file, const std::string& ns) {
        const std::string local = file.stem().string();
        if (!ids::valid_local_name(local)) {
            warnings.push_back(file.string() + ": the file name is not a valid name (ignored)");
            return;
        }
        // A mod's file of a name the base game defines changes that one; any other name is the mod's own.
        const std::string base_name = ids::qualify(local);
        const Achievement* over = book.find(base_name);
        const std::string name = over != nullptr ? base_name : ids::qualify(local, ns);
        if (over == nullptr) over = book.find(name);
        bool ok = false;
        const std::string text = read_text(file, &ok);
        Achievement a;
        std::string error;
        if (!ok) {
            error = "cannot be read";
        } else if (parse_definition(text, name, over, a, error)) {
            if (a.badge.empty()) a.badge = default_badge(file, local);
            a.origin = file.string();
            if (book.define(std::move(a), &error)) {
                ++count;
                return;
            }
        }
        warnings.push_back(file.string() + ": " + error + " (ignored)");
    };
    for (const fs::path& f : files_of(base_dir / "achievements")) one(f, std::string(ids::kBaseNamespace));
    std::vector<std::string> owners;
    for (const ModDir& m : mods) {
        owners.push_back(m.id);
        for (const fs::path& f : files_of(m.root / "achievements")) one(f, m.id);
    }
    book.set_owner_order(std::move(owners));
    return count;
}

Book& book() {
    static Book b;
    return b;
}

void set_store_file(fs::path file, bool persist) {
    store().file = std::move(file);
    store().persist = persist;
}

bool load_store() {
    const Store& s = store();
    if (!s.persist || s.file.empty()) return true;
    std::error_code ec;
    if (!fs::is_regular_file(s.file, ec)) return true;
    bool ok = false;
    const std::string text = read_text(s.file, &ok);
    return ok && book().from_json(text);
}

bool save_store() {
    Book& b = book();
    const Store& s = store();
    if (!b.dirty()) return true;
    if (!s.persist || s.file.empty()) {
        b.set_clean();
        return true;
    }
    // Written beside and moved over, so a crash in the middle never leaves half a file.
    fs::path tmp = s.file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << b.to_json();
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(tmp, s.file, ec);
    if (ec) return false;
    b.set_clean();
    return true;
}

namespace {
TextLookup s_text_lookup = nullptr;

// A text key ("achievements.Ayyy.title") rather than text written in the data: dotted and without spaces.
bool looks_like_key(const std::string& s) {
    return s.find('.') != std::string::npos && s.find(' ') == std::string::npos;
}

bool missing(const std::string& key) {
    return s_text_lookup != nullptr && looks_like_key(key) && s_text_lookup(key.c_str()) == nullptr;
}
}  // namespace

void set_text_lookup(TextLookup fn) { s_text_lookup = fn; }

namespace {
bool (*s_shown)() = nullptr;
}  // namespace

void set_shown_query(bool (*shown_fn)()) { s_shown = shown_fn; }

bool shown() { return s_shown == nullptr || s_shown(); }

std::string shown_title(const Achievement& a) {
    if (!a.title.empty() && !missing(a.title)) return a.title;
    return std::string(sh::ids::display(a.name));
}

std::string shown_text(const Achievement& a) { return missing(a.text) ? std::string() : a.text; }

}  // namespace sh::achievements
