// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// One order over the undo lists of the map editor: every document (map_edit_doc.h) and every mesh (mesh_edit.h) keeps
// its own steps, and each step carries the number of the action it belongs to. An undo takes back the last action
// wherever it was made, all its steps at once; a redo does the next one again.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sh::devtools {

namespace mapedit {
class Document;
}
namespace meshedit {
class History;
}

// While one lives, the steps made in any list are one action, under its label. Inside another it is part of that one.
class UndoAction {
public:
    explicit UndoAction(std::string label);
    ~UndoAction();
    UndoAction(const UndoAction&) = delete;
    UndoAction& operator=(const UndoAction&) = delete;
};

// For the lists themselves: the number of a step made now. The label becomes the open action's, if there is one.
std::uint64_t stamp_undo_step(std::string& label);

class UndoOrder {
public:
    UndoOrder(std::vector<mapedit::Document*> documents, std::vector<meshedit::History*> meshes)
        : documents_(std::move(documents)), meshes_(std::move(meshes)) {}

    // What the next undo or redo would take; empty: nothing.
    std::string undo_label() const;
    std::string redo_label() const;
    // The label of the action taken back or done again; empty when there was none.
    std::string undo();
    std::string redo();
    // The actions that can be taken back.
    std::size_t undo_count() const;
    // Whether the next undo (or redo) changes this mesh, and whether it changes this document.
    bool touches(const meshedit::History& mesh, bool redo) const;
    bool touches(const mapedit::Document& document, bool redo) const;
    // Forgets the oldest actions, whole ones, until the steps of the meshes take no more than `bytes`; the last one
    // always stays.
    void trim(std::size_t bytes);

private:
    std::uint64_t next_undo() const;  // 0: none
    std::uint64_t next_redo() const;
    void drop_stale_redo();

    std::vector<mapedit::Document*> documents_;
    std::vector<meshedit::History*> meshes_;
};

}  // namespace sh::devtools
