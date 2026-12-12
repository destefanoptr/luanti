// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <string>

// Client-side "totem counter": a small HUD that shows how many Totems of
// Undying the local player carries and how many totems were used ("pops").
// The item name and the sound name are the ones used by Mineclonia (and
// MineClone2), so this works on public servers of those games without a
// server-side mod.
namespace totem_counter {

// Item that is counted and highlighted in inventories.
static constexpr const char *ITEM_NAME = "mcl_totems:totem";

// Sound that Mineclonia plays when a totem is consumed. It is positional, so
// a pop of the local player's totem is the sound the closest to the player.
static constexpr const char *SOUND_NAME = "mcl_totems_totem";

inline bool isTotemItem(const std::string &name)
{
	return name == ITEM_NAME;
}

} // namespace totem_counter
