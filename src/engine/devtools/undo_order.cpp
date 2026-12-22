// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/devtools/undo_order.h"

#include <algorithm>
#include <set>
#include <utility>

#include "engine/devtools/map_edit_doc.h"
#include "engine/devtools/mesh_edit.h"

namespace sh::devtools {

namespace {

std::uint64_t s_last = 0;
int s_depth = 0;
std::string s_label;

template <class Lists, class Fn>
void each(const Lists& documents, const auto& meshes, Fn&& fn) {
    for (auto* d : documents) fn(*d);
    for (auto* m : meshes) fn(*m);
}

}  // namespace

UndoAction::UndoAction(std::string label) {
    if (s_depth++ > 0) return;
    ++s_last;
    s_label = std::move(label);
}

UndoAction::~UndoAction() { --s_depth; }

std::uint64_t stamp_undo_step(std::string& label) {
    if (s_depth == 0) return ++s_last;
    label = s_label;
    return s_last;
}

std::uint64_t UndoOrder::next_undo() const {
    std::uint64_t last = 0, forgotten = 0;
    each(documents_, meshes_, [&](const auto& list) {
        last = std::max(last, list.undo_action());
        forgotten = std::max(forgotten, list.forgotten_action());
    });
    // A list that is full has forgotten its part of that action: half of it is not taken back.
    return last > forgotten ? last : 0;
}

std::uint64_t UndoOrder::next_redo() const {
    std::uint64_t last = 0, next = 0;
    each(documents_, meshes_, [&](const auto& list) { last = std::max(last, list.undo_action()); });
    // What was taken back before the last action was made cannot be done again after it.
    each(documents_, meshes_, [&](const auto& list) {
        const std::uint64_t a = list.redo_action();
        if (a > last && (next == 0 || a < next)) next = a;
    });
    return next;
}

void UndoOrder::drop_stale_redo() {
    std::uint64_t last = 0;
    each(documents_, meshes_, [&](const auto& list) { last = std::max(last, list.undo_action()); });
    each(documents_, meshes_, [&](auto& list) {
        if (list.redo_action() != 0 && list.redo_action() < last) list.forget_redo();
    });
}

std::string UndoOrder::undo_label() const {
    const std::uint64_t action = next_undo();
    std::string label;
    if (action != 0)
        each(documents_, meshes_, [&](const auto& list) {
            if (label.empty() && list.undo_action() == action) label = list.undo_label();
        });
    return label;
}

std::string UndoOrder::redo_label() const {
    const std::uint64_t action = next_redo();
    std::string label;
    if (action != 0)
        each(documents_, meshes_, [&](const auto& list) {
            if (label.empty() && list.redo_action() == action) label = list.redo_label();
        });
    return label;
}

std::string UndoOrder::undo() {
    for (mapedit::Document* d : documents_) d->end_group();
    for (mapedit::Document* d : documents_) d->commit();
    drop_stale_redo();
    const std::uint64_t action = next_undo();
    const std::string label = undo_label();
    if (action != 0)
        each(documents_, meshes_, [&](auto& list) {
            while (list.undo_action() == action) (void)list.undo();
        });
    return label;
}

std::string UndoOrder::redo() {
    for (mapedit::Document* d : documents_) d->end_group();
    for (mapedit::Document* d : documents_) d->commit();
    drop_stale_redo();
    const std::uint64_t action = next_redo();
    const std::string label = redo_label();
    if (action != 0)
        each(documents_, meshes_, [&](auto& list) {
            while (list.redo_action() == action) (void)list.redo();
        });
    return label;
}

std::size_t UndoOrder::undo_count() const {
    std::set<std::uint64_t> actions;
    std::uint64_t forgotten = 0;
    each(documents_, meshes_, [&](const auto& list) {
        list.collect_actions(actions);
        forgotten = std::max(forgotten, list.forgotten_action());
    });
    actions.erase(actions.begin(), actions.upper_bound(forgotten));
    return actions.size();
}

bool UndoOrder::touches(const meshedit::History& mesh, bool redo) const {
    const std::uint64_t action = redo ? next_redo() : next_undo();
    return action != 0 && (redo ? mesh.redo_action() : mesh.undo_action()) == action;
}

bool UndoOrder::touches(const mapedit::Document& document, bool redo) const {
    const std::uint64_t action = redo ? next_redo() : next_undo();
    return action != 0 && (redo ? document.redo_action() : document.undo_action()) == action;
}

void UndoOrder::trim(std::size_t bytes) {
    const auto held = [this] {
        std::size_t sum = 0;
        for (const meshedit::History* m : meshes_) sum += m->undo_bytes();
        return sum;
    };
    if (held() <= bytes) return;
    // What the last edit made impossible to do again is held only for a cancel: it goes first.
    for (meshedit::History* m : meshes_) m->forget_given_up();
    std::set<std::uint64_t> actions;
    each(documents_, meshes_, [&](const auto& list) { list.collect_actions(actions); });
    while (actions.size() > 1 && held() > bytes) {
        const std::uint64_t oldest = *actions.begin();
        actions.erase(actions.begin());
        each(documents_, meshes_, [&](auto& list) { list.forget_action(oldest); });
    }
}

}  // namespace sh::devtools
