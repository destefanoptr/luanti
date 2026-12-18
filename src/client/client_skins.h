// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <cstddef>
#include <string>
#include <vector>

class Client;

/*
 * Client-side Minecraft skin selector.
 *
 * The skins are PNG files in the "skin" folder of the user directory
 * (porting::path_user + "/skin"). Both 64x32 (legacy) and 64x64 (modern, with
 * the second layer) Minecraft skins are accepted. 64x64 skins are converted to
 * the 64x32 layout used by the player mesh, baking the outer body, right arm
 * and right leg layers onto the base layer; the hat layer stays in the upper
 * half and is rendered by the mesh as the second head layer.
 */
class ClientSkins
{
public:
	struct Entry {
		std::string name;       // display name (filename without extension)
		std::string filename;   // file name with extension
		std::string path;       // full path
		std::string texture;    // name of the source image in the texture source
	};

	explicit ClientSkins(Client *client);

	void refresh();

	const std::vector<Entry> &getEntries() const { return m_entries; }

	bool equipIndex(std::size_t index);
	void reset();

	// Load the selection saved in the user directory and apply it.
	void loadSavedSelection();

	const std::string &getActiveFilename() const { return m_active_filename; }
	const std::string &getActiveTexture() const { return m_active_texture; }

	static std::string getSkinFolder();

private:
	bool insertSkinTexture(const std::string &texture_name, const std::string &path);
	void loadSelection();
	void saveSelection() const;
	void refreshLocalPlayer();

	Client *m_client;
	std::vector<Entry> m_entries;
	std::string m_active_filename;
	std::string m_active_texture;
};
