// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

// Client-side "shield status": a small tag next to the nametag of the other
// players. The tag is green and says "shield" while the player carries a
// usable shield. It is red and says "no shield" for a few seconds after an axe
// disables the shield of that player.
//
// Only data that the server sends to every client is used, so this works on
// any server that runs Mineclonia without a server-side mod:
//  - Mineclonia attaches an entity called "mcl_shields:shield_entity" to a
//    player for each shield that the player holds (hand or offhand).
//  - When an axe disables a shield, Mineclonia plays "default_tool_breaks" on
//    the player object (see mcl_shields.disable_player_shield).
namespace shield_status {

// Entity that Mineclonia attaches to a player for each carried shield.
static constexpr const char *ENTITY_NAME_PREFIX = "mcl_shields:shield";

// Sound that Mineclonia plays on the player object when an axe disables the
// shield of that player.
static constexpr const char *DISABLE_SOUND = "default_tool_breaks";

// Seconds a shield stays disabled after an axe hit. Mineclonia uses 5 seconds,
// like Minecraft.
static constexpr float DISABLE_SECONDS = 5.0f;

enum class Status {
	// Nothing to show: the player has no shield.
	None,
	// The player carries a shield that can block.
	Ready,
	// The shield of the player was disabled by an axe.
	Disabled,
};

} // namespace shield_status
