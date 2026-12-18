// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "client_skins.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>

#include <IImage.h>
#include <IVideoDriver.h>

#include "client.h"
#include "client/content_cao.h"
#include "client/localplayer.h"
#include "client/renderingengine.h"
#include "client/texturesource.h"
#include "filesys.h"
#include "log.h"
#include "porting.h"
#include "settings.h"
#include "util/string.h"

static std::string lowercaseExtension(const std::string &filename)
{
	if (filename.size() < 4)
		return "";
	std::string ext = filename.substr(filename.size() - 4);
	return lowercase(ext);
}

static std::string sanitizeName(const std::string &name)
{
	std::string out;
	out.reserve(name.size());
	for (unsigned char c : name) {
		if (std::isalnum(c) || c == '-' || c == '_')
			out += (char)c;
		else
			out += '_';
	}
	return out;
}

static video::SColor blendOver(const video::SColor &dst, const video::SColor &src)
{
	const u32 sa = src.getAlpha();
	if (sa == 0)
		return dst;
	if (sa == 255)
		return src;
	const u32 da = dst.getAlpha();
	if (da == 0)
		return src;

	const f32 as = sa / 255.0f;
	const f32 ad = (da / 255.0f) * (1.0f - as);
	const f32 ao = as + ad;
	if (ao <= 0.0f)
		return video::SColor(0, 0, 0, 0);

	auto channel = [&](u8 d, u8 s) -> u8 {
		f32 v = (s * as + d * ad) / ao;
		return (u8)std::clamp(v + 0.5f, 0.0f, 255.0f);
	};

	return video::SColor(
			(u32)std::clamp(ao * 255.0f + 0.5f, 0.0f, 255.0f),
			channel(dst.getRed(), src.getRed()),
			channel(dst.getGreen(), src.getGreen()),
			channel(dst.getBlue(), src.getBlue()));
}

// Converts a Minecraft skin (64x32 legacy or 64x64 modern, also in scaled HD
// versions) to the 64x32 legacy layout expected by the player mesh.
static video::IImage *convertSkinImage(video::IVideoDriver *driver,
		video::IImage *src)
{
	const auto dim = src->getDimension();
	const u32 w = dim.Width;
	const u32 h = dim.Height;

	bool modern = false;
	if (w == h && w >= 64 && w % 64 == 0) {
		modern = true;
	} else if (h * 2 == w && w >= 64 && w % 64 == 0) {
		modern = false;
	} else {
		return nullptr;
	}
	const u32 scale = w / 64;

	video::IImage *out = driver->createImage(video::ECF_A8R8G8B8,
			core::dimension2du(64, 32));
	if (!out)
		return nullptr;

	// Copy the upper legacy half (head base, hat layer and right limbs/body).
	for (u32 y = 0; y < 32; y++) {
		for (u32 x = 0; x < 64; x++) {
			out->setPixel(x, y, src->getPixel(x * scale, y * scale));
		}
	}

	if (modern) {
		// Bake the outer right leg, body and right arm layers onto the base.
		struct Region {
			u32 x0, y0, x1, y1;
			u32 dx, dy;
		};
		static const Region regions[] = {
			{0, 32, 16, 48, 0, 16},   // right leg
			{16, 32, 40, 48, 16, 16}, // body
			{40, 32, 56, 48, 40, 16}, // right arm
		};
		for (const Region &r : regions) {
			for (u32 sy = r.y0; sy < r.y1; sy++) {
				for (u32 sx = r.x0; sx < r.x1; sx++) {
					video::SColor over = src->getPixel(sx * scale, sy * scale);
					if (over.getAlpha() == 0)
						continue;
					u32 tx = r.dx + (sx - r.x0);
					u32 ty = r.dy + (sy - r.y0);
					out->setPixel(tx, ty,
							blendOver(out->getPixel(tx, ty), over));
				}
			}
		}
	}

	return out;
}

std::string ClientSkins::getSkinFolder()
{
	return porting::path_user + DIR_DELIM + "skin";
}

ClientSkins::ClientSkins(Client *client) : m_client(client)
{
}

static std::vector<std::string> getSkinDirs()
{
	std::vector<std::string> dirs;
	auto add = [&](const std::string &dir) {
		if (dir.empty())
			return;
		if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end())
			dirs.push_back(dir);
	};
	add(porting::path_user + DIR_DELIM + "skin");
	if (porting::path_share != porting::path_user)
		add(porting::path_share + DIR_DELIM + "skin");
	// Also allow a "skin" folder next to the working directory.
	add("skin");
	return dirs;
}

void ClientSkins::refresh()
{
	m_entries.clear();

	// Make sure the primary folder exists so the user can find it.
	fs::CreateAllDirs(getSkinFolder());

	std::set<std::string> seen_filenames;
	std::set<std::string> used_textures;

	for (const std::string &dir : getSkinDirs()) {
		if (!fs::IsDir(dir))
			continue;

		for (const auto &node : fs::GetDirListing(dir)) {
			if (node.dir)
				continue;
			if (lowercaseExtension(node.name) != ".png")
				continue;

			if (!seen_filenames.insert(node.name).second)
				continue;

			const std::string path = dir + DIR_DELIM + node.name;
			if (!fs::IsFile(path))
				continue;

			std::string texture = "__luanti_skin_" + sanitizeName(node.name);
			if (!used_textures.insert(texture).second) {
				int n = 2;
				std::string candidate;
				do {
					candidate = texture + "_" + std::to_string(n++);
				} while (!used_textures.insert(candidate).second);
				texture = candidate;
			}

			if (!insertSkinTexture(texture, path))
				continue;

			Entry entry;
			entry.filename = node.name;
			entry.name = node.name.substr(0, node.name.size() - 4);
			entry.path = path;
			entry.texture = texture;
			m_entries.push_back(std::move(entry));
		}
	}

	std::sort(m_entries.begin(), m_entries.end(),
			[](const Entry &a, const Entry &b) {
				std::string la = lowercase(a.name);
				std::string lb = lowercase(b.name);
				if (la != lb)
					return la < lb;
				return a.filename < b.filename;
			});

	// Keep the active texture in sync with the current list.
	if (!m_active_filename.empty()) {
		auto it = std::find_if(m_entries.begin(), m_entries.end(),
				[&](const Entry &e) {
					return e.filename == m_active_filename;
				});
		if (it != m_entries.end()) {
			m_active_texture = it->texture;
		} else {
			m_active_filename.clear();
			m_active_texture.clear();
		}
	}
}

bool ClientSkins::insertSkinTexture(const std::string &texture_name,
		const std::string &path)
{
	video::IVideoDriver *driver = RenderingEngine::get_video_driver();
	if (!driver)
		return false;

	video::IImage *src = driver->createImageFromFile(path.c_str());
	if (!src) {
		warningstream << "Could not load skin \"" << path << "\"" << std::endl;
		return false;
	}

	video::IImage *converted = convertSkinImage(driver, src);
	src->drop();
	if (!converted) {
		warningstream << "Skin \"" << path
				<< "\" is not a 64x32 or 64x64 PNG skin" << std::endl;
		return false;
	}

	IWritableTextureSource *tsrc = m_client->getWritableTextureSource();
	if (!tsrc) {
		converted->drop();
		return false;
	}

	tsrc->insertSourceImage(texture_name, converted);
	converted->drop();
	return true;
}

bool ClientSkins::equipIndex(std::size_t index)
{
	if (index >= m_entries.size())
		return false;

	const Entry &entry = m_entries[index];
	if (!insertSkinTexture(entry.texture, entry.path))
		return false;

	m_active_filename = entry.filename;
	m_active_texture = entry.texture;
	saveSelection();
	refreshLocalPlayer();
	return true;
}

void ClientSkins::reset()
{
	m_active_filename.clear();
	m_active_texture.clear();
	saveSelection();
	refreshLocalPlayer();
}

void ClientSkins::loadSavedSelection()
{
	refresh();
	loadSelection();
	if (!m_active_filename.empty()) {
		auto it = std::find_if(m_entries.begin(), m_entries.end(),
				[&](const Entry &e) {
					return e.filename == m_active_filename;
				});
		if (it != m_entries.end())
			m_active_texture = it->texture;
		else
			m_active_filename.clear();
	}
	refreshLocalPlayer();
}

static std::string getSkinSelectionPath()
{
	return porting::path_user + DIR_DELIM + "client" + DIR_DELIM +
			"skin_selection.txt";
}

void ClientSkins::loadSelection()
{
	m_active_filename.clear();
	m_active_texture.clear();

	std::string data;
	if (!fs::ReadFile(getSkinSelectionPath(), data))
		return;
	data = trim(data);
	if (!data.empty())
		m_active_filename = data;
}

void ClientSkins::saveSelection() const
{
	const std::string path = getSkinSelectionPath();
	fs::CreateAllDirs(porting::path_user + DIR_DELIM + "client");
	if (!fs::safeWriteToFile(path, m_active_filename))
		warningstream << "Could not save skin selection to " << path << std::endl;
}

void ClientSkins::refreshLocalPlayer()
{
	LocalPlayer *player = m_client->getEnv().getLocalPlayer();
	if (player && player->getCAO())
		player->getCAO()->refreshTextures();
}
