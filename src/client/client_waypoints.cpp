// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "client_waypoints.h"

#include <cctype>
#include <sstream>
#include <json/json.h>

#include "convert_json.h"
#include "filesys.h"
#include "irrlichttypes.h"
#include "log.h"
#include "porting.h"
#include "util/string.h"

static const std::size_t MAX_WAYPOINTS = 200;

static std::string sanitizeServerKey(const std::string &key)
{
	std::string out;
	out.reserve(key.size());
	for (unsigned char c : key) {
		if (std::isalnum(c) || c == '-' || c == '_')
			out += (char)c;
		else
			out += '_';
	}
	if (out.empty())
		out = "server";
	if (out.size() > 100)
		out.resize(100);
	return out;
}

// Stable hash, to keep the files of different servers apart even if their
// sanitized addresses look the same.
static u64 fnv1a64(const std::string &str)
{
	u64 hash = 1469598103934665603ULL;
	for (unsigned char c : str) {
		hash ^= c;
		hash *= 1099511628211ULL;
	}
	return hash;
}

static std::string getWaypointPath(const std::string &server_key)
{
	std::ostringstream os;
	os << std::hex << fnv1a64(server_key);
	return porting::path_user + DIR_DELIM + "client" + DIR_DELIM +
		"waypoints" + DIR_DELIM + sanitizeServerKey(server_key) + "_" +
		os.str() + ".json";
}

void ClientWaypoints::load(const std::string &server_key)
{
	m_loaded = true;
	m_enabled = true;
	m_waypoints.clear();
	m_path = getWaypointPath(server_key);

	std::string data;
	if (!fs::ReadFile(m_path, data))
		return;

	Json::Value root;
	std::istringstream is(data);
	try {
		is >> root;
	} catch (...) {
		warningstream << "Could not read waypoints from " << m_path << std::endl;
		return;
	}
	if (!root.isObject())
		return;

	if (root["enabled"].isBool())
		m_enabled = root["enabled"].asBool();

	const Json::Value &list = root["waypoints"];
	if (!list.isArray())
		return;

	for (Json::ArrayIndex i = 0; i < list.size() && m_waypoints.size() < MAX_WAYPOINTS; i++) {
		const Json::Value &j = list[i];
		if (!j.isObject())
			continue;

		Waypoint wp;
		if (j["name"].isString())
			wp.name = j["name"].asString();
		if (wp.name.empty())
			wp.name = "Waypoint";
		wp.pos = v3f(j["x"].asFloat(), j["y"].asFloat(), j["z"].asFloat());
		if (j["color"].isString())
			wp.color = j["color"].asString();
		if (j["visible"].isBool())
			wp.visible = j["visible"].asBool();

		m_waypoints.push_back(std::move(wp));
	}
}

void ClientWaypoints::save() const
{
	if (!m_loaded)
		return;

	Json::Value root;
	root["version"] = 1;
	root["enabled"] = m_enabled;

	Json::Value list(Json::arrayValue);
	for (const Waypoint &wp : m_waypoints) {
		Json::Value j;
		j["name"] = wp.name;
		j["x"] = wp.pos.X;
		j["y"] = wp.pos.Y;
		j["z"] = wp.pos.Z;
		j["color"] = wp.color;
		j["visible"] = wp.visible;
		list.append(std::move(j));
	}
	root["waypoints"] = std::move(list);

	const std::string dir = porting::path_user + DIR_DELIM + "client" +
		DIR_DELIM + "waypoints";
	fs::CreateAllDirs(dir);
	if (!fs::safeWriteToFile(m_path, fastWriteJson(root)))
		warningstream << "Could not save waypoints to " << m_path << std::endl;
}

void ClientWaypoints::setEnabled(bool enabled)
{
	m_enabled = enabled;
	save();
}

bool ClientWaypoints::add(const std::string &name, const v3f &pos,
		const std::string &color)
{
	if (!m_loaded || m_waypoints.size() >= MAX_WAYPOINTS)
		return false;

	Waypoint wp;
	wp.name = name;
	wp.pos = pos;
	wp.color = color;
	m_waypoints.push_back(std::move(wp));
	save();
	return true;
}

bool ClientWaypoints::remove(std::size_t index)
{
	if (index >= m_waypoints.size())
		return false;

	m_waypoints.erase(m_waypoints.begin() + index);
	save();
	return true;
}

bool ClientWaypoints::toggleVisible(std::size_t index)
{
	if (index >= m_waypoints.size())
		return false;

	m_waypoints[index].visible = !m_waypoints[index].visible;
	save();
	return true;
}

void ClientWaypoints::clear()
{
	m_waypoints.clear();
	save();
}

video::SColor ClientWaypoints::getColor(const std::string &value)
{
	video::SColor color;
	if (!value.empty() && parseColorString(value, color, true, 255))
		return color;

	// Old files may contain the color names used by the first version.
	if (value == "green")
		return video::SColor(255, 90, 220, 90);
	if (value == "blue")
		return video::SColor(255, 90, 140, 255);
	if (value == "yellow")
		return video::SColor(255, 255, 220, 60);
	if (value == "cyan")
		return video::SColor(255, 70, 220, 220);
	if (value == "magenta")
		return video::SColor(255, 240, 90, 240);
	if (value == "white")
		return video::SColor(255, 255, 255, 255);
	return video::SColor(255, 255, 80, 80); // red
}
