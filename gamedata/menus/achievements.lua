-- The Achievements page (menu "achievements"), opened from the pause menu and from Options: every achievement of the
-- game and of the active mods (sh.achievement.list(), the base game first, then each mod under its name), its badge
-- (grey while it is not earned), title and points; the selected one large in the panel beside the list with what earns
-- it and its counter. Built again each time it opens. Texts: gamedata/text/<lang>/achievements.json.

local PAGE = "achievements"
local define

-- Harry stepping out of the crashed jeep, from the opening movie (no other page uses it), on the right behind the
-- panel of the selected achievement; brighter than the Options pages' stills, the film being grey fog.
local BACKGROUND = {
    movie = "M1_03500", frame = 300, align = "right", crop = { 0.15, 0.0, 0.95, 1.0 },
    fade = 0.4, fade_y = 0.12, brightness = 0.55,
}

local function mod_name(owner)
    for _, m in ipairs(sh.mods.list()) do
        if m.id == owner then
            return m.name ~= "" and m.name or owner
        end
    end
    return owner
end

local function entry_row(a)
    local secret = a.hidden and not a.unlocked
    local row = {
        kind = "action",
        id = "ach." .. a.owner .. ":" .. a.name,
        label = secret and "ui.achievements.hidden.title" or a.title,
        detail = secret and "ui.achievements.hidden.text" or a.text,
        picture = a.badge ~= "" and a.badge or nil,
        picture_grey = not a.unlocked,
        cells = { a.unlocked and "@check" or "", "ui.achievements.points" },
        cell_widths = { 12, 56 },
        args = { points = tostring(a.points) },
        cut = "end",
        activate = function() end,
    }
    if a.target > 0 then
        -- A counter: a thin bar under the title, how far it is beside it (the check mark once it is earned).
        row.progress = a.progress / a.target
        row.progress_text = a.progress .. " / " .. a.target
        if not a.unlocked then
            row.cells[1] = a.progress .. "/" .. a.target
            row.cell_widths[1] = 48
        end
    end
    return row
end

-- Within each set (the list keeps the sets together): the earned ones first, the latest on top; then those under way,
-- the nearest to done first; then the rest in the set's own order.
local function sorted(list)
    local set_of, rank = {}, {}
    for i, a in ipairs(list) do
        if set_of[a.owner] == nil then set_of[a.owner] = i end
        rank[a] = i
    end
    local function stage(a)
        if a.unlocked then return 0 end
        if a.target > 0 and a.progress > 0 then return 1 end
        return 2
    end
    table.sort(list, function(x, y)
        if x.owner ~= y.owner then return set_of[x.owner] < set_of[y.owner] end
        local sx, sy = stage(x), stage(y)
        if sx ~= sy then return sx < sy end
        if sx == 0 and x.time ~= y.time then return x.time > y.time end
        if sx == 1 then
            local fx, fy = x.progress / x.target, y.progress / y.target
            if fx ~= fy then return fx > fy end
        end
        return rank[x] < rank[y]
    end)
    return list
end

define = function()
    local totals = sh.achievement.totals()
    local percent = totals.total > 0 and math.floor(totals.unlocked * 100 / totals.total) or 0
    local rows = {
        {
            -- The whole set at a glance, as a store's achievements page heads it: the count, the points, the percent
            -- and a bar across the row.
            kind = "info", id = "summary", label = "ui.achievements.summary",
            cells = { "ui.achievements.points", "ui.achievements.percent" },
            cell_widths = { 96, 40 },
            args = {
                unlocked = tostring(totals.unlocked), total = tostring(totals.total),
                points = totals.points .. " / " .. totals.points_total, percent = tostring(percent),
            },
            progress = totals.total > 0 and totals.unlocked / totals.total or 0,
        },
    }
    local owner
    for _, a in ipairs(sorted(sh.achievement.list())) do
        if a.owner ~= owner then
            owner = a.owner
            rows[#rows + 1] = {
                kind = "header", id = "group." .. owner,
                label = owner == "silenthill" and "ui.achievements.group.base" or mod_name(owner),
            }
        end
        rows[#rows + 1] = entry_row(a)
    end
    if totals.total == 0 then
        rows[#rows + 1] = { kind = "info", id = "none", small = true, label = "ui.achievements.none" }
    end
    sh.menu.define{
        id = PAGE,
        title = "ui.achievements.title",
        preview = true,
        rows = rows,
        -- Its own still in Options; over the pause menu the page shows the game behind it instead.
        background = BACKGROUND,
        buttons = {
            { id = "back", label = "ui.menu.back", help = "ui.achievements.back.help", back = true },
            {
                id = "reset", label = "ui.achievements.reset", help = "ui.options.achievements_reset.help",
                confirm = "ui.options.achievements_reset.confirm",
                -- Built again at once, so the page shows the zeros.
                activate = function()
                    sh.achievement.reset()
                    define()
                end,
            },
        },
        on_open = function() define() end,
    }
end

define()
