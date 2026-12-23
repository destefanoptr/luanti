// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (C) 2010-2013 celeron55, Perttu Ahola <celeron55@gmail.com>

#include "game_formspec.h"

#include <IAnimatedMesh.h>
#include <cctype>
#include <iomanip>
#include <iterator>
#include <optional>
#include <vector>

#include "gettext.h"
#include "nodemetadata.h"
#include "renderingengine.h"
#include "client.h"
#include "client/client_skins.h"
#include "client/client_waypoints.h"
#include "scripting_client.h"
#include "cpp_api/s_client_common.h"
#include "clientmap.h"
#include "gui/guiFormSpecMenu.h"
#include "gui/mainmenumanager.h"
#include "gui/touchcontrols.h"
#include "gui/touchscreeneditor.h"
#include "gui/guiPasswordChange.h"
#include "gui/guiPasswordChange.h"
#include "gui/guiOpenURL.h"
#include "gui/guiVolumeChange.h"
#include "localplayer.h"
#include "spotify.h"
#include "util/string.h"

/*
	Text input system
*/

struct TextDestNodeMetadata : public TextDest
{
	TextDestNodeMetadata(v3s16 p, Client *client)
	{
		m_p = p;
		m_client = client;
	}
	void gotText(const StringMap &fields)
	{
		m_client->sendNodemetaFields(m_p, "", fields);
	}

	v3s16 m_p;
	Client *m_client;
};

struct TextDestPlayerInventory : public TextDest
{
	TextDestPlayerInventory(Client *client)
	{
		m_client = client;
		m_formname.clear();
	}
	TextDestPlayerInventory(Client *client, const std::string &formname)
	{
		m_client = client;
		m_formname = formname;
	}
	void gotText(const StringMap &fields)
	{
		m_client->sendInventoryFields(m_formname, fields);
	}

	Client *m_client;
};

struct LocalScriptingFormspecHandler : public TextDest
{
	LocalScriptingFormspecHandler(const std::string &formname, ScriptApiClientCommon *script)
	{
		m_formname = formname;
		m_script = script;
	}

	void gotText(const StringMap &fields)
	{
		m_script->on_formspec_input(m_formname, fields);
	}

	ScriptApiClientCommon *m_script = nullptr;
};

// Choices of the armor HUD settings. The labels are what the player sees in
// the dropdowns, the values are what is stored in minetest.conf.
static const char *const ARMOR_HUD_DURABILITY_VALUES[] = {
	"points", "percent", "off"};
static const char *const ARMOR_HUD_POSITION_VALUES[] = {
	"above_hotbar", "left_of_hotbar", "right_of_hotbar", "top_left",
	"top_right", "bottom_left", "bottom_right"};
static const char *const ARMOR_HUD_ORIENTATION_VALUES[] = {
	"vertical", "horizontal"};

static std::vector<std::string> armorHudDurabilityLabels()
{
	return {
		// TRANSLATORS: Armor HUD durability display mode
		strgettext("Numbers"),
		strgettext("Percentages"),
		// TRANSLATORS: Armor HUD durability display mode, no text
		strgettext("Hidden"),
	};
}

static std::vector<std::string> armorHudPositionLabels()
{
	return {
		strgettext("Above hotbar"),
		strgettext("Left of hotbar"),
		strgettext("Right of hotbar"),
		strgettext("Top left"),
		strgettext("Top right"),
		strgettext("Bottom left"),
		strgettext("Bottom right"),
	};
}

static std::vector<std::string> armorHudOrientationLabels()
{
	return {
		strgettext("Vertical"),
		strgettext("Horizontal"),
	};
}

static int findChoice(const std::string &value, const char *const values[],
		size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (value == values[i])
			return (int)i;
	}
	return -1;
}

// Stores the dropdown choice selected in the formspec.
static void applyChoice(const StringMap &fields, const std::string &key,
		const std::vector<std::string> &labels, const char *const values[],
		size_t count)
{
	auto it = fields.find(key);
	if (it == fields.end())
		return;
	for (size_t i = 0; i < count && i < labels.size(); i++) {
		if (it->second == labels[i]) {
			g_settings->set(key, values[i]);
			return;
		}
	}
}

static std::string joinLabels(const std::vector<std::string> &labels)
{
	std::string result;
	for (const auto &label : labels) {
		if (!result.empty())
			result += ",";
		result += label;
	}
	return result;
}

static std::string trimWaypointName(std::string name)
{
	const std::string whitespace = " \t\r\n";
	size_t first = name.find_first_not_of(whitespace);
	if (first == std::string::npos)
		return "";
	size_t last = name.find_last_not_of(whitespace);
	return name.substr(first, last - first + 1);
}

static std::string escapeFormspecText(const std::string &text)
{
	std::string out = text;
	str_formspec_escape(out);
	return out;
}

static std::string truncateUtf8(const std::string &text, size_t max_bytes)
{
	if (text.size() <= max_bytes)
		return text;
	size_t len = max_bytes;
	while (len > 0 && len < text.size() &&
			((unsigned char)text[len] & 0xC0) == 0x80)
		--len;
	return text.substr(0, len) + "...";
}

struct ArmorHudFormspecHandler : public TextDest
{
	ArmorHudFormspecHandler()
	{
		m_formname = "MT_ARMOR_HUD";
	}

	void gotText(const StringMap &fields)
	{
		// A checkbox value is only included in the fields when the checkbox is
		// toggled (see GUIFormSpecMenu), not on a plain submit, so remember it
		// until the Save button is pressed.
		auto enabled_it = fields.find("armor_hud_enabled");
		if (enabled_it != fields.end())
			m_enabled = enabled_it->second == "true";

		// The form is only saved when the Save button is pressed.
		if (fields.find("btn_armor_hud_save") == fields.end())
			return;

		if (m_enabled.has_value())
			g_settings->setBool("armor_hud_enabled", *m_enabled);

		applyChoice(fields, "armor_hud_durability", armorHudDurabilityLabels(),
				ARMOR_HUD_DURABILITY_VALUES, std::size(ARMOR_HUD_DURABILITY_VALUES));
		applyChoice(fields, "armor_hud_position", armorHudPositionLabels(),
				ARMOR_HUD_POSITION_VALUES, std::size(ARMOR_HUD_POSITION_VALUES));
		applyChoice(fields, "armor_hud_orientation", armorHudOrientationLabels(),
				ARMOR_HUD_ORIENTATION_VALUES, std::size(ARMOR_HUD_ORIENTATION_VALUES));
	}

private:
	// Checkbox state from the last toggle, if the player touched it.
	std::optional<bool> m_enabled;
};

struct TotemCounterFormspecHandler : public TextDest
{
	TotemCounterFormspecHandler()
	{
		m_formname = "MT_TOTEM_COUNTER";
	}

	void gotText(const StringMap &fields)
	{
		// A checkbox value is only included in the fields when the checkbox is
		// toggled, so remember it until the Save button is pressed.
		auto enabled_it = fields.find("totem_counter_enabled");
		if (enabled_it != fields.end())
			m_enabled = enabled_it->second == "true";

		if (fields.find("btn_totem_counter_save") == fields.end())
			return;

		if (m_enabled.has_value())
			g_settings->setBool("totem_counter_enabled", *m_enabled);

		applyChoice(fields, "totem_counter_position", armorHudPositionLabels(),
				ARMOR_HUD_POSITION_VALUES, std::size(ARMOR_HUD_POSITION_VALUES));
	}

private:
	// Checkbox state from the last toggle, if the player touched it.
	std::optional<bool> m_enabled;
};

struct WaypointFormspecHandler : public TextDest
{
	WaypointFormspecHandler(Client *client, int *selection) :
		m_client(client), m_selection(selection)
	{
		m_formname = "MT_WAYPOINTS";
	}

	void gotText(const StringMap &fields) override
	{
		ClientWaypoints *waypoints = m_client->getClientWaypoints();
		if (!waypoints)
			return;

		// A checkbox only sends its own field; keep the menu open.
		auto it = fields.find("wp_enabled");
		if (it != fields.end()) {
			waypoints->setEnabled(it->second == "true");
			return;
		}

		// Clicking a row in the list sends the selection as "CHG:<index>".
		it = fields.find("wp_list");
		if (it != fields.end()) {
			std::string value = it->second;
			size_t colon = value.find(':');
			if (colon != std::string::npos)
				value = value.substr(colon + 1);
			if (!value.empty())
				*m_selection = mystoi(value) - 1;
			if (fields.size() == 1)
				return;
		}

		bool changed = false;
		if (fields.find("btn_wp_add") != fields.end()) {
			std::string name;
			auto name_it = fields.find("wp_name");
			if (name_it != fields.end())
				name = trimWaypointName(name_it->second);
			if (name.size() > 64)
				name.resize(64);
			if (name.empty())
				name = "Waypoint " + std::to_string(waypoints->getAll().size() + 1);

			// The RGB picker sends the three channels as "R,G,B".
			std::string color = "#FF5050FF";
			auto rgb_it = fields.find("wp_rgb");
			if (rgb_it != fields.end()) {
				std::vector<std::string> rgb = split(rgb_it->second, ',');
				if (rgb.size() == 3) {
					int r = mystoi(rgb[0]);
					int g = mystoi(rgb[1]);
					int b = mystoi(rgb[2]);
					r = std::max(0, std::min(255, r));
					g = std::max(0, std::min(255, g));
					b = std::max(0, std::min(255, b));
					color = encodeHexColorString(video::SColor(255,
							(u8)r, (u8)g, (u8)b));
				}
			}

			LocalPlayer *player = m_client->getEnv().getLocalPlayer();
			if (player) {
				v3f pos = player->getPosition() / BS;
				if (waypoints->add(name, pos, color)) {
					*m_selection = (int)waypoints->getAll().size() - 1;
					changed = true;
				}
			}
		} else if (fields.find("btn_wp_del") != fields.end()) {
			if (*m_selection >= 0)
				changed = waypoints->remove(*m_selection);
			if (*m_selection >= (int)waypoints->getAll().size())
				*m_selection = (int)waypoints->getAll().size() - 1;
		} else if (fields.find("btn_wp_vis") != fields.end()) {
			if (*m_selection >= 0)
				changed = waypoints->toggleVisible(*m_selection);
		} else if (fields.find("btn_wp_clear") != fields.end()) {
			waypoints->clear();
			*m_selection = -1;
			changed = true;
		}

		if (changed)
			g_gamecallback->openWaypoints();
	}

private:
	Client *m_client;
	int *m_selection;
};

struct SkinFormspecHandler : public TextDest
{
	SkinFormspecHandler(ClientSkins *skins, int *page) :
		m_skins(skins), m_page(page)
	{
		m_formname = "MT_SKINS";
	}

	void gotText(const StringMap &fields) override
	{
		if (!m_skins)
			return;

		if (fields.find("btn_skin_reset") != fields.end()) {
			m_skins->reset();
			*m_page = 0;
			g_gamecallback->openSkinMenu();
			return;
		}

		if (fields.find("btn_skin_refresh") != fields.end()) {
			m_skins->refresh();
			*m_page = 0;
			g_gamecallback->openSkinMenu();
			return;
		}

		if (fields.find("btn_skin_prev") != fields.end()) {
			if (*m_page > 0)
				(*m_page)--;
			g_gamecallback->openSkinMenu();
			return;
		}

		if (fields.find("btn_skin_next") != fields.end()) {
			(*m_page)++;
			g_gamecallback->openSkinMenu();
			return;
		}

		for (const auto &kv : fields) {
			const std::string &name = kv.first;
			if (name.rfind("btn_skin_", 0) != 0)
				continue;
			std::string number = name.substr(9);
			if (number.empty())
				continue;

			std::size_t index = 0;
			bool valid = true;
			for (char c : number) {
				if (!std::isdigit((unsigned char)c)) {
					valid = false;
					break;
				}
				index = index * 10 + (std::size_t)(c - '0');
				if (index > 100000)
					break;
			}
			if (!valid)
				continue;

			if (m_skins->equipIndex(index))
				g_gamecallback->openSkinMenu();
			return;
		}
	}

private:
	ClientSkins *m_skins = nullptr;
	int *m_page = nullptr;
};

struct HardcodedPauseFormspecHandler : public TextDest
{
	explicit HardcodedPauseFormspecHandler(GameFormSpec *form) : m_form(form)
	{
		m_formname = "MT_PAUSE_MENU";
	}

	void gotText(const StringMap &fields)
	{
		// Toggling the checkbox only sends this field, the menu stays open and
		// the checkbox keeps its new state on its own.
		auto fullbright_it = fields.find("fullbright");
		if (fullbright_it != fields.end()) {
			g_settings->setBool("fullbright", fullbright_it->second == "true");
			return;
		}

		auto zoom_it = fields.find("zoom_unrestricted");
		if (zoom_it != fields.end()) {
			g_settings->setBool("zoom_unrestricted", zoom_it->second == "true");
			return;
		}

		// Same for the FOV effects sent by the game or server (sprinting,
		// speed potions, ...).
		auto fov_effects_it = fields.find("fov_effects_enabled");
		if (fov_effects_it != fields.end()) {
			g_settings->setBool("fov_effects_enabled",
					fov_effects_it->second == "true");
			return;
		}

		// Same for the shield status tags next to the player names.
		auto shield_it = fields.find("shield_status_enabled");
		if (shield_it != fields.end()) {
			g_settings->setBool("shield_status_enabled", shield_it->second == "true");
			return;
		}

		// Same for the yellow saturation squares behind the hunger bar.
		auto saturation_it = fields.find("saturation_hud_enabled");
		if (saturation_it != fields.end()) {
			g_settings->setBool("saturation_hud_enabled",
					saturation_it->second == "true");
			return;
		}

		// Same for the hitboxes of the entities (show_entity_hitboxes).
		auto hitboxes_it = fields.find("show_entity_hitboxes");
		if (hitboxes_it != fields.end()) {
			g_settings->setBool("show_entity_hitboxes",
					hitboxes_it->second == "true");
			return;
		}

		// Same for hiding the hitboxes that cannot turn red.
		auto only_target_it = fields.find("show_entity_hitboxes_only_target");
		if (only_target_it != fields.end()) {
			g_settings->setBool("show_entity_hitboxes_only_target",
					only_target_it->second == "true");
			return;
		}

		// Same for the block-like borders around the cobwebs.
		auto cobweb_it = fields.find("show_cobweb_borders");
		if (cobweb_it != fields.end()) {
			g_settings->setBool("show_cobweb_borders",
					cobweb_it->second == "true");
			return;
		}

		// Same for the light motion blur (motion_blur).
		auto motion_blur_it = fields.find("motion_blur");
		if (motion_blur_it != fields.end()) {
			g_settings->setBool("motion_blur",
					motion_blur_it->second == "true");
			return;
		}

		// Same for the camera tilt when taking damage.
		auto damage_tilt_it = fields.find("damage_tilt_enabled");
		if (damage_tilt_it != fields.end()) {
			g_settings->setBool("damage_tilt_enabled",
					damage_tilt_it->second == "true");
			return;
		}

		// Same for the closed captions with direction arrows.
		auto captions_it = fields.find("closed_captions");
		if (captions_it != fields.end()) {
			g_settings->setBool("closed_captions",
					captions_it->second == "true");
			return;
		}

		if (fields.find("btn_settings") != fields.end()) {
			g_gamecallback->openSettings();
			return;
		}

		if (fields.find("btn_armor_hud") != fields.end()) {
			g_gamecallback->openArmorHudSettings();
			return;
		}

		if (fields.find("btn_totem_counter") != fields.end()) {
			g_gamecallback->openTotemCounterSettings();
			return;
		}

		if (fields.find("btn_waypoints") != fields.end()) {
			g_gamecallback->openWaypoints();
			return;
		}

		if (fields.find("btn_sound") != fields.end()) {
			g_gamecallback->changeVolume();
			return;
		}

		if (fields.find("btn_exit_menu") != fields.end()) {
			g_gamecallback->disconnect();
			return;
		}

		if (fields.find("btn_exit_os") != fields.end()) {
			g_gamecallback->exitToOS();
#ifndef __ANDROID__
			RenderingEngine::get_raw_device()->closeDevice();
#endif
			return;
		}

		if (fields.find("btn_change_password") != fields.end()) {
			g_gamecallback->changePassword();
			return;
		}

		if (fields.find("btn_spotify_connect") != fields.end() ||
				fields.find("btn_spotify_setup") != fields.end()) {
			m_form->openSpotifySetup();
			return;
		}

		if (fields.find("btn_spotify_prev") != fields.end()) {
			m_form->spotifyPrevious();
			return;
		}

		if (fields.find("btn_spotify_playpause") != fields.end()) {
			m_form->spotifyPlayPause();
			return;
		}

		if (fields.find("btn_spotify_next") != fields.end()) {
			m_form->spotifyNext();
			return;
		}
	}

	GameFormSpec *m_form = nullptr;
};

struct SpotifyFormspecHandler : public TextDest
{
	explicit SpotifyFormspecHandler(GameFormSpec *form) : m_form(form)
	{
		m_formname = "MT_SPOTIFY";
	}

	void gotText(const StringMap &fields) override
	{
		auto client_it = fields.find("spotify_client_id");
		auto redirect_it = fields.find("spotify_redirect");

		if (fields.find("btn_spotify_login") != fields.end()) {
			m_form->spotifyBeginAuth(client_it != fields.end()
					? client_it->second : "");
			return;
		}

		if (fields.find("btn_spotify_finish") != fields.end()) {
			if (client_it != fields.end())
				m_form->spotifySetClientId(client_it->second);
			m_form->spotifyCompleteAuth(redirect_it != fields.end()
					? redirect_it->second : "");
			return;
		}

		if (fields.find("btn_spotify_disconnect") != fields.end()) {
			m_form->spotifyDisconnect();
			return;
		}

		if (fields.find("btn_spotify_back") != fields.end()) {
			m_form->returnToPauseMenu();
			return;
		}
	}

	GameFormSpec *m_form = nullptr;
};

struct LegacyDeathFormspecHandler : public TextDest
{
	LegacyDeathFormspecHandler(Client *client)
	{
		m_formname = "MT_DEATH_SCREEN";
		m_client = client;
	}

	void gotText(const StringMap &fields)
	{
		if (fields.find("quit") != fields.end())
			m_client->sendRespawnLegacy();
	}

	Client *m_client = nullptr;
};

/* Form update callback */

class NodeMetadataFormSource: public IFormSource
{
public:
	NodeMetadataFormSource(ClientMap *map, v3s16 p):
		m_map(map),
		m_p(p)
	{
	}
	const std::string &getForm() const
	{
		static const std::string empty_string = "";
		NodeMetadata *meta = m_map->getNodeMetadata(m_p);

		if (!meta)
			return empty_string;

		return meta->getString("formspec");
	}

	virtual std::string resolveText(const std::string &str)
	{
		NodeMetadata *meta = m_map->getNodeMetadata(m_p);

		if (!meta)
			return str;

		return meta->resolveString(str);
	}

	ClientMap *m_map;
	v3s16 m_p;
};

class PlayerInventoryFormSource: public IFormSource
{
public:
	PlayerInventoryFormSource(Client *client):
		m_client(client)
	{
	}

	const std::string &getForm() const
	{
		LocalPlayer *player = m_client->getEnv().getLocalPlayer();

		if (!player->inventory_formspec_override.empty())
			return player->inventory_formspec_override;

		return player->inventory_formspec;
	}

	Client *m_client;
};


//// GameFormSpec

GameFormSpec::GameFormSpec() = default;

GameFormSpec::~GameFormSpec()
{
	reset();
}

void GameFormSpec::init(Client *client, RenderingEngine *rendering_engine, InputHandler *input)
{
	m_client = client;
	m_rendering_engine = rendering_engine;
	m_input = input;
	m_pause_script = std::make_unique<PauseMenuScripting>(client);
	m_pause_script->loadBuiltin();
	m_spotify = std::make_unique<SpotifyClient>(client);

	// Make sure any remaining game callback requests are cleared out.
	*g_gamecallback = MainGameCallback();
}

void GameFormSpec::deleteFormspec()
{
	if (m_formspec) {
		m_formspec->drop();
		m_formspec = nullptr;
	}
}

void GameFormSpec::reset()
{
	if (m_formspec)
		m_formspec->quitMenu();
	deleteFormspec();
}

bool GameFormSpec::handleEmptyFormspec(const std::string &formspec, const std::string &formname)
{
	if (formspec.empty()) {
		GUIModalMenu *menu = g_menumgr.tryGetTopMenu();
		if (menu && (formname.empty() || formname == menu->getName())) {
			// `m_formspec` will be fixed up in `GameFormSpec::update()`
			menu->quitMenu();
		}
		return true;
	}
	return false;
}

void GameFormSpec::showFormSpec(const std::string &formspec, const std::string &formname)
{
	if (handleEmptyFormspec(formspec, formname))
		return;

	FormspecFormSource *fs_src =
		new FormspecFormSource(formspec);
	TextDestPlayerInventory *txt_dst =
		new TextDestPlayerInventory(m_client, formname);

	// Replace the currently open formspec
	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
		fs_src, txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());
	m_formspec->setName(formname);
}

void GameFormSpec::showCSMFormSpec(const std::string &formspec, const std::string &formname)
{
	if (handleEmptyFormspec(formspec, formname))
		return;

	FormspecFormSource *fs_src = new FormspecFormSource(formspec);
	LocalScriptingFormspecHandler *txt_dst =
		new LocalScriptingFormspecHandler(formname, m_client->getScript());

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName(formname);
}

void GameFormSpec::showPauseMenuFormSpec(const std::string &formspec, const std::string &formname)
{
	// The pause menu env is a trusted context like the mainmenu env and provides
	// the in-game settings formspec.
	// Neither CSM nor the server must be allowed to mess with it.

	// If we send updated formspec contents, we can either (1) recycle the old
	// GUIFormSpecMenu or (2) close the old and open a new one. This is option 2.
	(void)handleEmptyFormspec("", formname);
	if (formspec.empty())
		return;

	FormspecFormSource *fs_src = new FormspecFormSource(formspec);
	LocalScriptingFormspecHandler *txt_dst =
		new LocalScriptingFormspecHandler(formname, m_pause_script.get());

	GUIFormSpecMenu *fs = nullptr;
	GUIFormSpecMenu::create(fs, m_client, m_rendering_engine->get_gui_env(),
			// Ignore formspec prepend.
			fs_src, txt_dst, "",
			m_client->getSoundManager());

	fs->setName(formname);
	fs->doPause = true;
	fs->drop(); // 1 reference held by `g_menumgr`
}

void GameFormSpec::showNodeFormspec(const std::string &formspec, const v3s16 &nodepos)
{
	infostream << "Launching custom inventory view" << std::endl;

	InventoryLocation inventoryloc;
	inventoryloc.setNodeMeta(nodepos);

	NodeMetadataFormSource *fs_src = new NodeMetadataFormSource(
		&m_client->getEnv().getClientMap(), nodepos);
	TextDest *txt_dst = new TextDestNodeMetadata(nodepos, m_client);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
		fs_src, txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());

	m_formspec->setFormSpec(formspec, inventoryloc);
}

void GameFormSpec::showPlayerInventory(const std::string *fs_override)
{
	/*
	 * Don't permit to open inventory is CAO or player doesn't exists.
	 * This prevent showing an empty inventory at player load
	 */

	LocalPlayer *player = m_client->getEnv().getLocalPlayer();
	if (!player || !player->getCAO())
		return;

	infostream << "Game: Launching inventory" << std::endl;

	auto fs_src = std::make_unique<PlayerInventoryFormSource>(m_client);

	InventoryLocation inventoryloc;
	inventoryloc.setCurrentPlayer();

	if (fs_override) {
		// Temporary overwrite for this specific formspec.
		player->inventory_formspec_override = *fs_override;
	} else {
		// Show the regular inventory formspec
		player->inventory_formspec_override.clear();
	}

	// If prevented by Client-Side Mods
	if (m_client->modsLoaded() && m_client->getScript()->on_inventory_open(m_client->getInventory(inventoryloc)))
		return;

	// Empty formspec -> do not show.
	if (fs_src->getForm().empty())
		return;

	TextDest *txt_dst = new TextDestPlayerInventory(m_client);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
		fs_src.get(), txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());

	m_formspec->setFormSpec(fs_src->getForm(), inventoryloc);
	fs_src.release(); // owned by GUIFormSpecMenu
}

#define SIZE_TAG "size[14.25,7.275,true]" // Fixed size (ignored in touchscreen mode)

void GameFormSpec::showPauseMenu(bool preserve_focus)
{
	std::string control_text;

	if (g_touchcontrols) {
		control_text = strgettext("Controls:\n"
			"No menu open:\n"
			"- slide finger: look around\n"
			"- tap: place/punch/use (default)\n"
			"- long tap: dig/use (default)\n"
			"Menu/inventory open:\n"
			"- double tap (outside):\n"
			" --> close\n"
			"- touch stack, touch slot:\n"
			" --> move stack\n"
			"- touch&drag, tap 2nd finger\n"
			" --> place single item to slot\n"
			);
	}

	auto simple_singleplayer_mode = m_client->m_simple_singleplayer_mode;

	// The buttons must fit in the fixed 7.275 units tall menu, so the spacing
	// was reduced to make room for the HUD settings buttons.
	const float button_height = 0.6f;
	const float spacing = 0.1f;
	float ypos = simple_singleplayer_mode ? 1.05f : 0.325f;
	std::ostringstream os;

	os << "formspec_version[2]" << SIZE_TAG;

	if (simple_singleplayer_mode) {
		os << "style_type[label;halign=center;valign=center]";
		os << "label[5.375,0;3.5," << ypos << ";" << strgettext("Game paused") << "]";
	}

	os << "container[5.375,0]";
	os << "button_exit[0," << ypos << ";3.5," << button_height << ";btn_continue;"
		// TRANSLATORS: Pause menu button, try to keep the translation short
		<< strgettext("Continue") << "]";

	if (!simple_singleplayer_mode) {
		os << "button[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_change_password;"
			// TRANSLATORS: Pause menu button, try to keep the translation short
			<< strgettext("Change Password") << "]";
	}

	os << "button[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_settings;"
		// TRANSLATORS: Try to keep the translation short
		<< strgettext("Settings") << "]";

	os << "button[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_armor_hud;"
		// TRANSLATORS: Pause menu button, opens the armor HUD settings
		<< strgettext("Armor HUD") << "]";

	os << "button[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_totem_counter;"
		// TRANSLATORS: Pause menu button, opens the totem counter settings
		<< strgettext("Totem Counter") << "]";

	os << "button[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_waypoints;"
		// TRANSLATORS: Pause menu button, opens the waypoint menu
		<< strgettext("Waypoints") << "]";

#ifndef __ANDROID__
#if USE_SOUND
	os << "button[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_sound;"
		// TRANSLATORS: Pause menu button, try to keep the translation short
		<< strgettext("Sound Volume") << "]";
#endif
#endif

	os << "button_exit[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_exit_menu;"
		// TRANSLATORS: Pause menu button, try to keep the translation short
		<< strgettext("Exit to Menu") << "]";

	os << "button_exit[0," << (ypos += button_height + spacing) << ";3.5," << button_height << ";btn_exit_os;"
		// TRANSLATORS: Pause menu button, try to keep the translation short (OS = Operating System)
		<< strgettext("Exit to OS") << "]";

	os << "container_end[]";

	// Keep the touch controls hint above the Spotify panel if needed.
	const bool compact_spotify = !control_text.empty();
	if (compact_spotify) {
		os << "textarea[9.25,0.8;4.625,1.85;;" << control_text << ";]";
	}

	// Spotify panel on the right side of the pause menu.
	const float spotify_x = 9.25f;
	const float spotify_w = 4.625f;
	const float spotify_y = compact_spotify ? 2.75f : 0.8f;
	const float cover_size = compact_spotify ? 1.65f : 3.0f;
	const float cover_x = spotify_x + (spotify_w - cover_size) / 2.0f;

	os << "label[" << spotify_x + 0.15f << "," << spotify_y << ";"
		<< strgettext("Spotify") << "]";

	if (!m_spotify || !m_spotify->isConnected()) {
		os << "label[" << spotify_x + 0.15f << "," << spotify_y + 0.45f << ";"
			<< strgettext("Not connected") << "]";
		os << "button[" << spotify_x + 0.15f << "," << spotify_y + 0.85f << ";"
			<< spotify_w - 0.3f << ",0.6;btn_spotify_connect;"
			<< strgettext("Connect Spotify") << "]";
	} else {
		const float cover_y = spotify_y + (compact_spotify ? 0.3f : 0.4f);
		if (m_spotify->hasPlayback()) {
			if (m_spotify->isCoverReady()) {
				os << "image[" << cover_x << "," << cover_y << ";"
					<< cover_size << "," << cover_size << ";"
					<< m_spotify->getCoverTexture() << "]";
			} else {
				os << "label[" << cover_x + 0.1f << ","
					<< cover_y + cover_size / 2.0f << ";"
					<< strgettext("Loading cover...") << "]";
			}
			float text_y = cover_y + cover_size + 0.1f;
			os << "label[" << spotify_x + 0.15f << "," << text_y << ";"
				<< escapeFormspecText(truncateUtf8(m_spotify->getTrackTitle(), 34))
				<< "]";
			os << "label[" << spotify_x + 0.15f << "," << (text_y += 0.32f) << ";"
				<< escapeFormspecText(truncateUtf8(m_spotify->getArtistText(), 34))
				<< "]";
			if (!compact_spotify) {
				os << "label[" << spotify_x + 0.15f << "," << (text_y += 0.32f) << ";"
					<< escapeFormspecText(truncateUtf8(m_spotify->getAlbumText(), 34))
					<< "]";
			}
		} else {
			os << "label[" << spotify_x + 0.3f << ","
				<< cover_y + cover_size / 2.0f << ";"
				<< strgettext("Nothing playing") << "]";
		}

		const float button_y = compact_spotify ? 5.45f : 5.3f;
		const float button_h = compact_spotify ? 0.52f : 0.6f;
		const float gap = 0.1f;
		const float bw1 = 1.15f, bw2 = 1.75f, bw3 = 1.15f;
		const float bx = spotify_x +
				(spotify_w - (bw1 + bw2 + bw3 + 2 * gap)) / 2.0f;
		os << "button[" << bx << "," << button_y << ";" << bw1 << ","
			<< button_h << ";btn_spotify_prev;" << strgettext("Prev") << "]";
		os << "button[" << bx + bw1 + gap << "," << button_y << ";" << bw2
			<< "," << button_h << ";btn_spotify_playpause;"
			<< (m_spotify->isPlaying() ? strgettext("Pause") : strgettext("Play"))
			<< "]";
		os << "button[" << bx + bw1 + gap + bw2 + gap << "," << button_y
			<< ";" << bw3 << "," << button_h << ";btn_spotify_next;"
			<< strgettext("Next") << "]";

		const float status_y = compact_spotify ? 6.05f : 6.0f;
		os << "label[" << spotify_x + 0.15f << "," << status_y << ";"
			<< escapeFormspecText(truncateUtf8(m_spotify->getPlaybackStatus(), 34))
			<< "]";
		const float account_h = compact_spotify ? 0.5f : 0.55f;
		os << "button[" << spotify_x + 0.15f << ",6.45;" << spotify_w - 0.3f
			<< "," << account_h << ";btn_spotify_setup;"
			<< strgettext("Spotify account") << "]";
	}
	os << "textarea[0.375,0.8;4.625,2.45;;" << PROJECT_NAME_C " " VERSION_STRING "\n"
		<< "\n" <<  strgettext("Game info:") << "\n";

	const std::string &address = m_client->getAddressName();
	// TRANSLATORS: Game mode (server or singleplayer)
	os << strgettext("- Mode: ");
	if (!simple_singleplayer_mode) {
		if (address.empty())
			os << strgettext("Hosting server");
		else
			os << strgettext("Remote server");
	} else {
		os << strgettext("Singleplayer");
	}
	os << "\n";
	if (simple_singleplayer_mode || address.empty()) {
		static const std::string on = strgettext("On");
		static const std::string off = strgettext("Off");
		// Note: Status of enable_damage and creative_mode settings is intentionally
		// NOT shown here because the game might roll its own damage system and/or do
		// a per-player Creative Mode, in which case writing it here would mislead.
		bool damage = g_settings->getBool("enable_damage");
		const std::string &announced = g_settings->getBool("server_announce") ? on : off;
		if (!simple_singleplayer_mode) {
			if (damage) {
				const std::string &pvp = g_settings->getBool("enable_pvp") ? on : off;
				// TRANSLATORS: PvP = Player versus Player
				os << strgettext("- PvP: ") << pvp << "\n";
			}
			os << strgettext("- Public: ") << announced << "\n";
			std::string server_name = g_settings->get("server_name");
			str_formspec_escape(server_name);
			if (announced == on && !server_name.empty())
				os << strgettext("- Server Name: ") << server_name;

		}
	}
	os << ";]";

	// TRANSLATORS: Pause menu checkbox, adds a light motion blur to the image.
	os << "checkbox[0.375,3.30;motion_blur;"
		<< strgettext("Motion blur") << ";"
		<< (g_settings->getBool("motion_blur") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, draws everything at full brightness
	// like a fullbright mod, so caves and the night are not dark.
	os << "checkbox[0.375,3.64;fullbright;"
		<< strgettext("Fullbright") << ";"
		<< (g_settings->getBool("fullbright") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, allows using the zoom key even if the
	// game or a mod disabled zoom. Zoom is only active while the key is held.
	os << "checkbox[0.375,3.98;zoom_unrestricted;"
		<< strgettext("Unrestricted zoom (hold Z)") << ";"
		<< (g_settings->getBool("zoom_unrestricted") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, enables or disables the field of view
	// effects sent by the game or server (sprinting, speed potions, ...).
	os << "checkbox[0.375,4.32;fov_effects_enabled;"
		<< strgettext("FOV effects") << ";"
		<< (g_settings->getBool("fov_effects_enabled") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, shows or hides the shield status tags
	// that are drawn next to the names of the other players.
	os << "checkbox[0.375,4.66;shield_status_enabled;"
		<< strgettext("Shield statuses") << ";"
		<< (g_settings->getBool("shield_status_enabled") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, shows or hides the yellow squares that
	// display the hidden hunger saturation behind the hunger bar.
	os << "checkbox[0.375,5.00;saturation_hud_enabled;"
		<< strgettext("Show saturation") << ";"
		<< (g_settings->getBool("saturation_hud_enabled") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, shows or hides the hitboxes of the
	// entities in view (white, or red when the crosshair points at the entity
	// and it is in reach).
	os << "checkbox[0.375,5.34;show_entity_hitboxes;"
		<< strgettext("Show entity hitboxes") << ";"
		<< (g_settings->getBool("show_entity_hitboxes") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, hides the hitboxes that cannot turn red.
	os << "checkbox[0.375,5.68;show_entity_hitboxes_only_target;"
		<< strgettext("Only hitboxes that change color") << ";"
		<< (g_settings->getBool("show_entity_hitboxes_only_target") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, shows or hides the block-like borders
	// drawn around the cobwebs.
	os << "checkbox[0.375,6.02;show_cobweb_borders;"
		<< strgettext("Show cobweb borders") << ";"
		<< (g_settings->getBool("show_cobweb_borders") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, enables or disables the camera tilt
	// when the player takes damage.
	os << "checkbox[0.375,6.36;damage_tilt_enabled;"
		<< strgettext("Damage tilt") << ";"
		<< (g_settings->getBool("damage_tilt_enabled") ? "true" : "false") << "]";

	// TRANSLATORS: Pause menu checkbox, shows sound captions with arrows
	// that point to where the sound comes from.
	os << "checkbox[0.375,6.70;closed_captions;"
		<< strgettext("Closed captions") << ";"
		<< (g_settings->getBool("closed_captions") ? "true" : "false") << "]";

	/* Create menu */
	/* Note: FormspecFormSource and LocalFormspecHandler  *
	 * are deleted by guiFormSpecMenu                     */
	FormspecFormSource *fs_src = new FormspecFormSource(os.str());
	HardcodedPauseFormspecHandler *txt_dst = new HardcodedPauseFormspecHandler(this);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName("MT_PAUSE_MENU");
	if (!preserve_focus) {
		m_formspec->setFocus("btn_continue");
		if (m_spotify)
			m_spotify->onMenuOpened();
	}
	// game will be paused in next step, if in singleplayer (see Game::m_is_paused)
	m_formspec->doPause = true;
}

void GameFormSpec::showSpotifyFormspec()
{
	if (!m_spotify)
		return;

	std::string client_id = escapeFormspecText(m_spotify->getClientId());
	std::string status = escapeFormspecText(m_spotify->getStatusText());

	std::string instructions =
			"1. " + std::string(strgettext("No setup: open Spotify desktop, or open open.spotify.com in Firefox on this PC.")) + "\n" +
			"2. " + std::string(strgettext("The controls work here automatically. No Client ID or login is needed.")) + "\n" +
			"3. " + std::string(strgettext("Optional, for Spotify on other devices: create an app at developer.spotify.com/dashboard, add this Redirect URI:")) + " " +
			m_spotify->getRedirectUri() + "\n" +
			"4. " + std::string(strgettext("Paste the Client ID below and click Open Spotify login. After login, paste the redirected URL and click Connect."));
	str_formspec_escape(instructions);

	std::ostringstream os;
	os << "formspec_version[2]";
	os << "size[10.5,8.25,true]";
	os << "label[0.4,0.25;" << strgettext("Spotify") << "]";
	os << "textarea[0.4,0.65;9.7,2.45;;" << instructions << ";]";
	os << "field[0.4,3.25;9.7,0.8;spotify_client_id;"
		<< strgettext("Client ID") << ";" << client_id << "]";
	os << "field_close_on_enter[spotify_client_id;false]";
	os << "button[0.4,4.2;4.8,0.7;btn_spotify_login;"
		<< strgettext("Open Spotify login") << "]";
	os << "field[0.4,5.05;9.7,0.8;spotify_redirect;"
		<< strgettext("Redirect URL or code") << ";]";
	os << "field_close_on_enter[spotify_redirect;false]";
	os << "button[0.4,6.0;4.8,0.7;btn_spotify_finish;"
		<< strgettext("Connect") << "]";
	if (m_spotify->hasWebConnection()) {
		os << "button[5.3,6.0;4.8,0.7;btn_spotify_disconnect;"
			<< strgettext("Disconnect") << "]";
	}
	os << "textarea[0.4,6.8;9.7,0.7;;" << status << ";]";
	os << "button[0.4,7.6;2.4,0.45;btn_spotify_back;"
		<< strgettext("Back") << "]";

	FormspecFormSource *fs_src = new FormspecFormSource(os.str());
	SpotifyFormspecHandler *txt_dst = new SpotifyFormspecHandler(this);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName("MT_SPOTIFY");
	m_formspec->setFocus("spotify_client_id");
	m_formspec->doPause = true;
}

void GameFormSpec::spotifySetClientId(const std::string &client_id)
{
	if (m_spotify)
		m_spotify->setClientId(client_id);
}

void GameFormSpec::spotifyBeginAuth(const std::string &client_id)
{
	if (!m_spotify)
		return;
	m_spotify->setClientId(client_id);
	m_spotify->beginAuth();
}

void GameFormSpec::spotifyCompleteAuth(const std::string &pasted)
{
	if (m_spotify)
		m_spotify->completeAuth(pasted);
}

void GameFormSpec::spotifyDisconnect()
{
	if (m_spotify)
		m_spotify->disconnect();
}

void GameFormSpec::spotifyPlayPause()
{
	if (m_spotify)
		m_spotify->requestPlayPause();
}

void GameFormSpec::spotifyNext()
{
	if (m_spotify)
		m_spotify->requestNext();
}

void GameFormSpec::spotifyPrevious()
{
	if (m_spotify)
		m_spotify->requestPrevious();
}

void GameFormSpec::showArmorHudFormspec()
{
	const auto durability_labels = armorHudDurabilityLabels();
	const auto position_labels = armorHudPositionLabels();
	const auto orientation_labels = armorHudOrientationLabels();

	int durability_sel = findChoice(g_settings->get("armor_hud_durability"),
			ARMOR_HUD_DURABILITY_VALUES, std::size(ARMOR_HUD_DURABILITY_VALUES));
	int position_sel = findChoice(g_settings->get("armor_hud_position"),
			ARMOR_HUD_POSITION_VALUES, std::size(ARMOR_HUD_POSITION_VALUES));
	int orientation_sel = findChoice(g_settings->get("armor_hud_orientation"),
			ARMOR_HUD_ORIENTATION_VALUES, std::size(ARMOR_HUD_ORIENTATION_VALUES));
	if (durability_sel < 0)
		durability_sel = 1; // Percentages
	if (position_sel < 0)
		position_sel = 5; // Bottom left, also the fallback of Hud::drawArmorHud()
	if (orientation_sel < 0)
		orientation_sel = 0; // Vertical

	std::ostringstream os;
	os << "formspec_version[2]";
	os << "size[8.5,5.0,true]";
	// TRANSLATORS: Title of the armor HUD settings menu
	os << "label[0.4,0.25;" << strgettext("Armor HUD") << "]";
	os << "checkbox[0.4,0.8;armor_hud_enabled;"
		// TRANSLATORS: Armor HUD settings, show or hide the armor icons
		<< strgettext("Show armor HUD") << ";"
		<< (g_settings->getBool("armor_hud_enabled") ? "true" : "false") << "]";
	// TRANSLATORS: Armor HUD settings, how durability is displayed
	os << "label[0.4,1.45;" << strgettext("Durability display") << "]";
	os << "dropdown[0.4,1.65;3.7;armor_hud_durability;"
		<< joinLabels(durability_labels) << ";" << (durability_sel + 1) << "]";
	// TRANSLATORS: Armor HUD settings, where the armor icons are drawn
	os << "label[4.5,1.45;" << strgettext("Position") << "]";
	os << "dropdown[4.5,1.65;3.6;armor_hud_position;"
		<< joinLabels(position_labels) << ";" << (position_sel + 1) << "]";
	// TRANSLATORS: Armor HUD settings, arrangement of the armor icons
	os << "label[0.4,2.95;" << strgettext("Layout") << "]";
	os << "dropdown[0.4,3.2;3.7;armor_hud_orientation;"
		<< joinLabels(orientation_labels) << ";" << (orientation_sel + 1) << "]";
	// TRANSLATORS: Armor HUD settings, save button
	os << "button_exit[0.4,4.1;2.4,0.8;btn_armor_hud_save;" << strgettext("Save") << "]";
	// TRANSLATORS: Armor HUD settings, cancel button
	os << "button_exit[3.0,4.1;2.4,0.8;btn_armor_hud_cancel;" << strgettext("Cancel") << "]";

	FormspecFormSource *fs_src = new FormspecFormSource(os.str());
	ArmorHudFormspecHandler *txt_dst = new ArmorHudFormspecHandler();

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName("MT_ARMOR_HUD");
	m_formspec->setFocus("btn_armor_hud_save");
	m_formspec->doPause = true;
}

void GameFormSpec::showTotemCounterFormspec()
{
	const auto position_labels = armorHudPositionLabels();

	int position_sel = findChoice(g_settings->get("totem_counter_position"),
			ARMOR_HUD_POSITION_VALUES, std::size(ARMOR_HUD_POSITION_VALUES));
	if (position_sel < 0)
		position_sel = 2; // Right of hotbar, also the fallback in Hud::drawTotemCounter()

	std::ostringstream os;
	os << "formspec_version[2]";
	os << "size[7.0,3.6,true]";
	// TRANSLATORS: Title of the totem counter settings menu
	os << "label[0.4,0.25;" << strgettext("Totem Counter") << "]";
	os << "checkbox[0.4,0.8;totem_counter_enabled;"
		// TRANSLATORS: Totem counter settings, show or hide the counter HUD
		<< strgettext("Show totem counter") << ";"
		<< (g_settings->getBool("totem_counter_enabled") ? "true" : "false") << "]";
	// TRANSLATORS: Totem counter settings, where the counter is drawn
	os << "label[0.4,1.55;" << strgettext("Position") << "]";
	os << "dropdown[0.4,1.8;3.7;totem_counter_position;"
		<< joinLabels(position_labels) << ";" << (position_sel + 1) << "]";
	// TRANSLATORS: Totem counter settings, save button
	os << "button_exit[0.4,2.65;2.4,0.8;btn_totem_counter_save;" << strgettext("Save") << "]";
	// TRANSLATORS: Totem counter settings, cancel button
	os << "button_exit[3.0,2.65;2.4,0.8;btn_totem_counter_cancel;" << strgettext("Cancel") << "]";

	FormspecFormSource *fs_src = new FormspecFormSource(os.str());
	TotemCounterFormspecHandler *txt_dst = new TotemCounterFormspecHandler();

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName("MT_TOTEM_COUNTER");
	m_formspec->setFocus("btn_totem_counter_save");
	m_formspec->doPause = true;
}

void GameFormSpec::showWaypointsFormspec()
{
	ClientWaypoints *waypoints = m_client->getClientWaypoints();
	LocalPlayer *player = m_client->getEnv().getLocalPlayer();
	if (!waypoints || !player)
		return;

	// Close the old waypoint menu, if any, before building the new one.
	(void)handleEmptyFormspec("", "MT_WAYPOINTS");

	const auto &list = waypoints->getAll();
	if (m_waypoint_selection >= (int)list.size())
		m_waypoint_selection = (int)list.size() - 1;

	const v3f pos = player->getPosition() / BS;

	// Default color: the selected waypoint's color, or the default red.
	std::string color_value = "#FF5050FF";
	if (m_waypoint_selection >= 0 && m_waypoint_selection < (int)list.size())
		color_value = encodeHexColorString(
				ClientWaypoints::getColor(list[m_waypoint_selection].color));

	std::string items;
	for (size_t i = 0; i < list.size(); i++) {
		std::string item = std::string(list[i].visible ? "[x] " : "[ ] ") +
			list[i].name;
		str_formspec_escape(item);
		if (i != 0)
			items += ",";
		items += item;
	}

	std::ostringstream coords;
	coords << std::fixed << std::setprecision(1) << "(" << pos.X << ", "
		<< pos.Y << ", " << pos.Z << ")";

	std::ostringstream os;
	os << "formspec_version[2]";
	os << "size[10.5,7.5,true]";
	// TRANSLATORS: Title of the waypoint menu
	os << "label[0.4,0.25;" << strgettext("Waypoints") << "]";
	os << "checkbox[0.4,0.85;wp_enabled;"
		// TRANSLATORS: Waypoint menu, show or hide the waypoint markers
		<< strgettext("Show waypoints on screen") << ";"
		<< (waypoints->isEnabled() ? "true" : "false") << "]";
	// TRANSLATORS: Waypoint menu, the waypoint is created where the player is
	os << "label[0.4,1.55;" << strgettext("New waypoint at your position")
		<< "]";
	os << "label[0.4,1.95;" << coords.str() << "]";
	// TRANSLATORS: Waypoint menu, name of the new waypoint
	os << "field[0.4,2.35;3.4,0.8;wp_name;" << strgettext("Name") << ";]";
	// TRANSLATORS: Waypoint menu, custom RGB color
	os << "label[0.4,3.35;" << strgettext("Color (RGB)") << "]";
	os << "rgbpicker[0.4,3.55;3.4,1.2;wp_rgb;" << color_value << "]";
	// TRANSLATORS: Waypoint menu, add a waypoint at the current position
	os << "button[0.4,4.9;3.4,0.8;btn_wp_add;"
		<< strgettext("Add waypoint here") << "]";
	// TRANSLATORS: Waypoint menu, remove all saved waypoints
	os << "button[0.4,5.8;3.4,0.7;btn_wp_clear;"
		<< strgettext("Remove all") << "]";
	// TRANSLATORS: Waypoint menu, list of saved waypoints
	os << "label[4.3,0.6;" << strgettext("Saved waypoints") << "]";
	os << "textlist[4.3,0.95;5.8,4.4;wp_list;" << items << ";"
		<< std::max(0, m_waypoint_selection + 1) << ";false]";
	// TRANSLATORS: Waypoint menu, delete the selected waypoint
	os << "button[4.3,5.5;2.75,0.7;btn_wp_del;"
		<< strgettext("Delete selected") << "]";
	// TRANSLATORS: Waypoint menu, show or hide the selected waypoint
	os << "button[7.15,5.5;2.95,0.7;btn_wp_vis;"
		<< strgettext("Show/Hide selected") << "]";
	// TRANSLATORS: Waypoint menu, close the menu
	os << "button_exit[0.4,6.6;3.4,0.8;btn_wp_close;"
		<< strgettext("Close") << "]";
	// TRANSLATORS: Waypoint menu, hint below the list
	os << "label[4.3,6.5;"
		<< strgettext("Select a waypoint, then use the buttons.") << "]";

	FormspecFormSource *fs_src = new FormspecFormSource(os.str());
	WaypointFormspecHandler *txt_dst =
		new WaypointFormspecHandler(m_client, &m_waypoint_selection);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName("MT_WAYPOINTS");
	m_formspec->setFocus("btn_wp_add");
	m_formspec->doPause = true;
}

void GameFormSpec::showSkinFormspec()
{
	ClientSkins *skins = m_client->getClientSkins();
	if (!skins)
		return;

	skins->refresh();
	(void)handleEmptyFormspec("", "MT_SKINS");

	const auto &entries = skins->getEntries();
	static const int PAGE_SIZE = 8;
	const int page_count = std::max(1,
			((int)entries.size() + PAGE_SIZE - 1) / PAGE_SIZE);
	if (m_skin_page < 0)
		m_skin_page = 0;
	if (m_skin_page >= page_count)
		m_skin_page = page_count - 1;
	const int page_start = m_skin_page * PAGE_SIZE;
	const int page_end = std::min((int)entries.size(),
			page_start + PAGE_SIZE);

	// Use the Mineclonia player model for the preview when it is available.
	std::string preview_mesh;
	for (const char *candidate : {"mcl_armor_character.b3d", "character.b3d"}) {
		if (auto *mesh = m_client->getMesh(candidate)) {
			mesh->drop();
			preview_mesh = candidate;
			break;
		}
	}

	std::ostringstream os;
	os << "formspec_version[2]";
	os << "size[10.5,7.5,true]";
	// TRANSLATORS: Title of the skin selection menu
	os << "label[0.4,0.25;" << strgettext("Skins") << "]";

	const std::string &active = skins->getActiveFilename();
	if (active.empty()) {
		// TRANSLATORS: Skin menu, no custom skin is equipped
		os << "label[0.4,0.65;" << strgettext("Equipped: server skin") << "]";
	} else {
		// TRANSLATORS: Skin menu, name of the equipped skin
		os << "label[0.4,0.65;" << escapeFormspecText(
				std::string(strgettext("Equipped: ")) + active) << "]";
	}

	if (entries.empty()) {
		// TRANSLATORS: Skin menu, shown when the skin folder has no valid PNGs
		os << "label[0.4,1.4;" << escapeFormspecText(strgettext(
				"No skins found. Put 64x64 or 64x32 PNG files in the skin folder."))
				<< "]";
		// TRANSLATORS: Skin menu, path of the skin folder
		os << "label[0.4,1.85;" << escapeFormspecText(truncateUtf8(
				std::string(strgettext("Folder: ")) + ClientSkins::getSkinFolder(),
				60)) << "]";
	} else {
		static const float cell_w = 2.45f;
		static const float cell_h = 2.55f;
		static const float start_x = 0.45f;
		static const float start_y = 1.05f;

		for (int i = page_start; i < page_end; i++) {
			const auto &entry = entries[i];
			const int j = i - page_start;
			const float x = start_x + (j % 4) * cell_w;
			const float y = start_y + (j / 4) * cell_h;

			if (!preview_mesh.empty()) {
				os << "model[" << (x + 0.35f) << "," << y
						<< ";1.7,1.8;skin_preview_" << i << ";"
						<< preview_mesh << ";" << entry.texture
						<< ",blank.png,blank.png;-10,200;false;false;0,0]";
			} else {
				os << "image[" << (x + 0.1f) << "," << (y + 0.25f)
						<< ";2.25,1.125;" << entry.texture << "]";
			}

			std::string label = entry.name;
			if (entry.filename == active)
				label = "> " + label;
			os << "button[" << (x + 0.1f) << "," << (y + 1.9f)
					<< ";2.25,0.55;btn_skin_" << i << ";"
					<< escapeFormspecText(truncateUtf8(label, 20)) << "]";
		}

		if (page_count > 1) {
			if (m_skin_page > 0)
				os << "button[0.4,6.2;1.2,0.6;btn_skin_prev;<]";
			os << "label[1.8,6.35;" << (m_skin_page + 1) << " / "
					<< page_count << "]";
			if (m_skin_page + 1 < page_count)
				os << "button[2.8,6.2;1.2,0.6;btn_skin_next;>]";
		}
	}

	// TRANSLATORS: Skin menu button, rescan the skin folder
	os << "button[0.4,6.95;3.0,0.45;btn_skin_refresh;"
			<< strgettext("Refresh folder") << "]";
	// TRANSLATORS: Skin menu button, go back to the skin sent by the server
	os << "button[3.55,6.95;3.0,0.45;btn_skin_reset;"
			<< strgettext("Use server skin") << "]";
	// TRANSLATORS: Skin menu button, close the menu
	os << "button_exit[6.7,6.95;3.4,0.45;btn_skin_close;"
			<< strgettext("Close") << "]";

	FormspecFormSource *fs_src = new FormspecFormSource(os.str());
	SkinFormspecHandler *txt_dst =
			new SkinFormspecHandler(skins, &m_skin_page);

	GUIFormSpecMenu::create(m_formspec, m_client,
			m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName("MT_SKINS");
	m_formspec->setFocus("btn_skin_refresh");
	m_formspec->doPause = true;
}

void GameFormSpec::showDeathFormspecLegacy()
{
	static std::string formspec_str =
		std::string("formspec_version[2]") +
		SIZE_TAG
		"bgcolor[#320000b4;true]"
		"style_type[label;halign=center;valign=center]"
		"label[5.375,1.85;3.5,0.8;" + gettext("You died") + "]"
		"button_exit[5.375,3.725;3.5,0.8;btn_respawn;" + gettext("Respawn") + "]"
		;

	/* Create menu */
	/* Note: FormspecFormSource and LocalFormspecHandler  *
	 * are deleted by guiFormSpecMenu                     */
	FormspecFormSource *fs_src = new FormspecFormSource(formspec_str);
	LegacyDeathFormspecHandler *txt_dst = new LegacyDeathFormspecHandler(m_client);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
		fs_src, txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());
	m_formspec->setFocus("btn_respawn");
}

void GameFormSpec::update()
{
	/*
	   make sure menu is on top
	   1. Delete formspec menu reference if menu was removed
	   2. Else, make sure formspec menu is on top
	*/
	if (!m_formspec)
		return;

	if (m_formspec->getReferenceCount() == 1) {
		// See GUIFormSpecMenu::create what refcnt = 1 means
		this->deleteFormspec();
		return;
	}

	auto &loc = m_formspec->getFormspecLocation();
	if (loc.type == InventoryLocation::NODEMETA) {
		NodeMetadata *meta = m_client->getEnv().getClientMap().getNodeMetadata(loc.p);
		if (!meta || meta->getString("formspec").empty()) {
			m_formspec->quitMenu();
			return;
		}
	}

	if (isMenuActive())
		guiroot->bringToFront(m_formspec);
}

void GameFormSpec::disableDebugView()
{
	if (m_formspec) {
		m_formspec->setDebugView(false);
	}
}

/* returns false if game should exit, otherwise true
 */
bool GameFormSpec::handleCallbacks()
{
	auto texture_src = m_client->getTextureSource();

	if (m_spotify) {
		bool spotify_menu_open = false;
		if (m_formspec && g_menumgr.tryGetTopMenu() == m_formspec) {
			const char *name = m_formspec->getName();
			if (name) {
				std::string formname(name);
				spotify_menu_open = formname == "MT_PAUSE_MENU" ||
						formname == "MT_SPOTIFY";
			}
		}
		m_spotify->setMenuActive(spotify_menu_open);
		m_spotify->update();
	}

	bool spotify_form_switched = false;
	if (m_spotify_setup_requested) {
		m_spotify_setup_requested = false;
		showSpotifyFormspec();
		spotify_form_switched = true;
	}
	if (m_spotify_back_requested) {
		m_spotify_back_requested = false;
		showPauseMenu();
		spotify_form_switched = true;
	}

	if (!spotify_form_switched && m_spotify && m_formspec &&
			g_menumgr.tryGetTopMenu() == m_formspec) {
		const char *rawname = m_formspec->getName();
		std::string formname = rawname ? rawname : "";
		bool state_changed = m_spotify->consumeStateChanged();
		bool auth_changed = m_spotify->consumeAuthChanged();
		if (formname == "MT_PAUSE_MENU" && state_changed) {
			showPauseMenu(true);
		} else if (formname == "MT_SPOTIFY" && auth_changed) {
			showSpotifyFormspec();
		}
	} else if (m_spotify) {
		// Consume stale flags while no Spotify form is shown.
		m_spotify->consumeStateChanged();
		m_spotify->consumeAuthChanged();
	}

	if (g_gamecallback->disconnect_requested) {
		g_gamecallback->disconnect_requested = false;
		return false;
	}

	if (g_gamecallback->settings_requested) {
		m_pause_script->open_settings();
		g_gamecallback->settings_requested = false;
	}

	if (g_gamecallback->armor_hud_requested) {
		showArmorHudFormspec();
		g_gamecallback->armor_hud_requested = false;
	}

	if (g_gamecallback->totem_counter_requested) {
		showTotemCounterFormspec();
		g_gamecallback->totem_counter_requested = false;
	}

	if (g_gamecallback->waypoints_requested) {
		showWaypointsFormspec();
		g_gamecallback->waypoints_requested = false;
	}

	if (g_gamecallback->skin_requested) {
		showSkinFormspec();
		g_gamecallback->skin_requested = false;
	}

	if (g_gamecallback->changepassword_requested) {
		(void)make_irr<GUIPasswordChange>(guienv, guiroot, -1,
				       &g_menumgr, m_client, texture_src);
		g_gamecallback->changepassword_requested = false;
	}

	if (g_gamecallback->changevolume_requested) {
		(void)make_irr<GUIVolumeChange>(guienv, guiroot, -1,
				     &g_menumgr, texture_src);
		g_gamecallback->changevolume_requested = false;
	}

	if (g_gamecallback->touchscreenlayout_requested) {
		(new GUITouchscreenLayout(guienv, guiroot, -1,
				     &g_menumgr, texture_src))->drop();
		g_gamecallback->touchscreenlayout_requested = false;
	}

	if (!g_gamecallback->show_open_url_dialog.empty()) {
		(void)make_irr<GUIOpenURLMenu>(guienv, guiroot, -1,
				 &g_menumgr, texture_src, g_gamecallback->show_open_url_dialog);
		g_gamecallback->show_open_url_dialog.clear();
	}

	return true;
}

#ifdef __ANDROID__
bool GameFormSpec::handleAndroidUIInput()
{
	// FIXME: m_formspec and this value are not in sync at all times.
	GUIModalMenu *menu = g_menumgr.tryGetTopMenu();
	if (menu) {
		menu->getAndroidUIInput();
		return true;
	}
	return false;
}
#endif
