-- The ESC pause menu. Every `native` is registered by src/ui/pause/pause_menu.cpp: the action runs
-- the row, and the visible / enabled predicate of the same name decides whether it shows and is selectable
-- (SAVE shows only with save_anywhere, and is greyed during a boss fight).
-- A mod adds a row with sh.menu.append_rows("pause", { ... }).

sh.menu.define{
    id = "pause",
    title = "ui.pause.paused",
    rows = {
        { id = "continue", label = "ui.pause.continue",      native = "pause.continue" },
        { id = "debug",    label = "ui.pause.debug_options", native = "pause.debug" },
        { id = "save",     label = "ui.pause.save",          native = "pause.save" },
        { id = "load",     label = "ui.pause.load",          native = "pause.load" },
        -- The reference shows keys and pad buttons: a phone or tablet plays with its on-screen controls.
        { id = "controls", label = "ui.pause.controls",      native = "pause.controls", mobile = false },
        { id = "option",   label = "ui.pause.option",        native = "pause.option" },
        -- The same page as Options > Achievements (gamedata/menus/achievements.lua), opened over the pause in the
        -- Options look; hidden while achievements are off.
        { id = "achievements", label = "ui.pause.achievements", native = "pause.achievements" },
        { id = "exit",     label = "ui.pause.exit",          native = "pause.exit",
          confirm = "ui.pause.return_to_title" },
    },
}
