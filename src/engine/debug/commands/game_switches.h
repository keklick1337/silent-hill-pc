// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Switches and entry points of other modules that the console commands drive and that have no header of their
// own. Each is declared with the linkage of its definition; the owning module is named beside it.

#pragma once

// engine/app/loop/main_loop.cpp: the cheats and developer views of the running game.
extern int g_cheatNoclip;
extern int g_cheatUnseen;
extern int g_freeCameraOn;
extern int g_animInspectOn;
extern int g_animInspectKeyframe;
extern int g_animInspectKeyframeCount;
extern int g_cheatGodMode;
extern int g_cheatEndlessAmmo;
extern int g_turboOn;
extern int g_movieClockDiscard;

// engine/app/control_scheme.cpp
extern int g_devControlsAllowed;

// engine/inventory/game/item_stage.cpp: how the inventory shows its items.
extern int g_inventoryItemsSquare;
extern int g_inventoryItemHeightPct;
extern int g_inventoryRingShiftY;
extern int g_inventoryHeldShiftY;
extern int g_inventorySideDim;

// engine/runtime/cell_stream_runtime.cpp
extern int g_collisionNearCellsOnly;

// The door fade's step, the loads' pace and the third-person orbit.
extern int g_doorFadeStep;
extern int g_fastBlockingLoads;
extern int g_TpsCamYaw;

extern "C" {

// engine/app/gameflow/map_load_host.cpp: the loading screen's timing.
int Pc_LoadScreenHoldFrames(void);
void Pc_LoadScreenHoldFramesSet(int frames);
int Pc_LoadScreenPaceVblanks(void);
void Pc_LoadScreenPaceVblanksSet(int vblanks);
int Pc_LoadScreenMinVblanks(void);
void Pc_LoadScreenMinVblanksSet(int vblanks);

// engine/gameflow/game/title_host.cpp: a New Game on a map, run between frames (0: refused now).
int Pc_MapWarp_Request(int map);

}  // extern "C"

// ui/screens/options_screen.cpp; weak so the tools link without the Options screen.
extern "C" int Pc_Options_OpenFromConsole(const char* page) __attribute__((weak));
