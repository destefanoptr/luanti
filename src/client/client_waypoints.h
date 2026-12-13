// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include <SColor.h>
#include "irr_v3d.h"

/*
 * Client-side waypoints.
 *
 * These waypoints are stored by the client, not by the server, so they work on
 * every multiplayer server. They are saved per server address.
 */
class ClientWaypoints
{
public:
	struct Waypoint {
		std::string name;
		v3f pos; // world position in nodes
		std::string color = "red";
		bool visible = true;
	};

	ClientWaypoints() = default;
	~ClientWaypoints() { save(); }

	// Load the waypoints of the given server. Call it after connecting.
	void load(const std::string &server_key);
	void save() const;

	bool isLoaded() const { return m_loaded; }
	bool isEnabled() const { return m_enabled; }
	void setEnabled(bool enabled);

	const std::vector<Waypoint> &getAll() const { return m_waypoints; }

	bool add(const std::string &name, const v3f &pos, const std::string &color);
	bool remove(std::size_t index);
	bool toggleVisible(std::size_t index);
	void clear();

	// Accepts a hex color (#RRGGBB or #RRGGBBAA) or a named color.
	// Unknown values fall back to red.
	static video::SColor getColor(const std::string &value);

private:
	std::string m_path;
	bool m_loaded = false;
	bool m_enabled = true;
	std::vector<Waypoint> m_waypoints;
};
