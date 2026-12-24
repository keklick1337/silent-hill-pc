-- The Mods screen: Options > Mods (menu "options.mods"), a table of the installed mods (sh.mods.list()) with a
-- details dialog "options.mods.<id>" per mod. Every edit is saved to mods/load_order.json at once and loads on the
-- next start (mods with "requires_restart": false at once); the menus are defined again after each edit so they show
-- the pending choice. Mods change only in Options opened from the title (sh.mods.editable()); leaving the page after
-- a change that needs a restart offers one. Import ("options.mods.import") adds mods from a folder or a .zip the
-- player picks (sh.mods.import_*); a .zip put straight into the mods folder is a row of the table that opens the same
-- page on it, and after its import the game offers to delete it. Texts: gamedata/text/<lang>/mods_menu.json.

-- Read-only lines are notes (small = true): smaller text under the rows, long ones wrapped or cut by the engine.
local function note(label, text, more)
    local row = { kind = "info", small = true, label = label, text = text }
    for k, v in pairs(more or {}) do
        row[k] = v
    end
    return row
end

local function add_lines(rows, label, lines, prefix, cut)
    if #lines == 0 then
        return
    end
    rows[#rows + 1] = note(label)
    for _, entry in ipairs(lines) do
        rows[#rows + 1] = note((prefix or "") .. entry, nil, { cut = cut or "wrap" })
    end
end

local function restart_rows(rows)
    rows[#rows + 1] = note("ui.mods.restart")
    rows[#rows + 1] = note("ui.mods.restart_pending", nil, {
        visible = function() return sh.mods.restart_pending() end,
    })
end

local rebuild
local built_editable  -- sh.mods.editable() when the menus were last built
local changed = false  -- an edit this visit still waits for a restart

local function editable()
    return sh.mods.editable()
end

-- Saves the pending choice, applies what needs no restart and shows it; a failed save is logged.
local function commit()
    local ok, err = sh.mods.save()
    if not ok then
        sh.log("mods: " .. tostring(err))
    else
        sh.mods.apply_live()
    end
    changed = sh.mods.restart_pending()
    rebuild()
end

local function locked_note(rows)
    rows[#rows + 1] = note("ui.mods.locked.row", nil, { visible = function() return not editable() end })
end

-- A mod's value on the Mods page: what loads after the next start ("state", the player's choice checked by the
-- engine) against what runs now ("running"); a choice that waits for a restart says so.
local function state_value(m)
    if m.state == "error" then
        return "ui.mods.value.error", "warning"
    elseif m.state == "active" then
        if m.running then
            return "ui.menu.on", "normal"
        end
        return "ui.mods.value.on_restart", "accent"
    elseif m.running then
        return "ui.mods.value.off_restart", "accent"
    end
    return "ui.menu.off", "dim"
end

local function find(id)
    for _, m in ipairs(sh.mods.list()) do
        if m.id == id then
            return m
        end
    end
end

-- Only enabled mods load, so only their order matters: an enabled mod moves past the switched-off ones to the next
-- enabled mod in `dir`; a switched-off mod does not move. Returns how many places that is (nil: it cannot move).
-- `mods`: the list when the caller already has it, as every call of sh.mods.list() builds a new one.
local function move_steps(id, dir, mods)
    mods = mods or sh.mods.list()
    local at
    for i, m in ipairs(mods) do
        if m.id == id then
            at = i
        end
    end
    if not at or not mods[at].enabled then
        return nil
    end
    local j = at + dir
    while mods[j] and not mods[j].enabled do
        j = j + dir
    end
    if not mods[j] then
        return nil
    end
    return math.abs(j - at)
end

local function move(id, dir)
    local steps = editable() and move_steps(id, dir)
    if not steps then
        return
    end
    for _ = 1, steps do
        if not sh.mods.move(id, dir) then
            break
        end
    end
    commit()
end

-- A mod's details: a dialog over the table (Details, or a click on its row), what the engine knows of it.
local function mod_menu(m)
    local id = m.id
    local rows = {}
    locked_note(rows)
    restart_rows(rows)
    rows[#rows + 1] = note("ui.mods.state." .. m.state)
    rows[#rows + 1] = note("ui.mods.version", m.version)
    if m.load_index > 0 then
        rows[#rows + 1] = note("ui.mods.loaded", "#" .. m.load_index)
    else
        rows[#rows + 1] = note("ui.mods.not_loaded")
    end
    add_lines(rows, "ui.mods.problems", m.problems, "- ")
    if m.gameplay then
        rows[#rows + 1] = note("ui.mods.gameplay")
    end
    if m.scripts then
        rows[#rows + 1] = note("ui.mods.scripts")
    end
    if m.load_index > 0 then
        rows[#rows + 1] = note("ui.mods.files_replaced", tostring(m.files_replaced))
        rows[#rows + 1] = note("ui.mods.files_added", tostring(m.files_added))
        if m.files_overridden > 0 then
            rows[#rows + 1] = note("ui.mods.files_overridden", tostring(m.files_overridden))
        end
    end
    add_lines(rows, "ui.mods.authors", #m.authors > 0 and { table.concat(m.authors, ", ") } or {})
    add_lines(rows, "ui.mods.description", m.description ~= "" and { m.description } or {})
    -- A web address has no spaces to wrap at: its start and its end show.
    add_lines(rows, "ui.mods.homepage", m.homepage ~= "" and { m.homepage } or {}, nil, "middle")
    add_lines(rows, "ui.mods.warnings", m.warnings, "- ")
    -- Each button acts and closes the dialog, back to the table.
    local function can_edit() return editable() end
    sh.menu.define{
        id = "options.mods." .. id, title = m.name, rows = rows, dialog = true,
        buttons = {
            {
                id = "toggle", label = m.enabled and "ui.mods.disable" or "ui.mods.enable", back = true,
                help = built_editable and "ui.mods.enabled.help" or "ui.mods.locked", enabled = can_edit,
                activate = function()
                    sh.mods.set_enabled(id, not m.enabled)
                    commit()
                end,
            },
            {
                id = "up", label = "ui.mods.move_up", help = built_editable and "ui.mods.row.help" or "ui.mods.locked",
                back = true, enabled = function() return can_edit() and move_steps(id, -1) ~= nil end,
                activate = function() move(id, -1) end,
            },
            {
                id = "down", label = "ui.mods.move_down", back = true,
                help = built_editable and "ui.mods.row.help" or "ui.mods.locked",
                enabled = function() return can_edit() and move_steps(id, 1) ~= nil end,
                activate = function() move(id, 1) end,
            },
            { id = "back", label = "ui.mods.close", help = "ui.options.back.help", back = true },
        },
    }
end

-- ---- Import mods: pick a folder or a .zip (or drop one on the window), check the list, import

local IMPORT = "options.mods.import"
local import_state = "idle"  -- sh.mods.import_poll(): "idle", "picking" (a dialog is open), "ready" (a scan to show)
local define_import
local archive_opened = false  -- the page opens on a scan of an archive of the mods folder

local IMPORT_DONE = IMPORT .. ".done"
-- The scan's table: the check of a chosen mod left of the name, the version and what importing it does.
local IMPORT_WIDTHS = { 14, 60, 96 }
local STATUS_TONE = { invalid = "@warning:", same = "@dim:", older = "@dim:" }

-- What an import did, in a dialog over the page.
local function define_import_done()
    local rows = {}
    local report, err = sh.mods.import_last()
    local buttons = {}
    if report then
        rows[#rows + 1] = {
            kind = "info", id = "result", label = "ui.mods.import.done",
            text = tostring(#report.added + #report.replaced),
        }
        for _, id in ipairs(report.added) do
            rows[#rows + 1] = note("+ " .. id, nil, { cut = "end" })
        end
        for _, id in ipairs(report.replaced) do
            rows[#rows + 1] = note("* " .. id, nil, { cut = "end" })
        end
        rows[#rows + 1] = note("ui.mods.import.done_note", nil, { cut = "wrap" })
        local archive = sh.mods.import_leftover()
        if archive ~= "" then
            rows[#rows + 1] = note("ui.mods.import.archive_ask", nil, { cut = "wrap" })
            rows[#rows + 1] = note(archive, nil, { cut = "middle" })
            buttons[1] = {
                id = "delete_archive", label = "ui.mods.import.archive_delete",
                help = "ui.mods.import.archive_delete.help", back = true,
                activate = function()
                    local ok, why = sh.mods.import_delete_leftover()
                    if not ok then
                        sh.log("mods: " .. tostring(why))
                    end
                    rebuild()
                end,
            }
        end
    else
        rows[#rows + 1] = { kind = "info", id = "result", label = "ui.mods.import.failed" }
        if err and err ~= "" then rows[#rows + 1] = note(err, nil, { cut = "wrap" }) end
    end
    buttons[#buttons + 1] = {
        id = "back", label = #buttons > 0 and "ui.mods.import.archive_keep" or "ui.mods.close",
        help = "ui.options.back.help", back = true,
    }
    sh.menu.define{
        id = IMPORT_DONE, title = report and "ui.mods.import.done" or "ui.mods.import.failed", rows = rows,
        dialog = true, buttons = buttons,
    }
end

local function import_found(rows, buttons)
    local found = sh.mods.import_found()
    -- The name is enough to recognise the pick; the full path (on a phone a copy in the app's storage) says no more.
    rows[#rows + 1] = note("ui.mods.import.source", found.source, { cut = "path" })
    if found.error ~= "" then
        rows[#rows + 1] = note("ui.mods.import.error." .. found.error, nil, { value_tone = "warning" })
    elseif #found.mods > 0 then
        rows[#rows + 1] = {
            kind = "header", id = "columns", label = "ui.mods.col.name",
            cells = { "", "ui.mods.version", "ui.mods.col.state" },
            cell_widths = IMPORT_WIDTHS, cells_before = 1,
        }
    end
    local chosen = {}
    local problems = {}
    for _, m in ipairs(found.mods) do
        local index = m.index
        chosen[index] = m.selected
        local usable = m.status ~= "invalid"
        rows[#rows + 1] = {
            -- A click or a tap on a row chooses it or leaves it out.
            kind = "action", id = "mod." .. index, label = m.name, cut = "end",
            cells = {
                chosen[index] and "@check" or "", m.version ~= "" and m.version or "-",
                (STATUS_TONE[m.status] or "") .. "ui.mods.import.short." .. m.status,
            },
            cell_widths = IMPORT_WIDTHS, cells_before = 1,
            help = usable and "ui.mods.import.status." .. m.status or "ui.mods.import.invalid." .. m.reason,
            enabled = function() return usable and editable() end,
            activate = function()
                if sh.mods.import_select(index, not chosen[index]) then
                    define_import()
                end
            end,
        }
        if not usable and m.detail ~= "" then
            problems[#problems + 1] = { name = m.name, key = m.detail }
        end
        for _, n in ipairs(m.notes) do
            problems[#problems + 1] = {
                name = m.name, key = "ui.mods.import.note." .. n.kind, args = { need = n.need, have = n.have },
            }
        end
    end
    -- What stands in the way of a mod, under the table: its name, then why.
    for _, p in ipairs(problems) do
        rows[#rows + 1] = note(p.name, nil, { cut = "end" })
        rows[#rows + 1] = note(p.key, nil, { cut = "wrap", args = p.args })
    end
    local function any_chosen()
        for _, on in pairs(chosen) do
            if on then return true end
        end
        return false
    end
    buttons[#buttons + 1] = {
        id = "run", label = "ui.mods.import.run", help = "ui.mods.import.run.help",
        enabled = function() return editable() and any_chosen() end,
        activate = function()
            local ok, err = sh.mods.import_run()
            if not ok then
                sh.log("mods: import failed: " .. tostring(err))
            end
            import_state = "idle"
            rebuild()
            define_import()
            define_import_done()
            sh.menu.enter(IMPORT_DONE)
        end,
    }
    buttons[#buttons + 1] = {
        id = "cancel", label = "ui.mods.import.cancel", help = "ui.mods.import.cancel.help",
        activate = function()
            sh.mods.import_clear()
            import_state = "idle"
            define_import()
        end,
    }
end

local function import_pick(rows, buttons)
    rows[#rows + 1] = note("ui.mods.import.help", nil, { cut = "wrap" })
    rows[#rows + 1] = note("ui.mods.import.picking", nil, {
        value_tone = "accent", visible = function() return import_state == "picking" end,
    })
    rows[#rows + 1] = note("ui.mods.import.drop", nil, { mobile = false, cut = "wrap" })
    local dir = sh.mods.dir()
    rows[#rows + 1] = note("ui.mods.import.target")
    rows[#rows + 1] = note(dir ~= "" and dir or "<exe>/mods", nil, { cut = "middle" })
    local function can_pick() return editable() and import_state ~= "picking" end
    for _, kind in ipairs({ "folder", "zip" }) do
        if sh.mods.import_can(kind) then
            buttons[#buttons + 1] = {
                id = kind, label = "ui.mods.import." .. kind, help = "ui.mods.import." .. kind .. ".help",
                enabled = can_pick,
                activate = function()
                    if sh.mods.import_pick(kind) then
                        import_state = "picking"
                        define_import()
                    end
                end,
            }
        end
    end
end

define_import = function()
    local rows, buttons = {}, {}
    locked_note(rows)
    if import_state == "ready" then
        import_found(rows, buttons)
    else
        import_pick(rows, buttons)
    end
    buttons[#buttons + 1] = { id = "back", label = "ui.menu.back", help = "ui.options.back.help", back = true }
    sh.menu.define{
        id = IMPORT, title = "ui.mods.import.title", rows = rows, buttons = buttons,
        -- Dahlia in the intro movie's green light, turned to the rows; dark, as the table spans the window over it.
        background = {
            movie = "C1_20670", frame = 1830, align = "right", crop = { 0.3, 0.0, 1.0, 1.0 }, mirror = true,
            fade = 0.35, fade_y = 0.12, brightness = 0.32,
        },
        dense = true,
        on_open = function()
            if archive_opened then
                archive_opened = false
            elseif import_state ~= "picking" then
                sh.mods.import_clear()
            end
            import_state = sh.mods.import_poll()
            define_import()
        end,
        -- The dialog answers some frames later (a drop at any time): the page shows the scan once it is there.
        on_update = function()
            local state, changed = sh.mods.import_poll()
            if changed then
                import_state = state
                define_import()
            end
        end,
    }
end

-- The table's columns: the load order left of the name, the version, the authors (left out where the window is too
-- narrow), the state and the arrows that move a mod up and down the load order (widths in menu units).
local CELL_WIDTHS = { 22, 50, -72, 88, 14, 14 }
-- on_cell's columns of the two arrows (0 is the name's, i the cell i - 1).
local COLUMN_UP, COLUMN_DOWN = 5, 6
local CELLS_BEFORE = 1

-- The mod the bar's buttons act on: the row the cursor is on (or was last on).
local current

-- An archive of the mods folder the cursor is on instead (its path).
local current_archive

local function current_mod()
    return not current_archive and current and find(current) or nil
end

local function open_archive(path)
    if not editable() then return end
    sh.mods.import_scan(path)
    archive_opened = true
    import_state = "ready"
    define_import()
    sh.menu.enter(IMPORT)
end

local function main_buttons()
    local m = current_mod()
    local function can_edit()
        return editable() and current_mod() ~= nil
    end
    local buttons = {
        {
            kind = "submenu", id = "import", label = "ui.mods.import.run",
            help = built_editable and "ui.mods.import.help" or "ui.mods.locked", enabled = editable, submenu = IMPORT,
        },
        {
            id = "toggle", label = (m and m.enabled) and "ui.mods.disable" or "ui.mods.enable",
            help = built_editable and "ui.mods.enabled.help" or "ui.mods.locked", enabled = can_edit,
            activate = function()
                local cur = current_mod()
                if cur then
                    sh.mods.set_enabled(cur.id, not cur.enabled)
                    commit()
                end
            end,
        },
    }
    if current_archive then
        -- The archive's own import takes the place of the switch.
        buttons[2] = {
            id = "archive", label = "ui.mods.import.archive_open",
            help = built_editable and "ui.mods.archive.help" or "ui.mods.locked", enabled = editable,
            activate = function() open_archive(current_archive) end,
        }
    end
    if m then
        buttons[#buttons + 1] = {
            kind = "submenu", id = "details", label = "ui.mods.details", help = "ui.mods.details.help",
            submenu = "options.mods." .. m.id,
        }
    end
    buttons[#buttons + 1] = { id = "back", label = "ui.menu.back", help = "ui.options.back.help", back = true }
    return buttons
end

local function state_cell(m)
    local value, tone = state_value(m)
    if tone == "normal" then return value end
    return "@" .. tone .. ":" .. value
end

rebuild = function()
    built_editable = editable()
    local mods = sh.mods.list()
    if current and not find(current) then current = nil end
    local archives = sh.mods.import_archives()
    local archive_there = false
    for _, a in ipairs(archives) do
        archive_there = archive_there or a.path == current_archive
    end
    if not archive_there then current_archive = nil end
    if not current and #mods > 0 then current = mods[1].id end
    if #mods == 0 and #archives > 0 and not current_archive then current_archive = archives[1].path end
    local rows = {}
    locked_note(rows)
    if #mods == 0 and #archives == 0 then
        rows[#rows + 1] = note("ui.mods.none", nil, { cut = "wrap" })
        local dir = sh.mods.dir()
        -- A path reads left to right in a right-to-left language too: left-to-right marks keep its slashes in place.
        local lrm = "\u{200E}"
        rows[#rows + 1] = note(lrm .. (dir ~= "" and dir or "<exe>/mods") .. lrm, nil, { cut = "middle" })
    else
        rows[#rows + 1] = {
            kind = "header", id = "columns", label = "ui.mods.col.name",
            cells = { "#", "ui.mods.version", "ui.mods.col.authors", "ui.mods.col.state", "", "" },
            cell_widths = CELL_WIDTHS, cells_before = CELLS_BEFORE,
        }
    end
    for i, m in ipairs(mods) do
        mod_menu(m)
        local id = m.id
        rows[#rows + 1] = {
            kind = "submenu", id = "mod." .. id, label = m.name, cut = "end", submenu = "options.mods." .. id,
            cells = {
                tostring(i), m.version ~= "" and m.version or "-",
                #m.authors > 0 and table.concat(m.authors, ", ") or "-", state_cell(m),
                (built_editable and move_steps(id, -1, mods)) and "@move_up" or "",
                (built_editable and move_steps(id, 1, mods)) and "@move_down" or "",
            },
            cell_widths = CELL_WIDTHS, cells_before = CELLS_BEFORE,
            help = built_editable and "ui.mods.row.help" or "ui.mods.locked",
            -- Left / Right on the row, or its arrows, move it; a click elsewhere on it opens its details.
            step = function(dir) move(id, dir) end,
            on_cell = function(column)
                if column == COLUMN_UP and move_steps(id, -1) then
                    move(id, -1)
                    return true
                end
                if column == COLUMN_DOWN and move_steps(id, 1) then
                    move(id, 1)
                    return true
                end
                return false
            end,
            on_select = function()
                if current ~= id or current_archive then
                    current, current_archive = id, nil
                    rebuild()
                end
            end,
        }
    end
    for i, a in ipairs(archives) do
        local path = a.path
        rows[#rows + 1] = {
            kind = "action", id = "archive." .. i, label = a.name ~= "" and a.name or a.file, cut = "end",
            cells = {
                "", a.version ~= "" and a.version or "-", a.name ~= "" and a.file or "-",
                a.usable and "@accent:ui.mods.import.run" or "@warning:ui.mods.import.short.invalid", "", "",
            },
            cell_widths = CELL_WIDTHS, cells_before = CELLS_BEFORE,
            help = built_editable and "ui.mods.archive.help" or "ui.mods.locked", enabled = editable,
            activate = function() open_archive(path) end,
            on_select = function()
                if current_archive ~= path then
                    current_archive = path
                    rebuild()
                end
            end,
        }
    end
    restart_rows(rows)
    -- The version a mod's "min_engine_version" is compared with; a name and a number, the same in every language.
    rows[#rows + 1] = note("Silent Hill PC " .. sh.engine.version)
    -- add_page keeps the link in "options" whatever order the files run in (options.lua sorts after this file) and
    -- when a mod defines "options" again; links other mods add to "options.mods.<id>" survive these rebuilds too.
    sh.menu.add_page{
        parent = "options", id = "options.mods", link_id = "mods", title = "ui.mods.title",
        label = "ui.mods.title", help = "ui.mods.help", rows = rows, buttons = main_buttons(),
        -- Dahlia in the church, from the intro movie (the details and the import's answer are drawn over it); dark,
        -- as the table spans the window over it.
        background = {
            movie = "C1_20670", frame = 525, align = "right", crop = { 0.05, 0.0, 0.8, 1.0 },
            fade = 0.35, fade_y = 0.12, brightness = 0.32,
        },
        dense = true,
        -- The same Options tree serves the title and the pause menu: the rows follow where it was opened from.
        -- Built again on every visit: the rows follow where Options was opened from, and mods imported meanwhile (the
        -- console's modimport) show.
        on_open = function()
            rebuild()
        end,
        leave_confirm = function()
            if changed and editable() and sh.mods.restart_pending() then
                return "ui.mods.restart_now"
            end
        end,
        on_leave = function(yes)
            changed = false
            if yes then
                local ok, err = sh.mods.restart()
                if not ok then
                    sh.log("mods: cannot restart: " .. tostring(err))
                end
            end
        end,
    }
end

rebuild()
define_import()

-- Mod Options: the pages mods add with sh.menu.add_page{ parent = "options", ... } are linked here (the engine
-- moves them off the Options root), one row per mod page in load order. Unlike the Mods screen it works in play.
-- Defined once every file ran, and only when a mod added a page: the Options root has no row to spare for an
-- empty one.
sh.menu.after_load(function()
    if sh.menu.page_count("options.mod_options") == 0 then
        return
    end
    sh.menu.add_page{
        parent = "options", id = "options.mod_options", link_id = "mod_options", title = "ui.mod_options.title",
        label = "ui.mod_options.title", help = "ui.mod_options.help", rows = {},
    }
end)
