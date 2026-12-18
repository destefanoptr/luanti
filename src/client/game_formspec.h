// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (C) 2024 cx384

#pragma once

#include <memory>
#include <string>
#include "irr_v3d.h"
#include "scripting_pause_menu.h"

class Client;
class RenderingEngine;
class InputHandler;
class GUIFormSpecMenu;
class SpotifyClient;

/*
This object intend to contain the core fromspec functionality.
It includes:
  - methods to show specific formspec menus
  - storing the opened fromspec
  - handling fromspec related callbacks
 */
struct GameFormSpec
{
	GameFormSpec();
	~GameFormSpec();

	void init(Client *client, RenderingEngine *rendering_engine, InputHandler *input);

	void showFormSpec(const std::string &formspec, const std::string &formname);
	void showCSMFormSpec(const std::string &formspec, const std::string &formname);
	// Used by the Lua pause menu environment to show formspecs.
	// Currently only used for the in-game settings menu.
	void showPauseMenuFormSpec(const std::string &formspec, const std::string &formname);
	void showNodeFormspec(const std::string &formspec, const v3s16 &nodepos);
	/// If `!fs_override`: Uses `player->inventory_formspec`.
	/// If ` fs_override`: Uses a temporary formspec until an update is received.
	void showPlayerInventory(const std::string *fs_override);
	void showDeathFormspecLegacy();
	// Shows the hardcoded "main" pause menu.
	// If preserve_focus is true, the current focus is kept (used when only
	// the Spotify panel state changed).
	void showPauseMenu(bool preserve_focus = false);
	// Shows the Spotify account/login form.
	void showSpotifyFormspec();
	// Shows the settings of the client-side armor HUD.
	void showArmorHudFormspec();
	// Shows the settings of the client-side totem counter.
	void showTotemCounterFormspec();
	// Shows the client-side waypoints menu.
	void showWaypointsFormspec();
	// Shows the client-side Minecraft skin selector.
	void showSkinFormspec();

	void update();
	void disableDebugView();

	bool handleCallbacks();
	void reset();

	// Requests and actions triggered by the Spotify pause menu.
	void openSpotifySetup() { m_spotify_setup_requested = true; }
	void returnToPauseMenu() { m_spotify_back_requested = true; }
	void spotifySetClientId(const std::string &client_id);
	void spotifyBeginAuth(const std::string &client_id);
	void spotifyCompleteAuth(const std::string &pasted);
	void spotifyDisconnect();
	void spotifyPlayPause();
	void spotifyNext();
	void spotifyPrevious();

#ifdef __ANDROID__
	// Returns false if no formspec open
	bool handleAndroidUIInput();
#endif

private:
	Client *m_client = nullptr;
	RenderingEngine *m_rendering_engine = nullptr;
	InputHandler *m_input = nullptr;
	std::unique_ptr<PauseMenuScripting> m_pause_script;
	std::unique_ptr<SpotifyClient> m_spotify;
	bool m_spotify_setup_requested = false;
	bool m_spotify_back_requested = false;

	/// The currently open formspec that is not a submenu of the pause menu
	/// FIXME: Layering is already managed by `GUIModalMenu` (`g_menumgr`), hence this
	/// variable should be removed in long-term.
	GUIFormSpecMenu *m_formspec = nullptr;

	// Selected waypoint (0-based), kept when the menu is redrawn.
	int m_waypoint_selection = -1;

	// Current page of the skin selector.
	int m_skin_page = 0;

	bool handleEmptyFormspec(const std::string &formspec, const std::string &formname);

	void deleteFormspec();
};
