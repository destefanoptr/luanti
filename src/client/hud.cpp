// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (C) 2010-2013 celeron55, Perttu Ahola <celeron55@gmail.com>
// Copyright (C) 2010-2013 blue42u, Jonathon Anderson <anderjon@umail.iu.edu>
// Copyright (C) 2010-2013 kwolekr, Ryan Kwolek <kwolekr@minetest.net>

#include "hud.h"
#include <cstdio>
#include <string>
#include <iostream>
#include <cmath>
#include "settings.h"
#include "util/numeric.h"
#include "log.h"
#include "client.h"
#include "inventory.h"
#include "shader.h"
#include "localplayer.h"
#include "camera.h"
#include "fontengine.h"
#include "guiscalingfilter.h"
#include "mesh.h"
#include "client/renderingengine.h"
#include "client/minimap.h"
#include "client/texturesource.h"
#include "client/item_visuals_manager.h"
#include "gui/touchcontrols.h"
#include "util/enriched_string.h"
#include "irrlicht_changes/CGUITTFont.h"
#include "gui/drawItemStack.h"
#include "client/totem_counter.h"
#include "client/client_waypoints.h"
#include "gettext.h"
#include "porting.h"
#include "util/string.h"
#include <algorithm>
#include <ICameraSceneNode.h>
#include <IMesh.h>

#define OBJECT_CROSSHAIR_LINE_SIZE 8
#define CROSSHAIR_LINE_SIZE 10

// Mineclonia (through hudbars) names the hunger statbar textures "hbhunger_*"
// and switches them to "mcl_hunger_*" while the hunger effect is active.
static bool isMinecloniaHungerBar(const HudElement *e)
{
	if (e->type != HUD_ELEM_STATBAR)
		return false;
	return e->text.find("hunger") != std::string::npos ||
			e->text2.find("hunger") != std::string::npos;
}

static void setting_changed_callback(const std::string &name, void *data)
{
	static_cast<Hud*>(data)->readScalingSetting();
}

Hud::Hud(Client *client, LocalPlayer *player,
		Inventory *inventory)
{
	driver            = RenderingEngine::get_video_driver();
	this->client      = client;
	this->player      = player;
	this->inventory   = inventory;

	readScalingSetting();
	g_settings->registerChangedCallback("dpi_change_notifier", setting_changed_callback, this);
	g_settings->registerChangedCallback("display_density_factor", setting_changed_callback, this);
	g_settings->registerChangedCallback("hud_scaling", setting_changed_callback, this);

	for (auto &hbar_color : hbar_colors)
		hbar_color = video::SColor(255, 255, 255, 255);

	tsrc = client->getTextureSource();

	v3f crosshair_color = g_settings->getV3F("crosshair_color").value_or(v3f());
	u32 cross_r = rangelim(myround(crosshair_color.X), 0, 255);
	u32 cross_g = rangelim(myround(crosshair_color.Y), 0, 255);
	u32 cross_b = rangelim(myround(crosshair_color.Z), 0, 255);
	u32 cross_a = rangelim(g_settings->getS32("crosshair_alpha"), 0, 255);
	crosshair_argb = video::SColor(cross_a, cross_r, cross_g, cross_b);

	v3f selectionbox_color = g_settings->getV3F("selectionbox_color").value_or(v3f());
	u32 sbox_r = rangelim(myround(selectionbox_color.X), 0, 255);
	u32 sbox_g = rangelim(myround(selectionbox_color.Y), 0, 255);
	u32 sbox_b = rangelim(myround(selectionbox_color.Z), 0, 255);
	selectionbox_argb = video::SColor(255, sbox_r, sbox_g, sbox_b);

	use_crosshair_image = tsrc->isKnownSourceImage("crosshair.png");
	use_object_crosshair_image = tsrc->isKnownSourceImage("object_crosshair.png");

	m_selection_boxes.clear();
	m_halo_boxes.clear();

	std::string mode_setting = g_settings->get("node_highlighting");

	if (mode_setting == "halo") {
		m_mode = HIGHLIGHT_HALO;
	} else if (mode_setting == "none") {
		m_mode = HIGHLIGHT_NONE;
	} else {
		m_mode = HIGHLIGHT_BOX;
	}

	// Initialize m_selection_material
	IShaderSource *shdrsrc = client->getShaderSource();
	if (m_mode == HIGHLIGHT_HALO) {
		auto shader_id = shdrsrc->getShaderRaw("selection_shader", true);
		m_selection_material.MaterialType = shdrsrc->getShaderInfo(shader_id).material;
	} else {
		m_selection_material.MaterialType = video::EMT_SOLID;
	}

	if (m_mode == HIGHLIGHT_BOX) {
		m_selection_material.Thickness =
			rangelim(g_settings->getS16("selectionbox_width"), 1, 5);
	} else if (m_mode == HIGHLIGHT_HALO) {
		m_selection_material.setTexture(0, tsrc->getTextureForMesh("halo.png"));
		m_selection_material.BackfaceCulling = true;
	} else {
		m_selection_material.MaterialType = video::EMT_SOLID;
	}

	// Initialize m_block_bounds_material
	m_block_bounds_material.MaterialType = video::EMT_SOLID;
	m_block_bounds_material.Thickness =
			rangelim(g_settings->getS16("selectionbox_width"), 1, 5);

	// Initialize m_entity_hitbox_material (show_entity_hitboxes)
	m_entity_hitbox_material.MaterialType = video::EMT_SOLID;
	m_entity_hitbox_material.Thickness =
			rangelim(g_settings->getS16("selectionbox_width"), 1, 5);

	// Initialize m_cobweb_border_material (block-like cobweb borders)
	m_cobweb_border_material.MaterialType = video::EMT_SOLID;
	m_cobweb_border_material.Thickness = 4;

	// Prepare mesh for compass drawing
	m_rotation_mesh_buffer.reset(new scene::SMeshBuffer());
	auto *b = m_rotation_mesh_buffer.get();
	auto &vertices = b->Vertices->Data;
	auto &indices = b->Indices->Data;
	vertices.resize(4);
	indices.resize(6);

	video::SColor white(255, 255, 255, 255);
	v3f normal(0.f, 0.f, 1.f);

	vertices[0] = video::S3DVertex(v3f(-1.f, -1.f, 0.f), normal, white, v2f(0.f, 1.f));
	vertices[1] = video::S3DVertex(v3f(-1.f,  1.f, 0.f), normal, white, v2f(0.f, 0.f));
	vertices[2] = video::S3DVertex(v3f( 1.f,  1.f, 0.f), normal, white, v2f(1.f, 0.f));
	vertices[3] = video::S3DVertex(v3f( 1.f, -1.f, 0.f), normal, white, v2f(1.f, 1.f));

	indices[0] = 0;
	indices[1] = 1;
	indices[2] = 2;
	indices[3] = 2;
	indices[4] = 3;
	indices[5] = 0;

	b->getMaterial().MaterialType = video::EMT_TRANSPARENT_ALPHA_CHANNEL;
	b->setHardwareMappingHint(scene::EHM_STATIC);
}

void Hud::readScalingSetting()
{
	m_hud_scaling      = g_settings->getFloat("hud_scaling", 0.5f, 20.0f);
	m_scale_factor     = m_hud_scaling * RenderingEngine::getDisplayDensity();
	m_hotbar_imagesize = std::floor(HOTBAR_IMAGE_SIZE *
		RenderingEngine::getDisplayDensity() + 0.5f);
	m_hotbar_imagesize *= m_hud_scaling;
	m_padding = m_hotbar_imagesize / 12;
}

Hud::~Hud()
{
	g_settings->deregisterAllChangedCallbacks(this);

	if (m_selection_mesh)
		m_selection_mesh->drop();
}

void Hud::drawItem(const ItemStack &item, const core::rect<s32>& rect,
		bool selected)
{
	if (selected) {
		/* draw highlighting around selected item */
		if (use_hotbar_selected_image) {
			core::rect<s32> imgrect2 = rect;
			imgrect2.UpperLeftCorner.X  -= (m_padding*2);
			imgrect2.UpperLeftCorner.Y  -= (m_padding*2);
			imgrect2.LowerRightCorner.X += (m_padding*2);
			imgrect2.LowerRightCorner.Y += (m_padding*2);
				video::ITexture *texture = tsrc->getTexture(hotbar_selected_image);
				core::dimension2di imgsize(texture->getOriginalSize());
			draw2DImageFilterScaled(driver, texture, imgrect2,
					core::rect<s32>(core::position2d<s32>(0,0), imgsize),
					NULL, hbar_colors, true);
		} else {
			video::SColor c_outside(255,255,0,0);
			//video::SColor c_outside(255,0,0,0);
			//video::SColor c_inside(255,192,192,192);
			s32 x1 = rect.UpperLeftCorner.X;
			s32 y1 = rect.UpperLeftCorner.Y;
			s32 x2 = rect.LowerRightCorner.X;
			s32 y2 = rect.LowerRightCorner.Y;
			// Black base borders
			driver->draw2DRectangle(c_outside,
				core::rect<s32>(
				v2s32(x1 - m_padding, y1 - m_padding),
				v2s32(x2 + m_padding, y1)
				), NULL);
			driver->draw2DRectangle(c_outside,
				core::rect<s32>(
				v2s32(x1 - m_padding, y2),
				v2s32(x2 + m_padding, y2 + m_padding)
				), NULL);
			driver->draw2DRectangle(c_outside,
				core::rect<s32>(
				v2s32(x1 - m_padding, y1),
					v2s32(x1, y2)
				), NULL);
			driver->draw2DRectangle(c_outside,
				core::rect<s32>(
					v2s32(x2, y1),
				v2s32(x2 + m_padding, y2)
				), NULL);
			/*// Light inside borders
			driver->draw2DRectangle(c_inside,
				core::rect<s32>(
					v2s32(x1 - padding/2, y1 - padding/2),
					v2s32(x2 + padding/2, y1)
				), NULL);
			driver->draw2DRectangle(c_inside,
				core::rect<s32>(
					v2s32(x1 - padding/2, y2),
					v2s32(x2 + padding/2, y2 + padding/2)
				), NULL);
			driver->draw2DRectangle(c_inside,
				core::rect<s32>(
					v2s32(x1 - padding/2, y1),
					v2s32(x1, y2)
				), NULL);
			driver->draw2DRectangle(c_inside,
				core::rect<s32>(
					v2s32(x2, y1),
					v2s32(x2 + padding/2, y2)
				), NULL);
			*/
		}
	}

	video::SColor bgcolor2(128, 0, 0, 0);
	if (!use_hotbar_image)
		driver->draw2DRectangle(bgcolor2, rect, NULL);
	drawItemStack(driver, g_fontengine->getFont(), item, rect, NULL,
		client, selected ? IT_ROT_SELECTED : IT_ROT_NONE);
}

// NOTE: selectitem = 0 -> no selected; selectitem is 1-based
// mainlist can be NULL, but draw the frame anyway.
void Hud::drawItems(v2s32 screen_pos, v2s32 screen_offset, s32 itemcount, v2f alignment,
		s32 inv_offset, InventoryList *mainlist, u16 selectitem, u16 direction,
		bool is_hotbar, const std::string &background_image)
{
	s32 height  = m_hotbar_imagesize + m_padding * 2;
	s32 width   = (itemcount - inv_offset) * (m_hotbar_imagesize + m_padding * 2);

	if (direction == HUD_DIR_TOP_BOTTOM || direction == HUD_DIR_BOTTOM_TOP) {
		s32 tmp = height;
		height = width;
		width = tmp;
	}

	// Position: screen_pos + screen_offset + alignment
	v2s32 pos(screen_offset.X * m_scale_factor, screen_offset.Y * m_scale_factor);
	pos += screen_pos;
	pos.X += (alignment.X - 1.0f) * (width * 0.5f);
	pos.Y += (alignment.Y - 1.0f) * (height * 0.5f);

	// Store the effective background image in a member variable, used by drawItem().
	// An inventory HUD element can override the player's hotbar image with text2.
	hotbar_image = background_image.empty() ?
			player->hotbar_image : background_image;
	use_hotbar_image = !hotbar_image.empty();

	// Store hotbar_selected_image in member variable, used by drawItem()
	if (hotbar_selected_image != player->hotbar_selected_image) {
		hotbar_selected_image = player->hotbar_selected_image;
		use_hotbar_selected_image = !hotbar_selected_image.empty();
	}

	// draw customized item background
	if (use_hotbar_image) {
		core::rect<s32> imgrect2(-m_padding/2, -m_padding/2,
			width+m_padding/2, height+m_padding/2);
		core::rect<s32> rect2 = imgrect2 + pos;
		video::ITexture *texture = tsrc->getTexture(hotbar_image);
		core::dimension2di imgsize(texture->getOriginalSize());
		draw2DImageFilterScaled(driver, texture, rect2,
			core::rect<s32>(core::position2d<s32>(0,0), imgsize),
			NULL, hbar_colors, true);
	}

	// Draw items
	core::rect<s32> imgrect(0, 0, m_hotbar_imagesize, m_hotbar_imagesize);
	const s32 list_max = std::min(itemcount, (s32) (mainlist ? mainlist->getSize() : 0 ));
	for (s32 i = inv_offset; i < list_max; i++) {
		s32 fullimglen = m_hotbar_imagesize + m_padding * 2;

		v2s32 steppos;
		switch (direction) {
		case HUD_DIR_RIGHT_LEFT:
			steppos = v2s32(m_padding + (list_max - 1 - i - inv_offset) * fullimglen, m_padding);
			break;
		case HUD_DIR_TOP_BOTTOM:
			steppos = v2s32(m_padding, m_padding + (i - inv_offset) * fullimglen);
			break;
		case HUD_DIR_BOTTOM_TOP:
			steppos = v2s32(m_padding, m_padding + (list_max - 1 - i - inv_offset) * fullimglen);
			break;
		default:
			steppos = v2s32(m_padding + (i - inv_offset) * fullimglen, m_padding);
			break;
		}

		core::rect<s32> item_rect = imgrect + pos + steppos;

		drawItem(mainlist->getItem(i), item_rect, (i + 1) == selectitem);

		if (is_hotbar && g_touchcontrols)
			g_touchcontrols->registerHotbarRect(i, item_rect);
	}
}

bool Hud::hasElementOfType(HudElementType type)
{
	for (auto const &e : player->hud.getElements()) {
		if (e && e->type == type)
			return true;
	}
	for (auto const &e : player->csm_hud.getElements()) {
		if (e && e->type == type)
			return true;
	}
	return false;
}

// Calculates screen position of a world point. Returns true if it is visible
// (in front of the player), else false. The position is in BS units.
bool Hud::calculateScreenPos(const v3s16 &camera_offset, const v3f &world_pos_bs,
		v2s32 *pos)
{
	v3f w_pos = world_pos_bs;
	scene::ICameraSceneNode* camera =
		client->getSceneManager()->getActiveCamera();
	w_pos -= intToFloat(camera_offset, BS);
	core::matrix4 trans = camera->getProjectionMatrix();
	trans *= camera->getViewMatrix();
	f32 transformed_pos[4] = { w_pos.X, w_pos.Y, w_pos.Z, 1.0f };
	trans.multiplyWith1x4Matrix(transformed_pos);
	if (transformed_pos[3] < 0)
		return false;
	f32 zDiv = transformed_pos[3] == 0.0f ? 1.0f :
		core::reciprocal(transformed_pos[3]);
	pos->X = m_screensize.X * (0.5 * transformed_pos[0] * zDiv + 0.5);
	pos->Y = m_screensize.Y * (0.5 - transformed_pos[1] * zDiv * 0.5);
	return true;
}

void Hud::drawLuaElements(const v3s16 &camera_offset, bool only_unhidable)
{
	const u32 text_height = g_fontengine->getTextHeight();
	gui::IGUIFont *const font = g_fontengine->getFont();

	std::vector<HudElement*> elems;

	elems.reserve(player->hud.getElements().size() + player->csm_hud.getElements().size());
	for (auto const &e : player->hud.getElements()) {
		if (e)
			elems.push_back(e.get());
	}
	for (auto const &e : player->csm_hud.getElements()) {
		if (e)
			elems.push_back(e.get());
	}

	// Add builtin elements if the server doesn't send them.
	// Declared here such that they have the same lifetime as the elems vector
	HudElement minimap;
	HudElement hotbar;
	if (client->getProtoVersion() < 44 && (player->hud_flags & HUD_FLAG_MINIMAP_VISIBLE)) {
		minimap = {HUD_ELEM_MINIMAP, v2f(1, 0), "", v2f(), "", 0 , 0, 0, v2f(-1, 1),
				v2f(-10, 10), v3f(), v2f(256.0f, 256.0f), 0, "", 0};
		elems.push_back(&minimap);
	}
	if (client->getProtoVersion() < 46 && player->hud_flags & HUD_FLAG_HOTBAR_VISIBLE) {
		hotbar = {HUD_ELEM_HOTBAR, v2f(0.5, 1), "", v2f(), "", 0 , 0, 0, v2f(0, -1),
				v2f(0, -4), v3f(), v2f(), 0, "", 0};
		elems.push_back(&hotbar);
	}

	// Reorder by Z-index for rendering
	// Note: we don't guarantee rendering in ID order, but it used to work so let's keep it.
	std::stable_sort(elems.begin(), elems.end(), [] (HudElement *l, HudElement *r) {
		return l->z_index < r->z_index;
	});

	for (HudElement *e : elems) {
		if (only_unhidable && e->hideable)
			continue;

		v2s32 pos(floor(e->pos.X * (float) m_screensize.X + 0.5),
				floor(e->pos.Y * (float) m_screensize.Y + 0.5));
		switch (e->type) {
			case HUD_ELEM_TEXT: {
				unsigned int font_size = g_fontengine->getDefaultFontSize();

				if (e->size.X > 0)
					font_size *= e->size.X;

#ifdef __ANDROID__
				// The text size on Android is not proportional with the actual scaling
				// FIXME: why do we have such a weird unportable hack??
				if (font_size > 3 && e->offset.X < -20)
					font_size -= 3;
#endif
				auto textfont = g_fontengine->getFont(FontSpec(font_size,
					(e->style & HUD_STYLE_MONO) ? FM_Mono : FM_Unspecified,
					e->style & HUD_STYLE_BOLD, e->style & HUD_STYLE_ITALIC));

				gui::CGUITTFont *ttfont = nullptr;
				if (textfont->getType() == gui::EGFT_CUSTOM)
					ttfont = static_cast<gui::CGUITTFont *>(textfont);

				u32 num = e->number;
				u8 alpha = (num >> 24) & 0xFF;
				if (alpha == 0)
					alpha = 0xFF; // Backwards compatibility

				video::SColor color = video::SColor(alpha,
						(num >> 16) & 0xFF,
						(num >> 8)  & 0xFF,
						(num >> 0)  & 0xFF);

				EnrichedString text(unescape_string(utf8_to_wide(e->text)), color);
				core::dimension2d<u32> textsize = textfont->getDimension(text.c_str());

				v2s32 offset(0, (e->align.Y - 1.0) * (textsize.Height / 2));
				core::rect<s32> size(0, 0, m_scale_factor, text_height * m_scale_factor);
				v2s32 offs(e->offset.X * m_scale_factor,
						e->offset.Y * m_scale_factor);

				// Draw each line
				// See also: GUIFormSpecMenu::parseLabel
				size_t str_pos = 0;
				while (str_pos < text.size()) {
					EnrichedString line = text.getNextLine(&str_pos);

					core::dimension2d<u32> linesize = textfont->getDimension(line.c_str());
					v2s32 line_offset((e->align.X - 1.0) * (linesize.Width / 2), 0);
					if (ttfont)
						ttfont->draw(line, size + pos + offset + offs + line_offset);
					else
						textfont->draw(line.c_str(), size + pos + offset + offs + line_offset, color);
					offset.Y += linesize.Height;
				}
				break; }
			case HUD_ELEM_STATBAR: {
				v2s32 offs(e->offset.X, e->offset.Y);
				// Draw the saturation before the hunger icons, so the yellow
				// squares stay behind them.
				if (isMinecloniaHungerBar(e))
					drawSaturationOverlay(e);
				drawStatbar(pos, HUD_CORNER_UPPER, e->dir, e->text, e->text2,
					e->number, e->item, offs, e->size);
				break; }
			case HUD_ELEM_INVENTORY: {
				InventoryList *inv = inventory->getList(e->text);
				if (!inv)
					warningstream << "HUD: Unknown inventory list. name=" << e->text << std::endl;
				drawItems(pos, v2s32(e->offset.X, e->offset.Y), e->number, e->align, 0,
					inv, e->item, e->dir, false, e->text2);
				break; }
			case HUD_ELEM_WAYPOINT: {
				if (!calculateScreenPos(camera_offset, e->world_pos * BS, &pos))
					break;

				pos += v2s32(e->offset.X, e->offset.Y);
				video::SColor color(255, (e->number >> 16) & 0xFF,
										 (e->number >> 8)  & 0xFF,
										 (e->number >> 0)  & 0xFF);
				std::wstring text = unescape_translate(utf8_to_wide(e->name));
				const std::string &unit = e->text;
				// Waypoints reuse the item field to store precision,
				// item = precision + 1 and item = 0 <=> precision = 10 for backwards compatibility.
				// Also see `push_hud_element`.
				u32 item = e->item;
				float precision = (item == 0) ? 10.0f : (item - 1.f);
				bool draw_precision = precision > 0;

				core::rect<s32> bounds(0, 0, font->getDimension(text.c_str()).Width, (draw_precision ? 2:1) * text_height);
				pos.Y += (e->align.Y - 1.0) * bounds.getHeight() / 2;
				bounds += pos;
				font->draw(text.c_str(), bounds + v2s32((e->align.X - 1.0) * bounds.getWidth() / 2, 0), color);
				if (draw_precision) {
					std::ostringstream os;
					v3f p_pos = player->getPosition() / BS;
					float distance = std::floor(precision * p_pos.getDistanceFrom(e->world_pos)) / precision;
					os << distance << unit;
					text = unescape_translate(utf8_to_wide(os.str()));
					bounds.LowerRightCorner.X = bounds.UpperLeftCorner.X + font->getDimension(text.c_str()).Width;
					font->draw(text.c_str(), bounds + v2s32((e->align.X - 1.0f) * bounds.getWidth() / 2, text_height), color);
				}
				break; }
			case HUD_ELEM_IMAGE_WAYPOINT: {
				if (!calculateScreenPos(camera_offset, e->world_pos * BS, &pos))
					break;
				[[fallthrough]];
			}
			case HUD_ELEM_IMAGE: {
				video::ITexture *texture = tsrc->getTexture(e->text);
				if (!texture)
					continue;

				const video::SColor color(255, 255, 255, 255);
				const video::SColor colors[] = {color, color, color, color};
				core::dimension2di imgsize(texture->getOriginalSize());
				v2s32 dstsize(imgsize.Width * e->scale.X * m_scale_factor,
				              imgsize.Height * e->scale.Y * m_scale_factor);
				if (e->scale.X < 0)
					dstsize.X = m_screensize.X * (e->scale.X * -0.01);
				if (e->scale.Y < 0)
					dstsize.Y = m_screensize.Y * (e->scale.Y * -0.01);
				v2s32 offset((e->align.X - 1.0) * dstsize.X / 2,
				             (e->align.Y - 1.0) * dstsize.Y / 2);
				core::rect<s32> rect(0, 0, dstsize.X, dstsize.Y);
				rect += pos + offset + v2s32(e->offset.X * m_scale_factor,
				                             e->offset.Y * m_scale_factor);
				draw2DImageFilterScaled(driver, texture, rect,
					core::rect<s32>(core::position2d<s32>(0,0), imgsize),
					NULL, colors, true);
				break; }
			case HUD_ELEM_COMPASS: {
				video::ITexture *texture = tsrc->getTexture(e->text);
				if (!texture)
					continue;

				// Positionning :
				v2s32 dstsize(e->size.X, e->size.Y);
				if (e->size.X < 0)
					dstsize.X = m_screensize.X * (e->size.X * -0.01);
				if (e->size.Y < 0)
					dstsize.Y = m_screensize.Y * (e->size.Y * -0.01);

				if (dstsize.X <= 0 || dstsize.Y <= 0)
					continue; // Avoid zero divides

				// Angle according to camera view
				scene::ICameraSceneNode *cam = client->getSceneManager()->getActiveCamera();
				v3f fore = cam->getAbsoluteTransformation()
						.rotateAndScaleVect(v3f(0.f, 0.f, 1.f));
				int angle = - fore.getHorizontalAngle().Y;

				// Limit angle and ajust with given offset
				angle = (angle + (int)e->number) % 360;

				core::rect<s32> dstrect(0, 0, dstsize.X, dstsize.Y);
				dstrect += pos + v2s32(
								(e->align.X - 1.0) * dstsize.X / 2,
								(e->align.Y - 1.0) * dstsize.Y / 2) +
						v2s32(e->offset.X * m_hud_scaling, e->offset.Y * m_hud_scaling);

				switch (e->dir) {
				case HUD_COMPASS_ROTATE:
					drawCompassRotate(e, texture, dstrect, angle);
					break;
				case HUD_COMPASS_ROTATE_REVERSE:
					drawCompassRotate(e, texture, dstrect, -angle);
					break;
				case HUD_COMPASS_TRANSLATE:
					drawCompassTranslate(e, texture, dstrect, angle);
					break;
				case HUD_COMPASS_TRANSLATE_REVERSE:
					drawCompassTranslate(e, texture, dstrect, -angle);
					break;
				default:
					break;
				}
				break; }
			case HUD_ELEM_MINIMAP: {
				if (!client->getMinimap())
					break;
				// Draw a minimap of size "size"
				v2s32 dstsize(e->size.X * m_scale_factor,
				              e->size.Y * m_scale_factor);

				// Only one percentage is supported to avoid distortion.
				if (e->size.X < 0)
					dstsize.X = dstsize.Y = m_screensize.X * (e->size.X * -0.01);
				else if (e->size.Y < 0)
					dstsize.X = dstsize.Y = m_screensize.Y * (e->size.Y * -0.01);

				if (dstsize.X <= 0 || dstsize.Y <= 0)
					continue;

				v2s32 offset((e->align.X - 1.0) * dstsize.X / 2,
				             (e->align.Y - 1.0) * dstsize.Y / 2);
				core::rect<s32> rect(0, 0, dstsize.X, dstsize.Y);
				rect += pos + offset + v2s32(e->offset.X * m_scale_factor,
				                             e->offset.Y * m_scale_factor);
				client->getMinimap()->drawMinimap(rect);
				break; }
			case HUD_ELEM_HOTBAR: {
				drawHotbar(pos, e->offset, e->dir, e->align);
				break; }
			default:
				infostream << "Hud::drawLuaElements: ignoring drawform " << e->type
					<< " due to unrecognized type" << std::endl;
		}
	}
}

void Hud::drawClientWaypoints(const v3s16 &camera_offset)
{
	ClientWaypoints *waypoints = client->getClientWaypoints();
	if (!waypoints || !waypoints->isLoaded() || !waypoints->isEnabled())
		return;

	const auto &list = waypoints->getAll();
	if (list.empty())
		return;

	gui::IGUIFont *const font = g_fontengine->getFont();
	const v3f player_pos = player->getPosition() / BS;

	for (const auto &wp : list) {
		if (!wp.visible)
			continue;

		v2s32 pos;
		if (!calculateScreenPos(camera_offset, wp.pos * BS, &pos))
			continue;

		const video::SColor color = ClientWaypoints::getColor(wp.color);
		const s32 radius = std::max<s32>(3,
				(s32)std::lround(5.0f * m_scale_factor));

		auto draw_diamond = [&] (s32 r, const video::SColor &c) {
			driver->draw2DLine(v2s32(pos.X, pos.Y - r),
					v2s32(pos.X + r, pos.Y), c);
			driver->draw2DLine(v2s32(pos.X + r, pos.Y),
					v2s32(pos.X, pos.Y + r), c);
			driver->draw2DLine(v2s32(pos.X, pos.Y + r),
					v2s32(pos.X - r, pos.Y), c);
			driver->draw2DLine(v2s32(pos.X - r, pos.Y),
					v2s32(pos.X, pos.Y - r), c);
		};
		draw_diamond(radius + 1, video::SColor(200, 0, 0, 0));
		draw_diamond(radius, color);

		// Name above the marker
		std::wstring name = utf8_to_wide(wp.name);
		core::dimension2d<u32> name_dim = font->getDimension(name.c_str());
		core::rect<s32> name_rect(pos.X - (s32)name_dim.Width / 2,
				pos.Y - radius - (s32)name_dim.Height - 3,
				pos.X - (s32)name_dim.Width / 2 + (s32)name_dim.Width,
				pos.Y - radius - 3);
		font->draw(name.c_str(), name_rect + v2s32(1, 1),
				video::SColor(200, 0, 0, 0));
		font->draw(name.c_str(), name_rect, color);

		// Distance below the marker
		const s32 distance = (s32)std::floor(
				player_pos.getDistanceFrom(wp.pos) + 0.5f);
		std::wstring dist = utf8_to_wide(std::to_string(distance) + "m");
		core::dimension2d<u32> dist_dim = font->getDimension(dist.c_str());
		core::rect<s32> dist_rect(pos.X - (s32)dist_dim.Width / 2,
				pos.Y + radius + 3,
				pos.X - (s32)dist_dim.Width / 2 + (s32)dist_dim.Width,
				pos.Y + radius + 3 + (s32)dist_dim.Height);
		font->draw(dist.c_str(), dist_rect + v2s32(1, 1),
				video::SColor(200, 0, 0, 0));
		font->draw(dist.c_str(), dist_rect, color);
	}
}

void Hud::drawCompassTranslate(HudElement *e, video::ITexture *texture,
		const core::rect<s32> &rect, int angle)
{
	const video::SColor color(255, 255, 255, 255);
	const video::SColor colors[] = {color, color, color, color};

	// Compute source image scaling
	core::dimension2di imgsize(texture->getOriginalSize());
	core::rect<s32> srcrect(0, 0, imgsize.Width, imgsize.Height);

	v2s32 dstsize(rect.getHeight() * e->scale.X * imgsize.Width / imgsize.Height,
			rect.getHeight() * e->scale.Y);

	// Avoid infinite loop
	if (dstsize.X <= 0 || dstsize.Y <= 0)
		return;

	core::rect<s32> tgtrect(0, 0, dstsize.X, dstsize.Y);
	tgtrect +=  v2s32(
				(rect.getWidth() - dstsize.X) / 2,
				(rect.getHeight() - dstsize.Y) / 2) +
			rect.UpperLeftCorner;

	int offset = angle * dstsize.X / 360;

	tgtrect += v2s32(offset, 0);

	// Repeat image as much as needed
	while (tgtrect.UpperLeftCorner.X > rect.UpperLeftCorner.X)
		tgtrect -= v2s32(dstsize.X, 0);

	draw2DImageFilterScaled(driver, texture, tgtrect, srcrect, &rect, colors, true);
	tgtrect += v2s32(dstsize.X, 0);

	while (tgtrect.UpperLeftCorner.X < rect.LowerRightCorner.X) {
		draw2DImageFilterScaled(driver, texture, tgtrect, srcrect, &rect, colors, true);
		tgtrect += v2s32(dstsize.X, 0);
	}
}

void Hud::drawCompassRotate(HudElement *e, video::ITexture *texture,
		const core::rect<s32> &rect, int angle)
{
	core::rect<s32> oldViewPort = driver->getViewPort();
	core::matrix4 oldProjMat = driver->getTransform(video::ETS_PROJECTION);
	core::matrix4 oldViewMat = driver->getTransform(video::ETS_VIEW);

	core::matrix4 Matrix;
	Matrix.makeIdentity();
	Matrix.setRotationDegrees(v3f(0.f, 0.f, angle));

	driver->setViewPort(rect);
	driver->setTransform(video::ETS_PROJECTION, core::matrix4());
	driver->setTransform(video::ETS_VIEW, core::matrix4());
	driver->setTransform(video::ETS_WORLD, Matrix);

	auto &material = m_rotation_mesh_buffer->getMaterial();
	material.TextureLayers[0].Texture = texture;
	driver->setMaterial(material);
	driver->drawMeshBuffer(m_rotation_mesh_buffer.get());

	driver->setTransform(video::ETS_WORLD, core::matrix4());
	driver->setTransform(video::ETS_VIEW, oldViewMat);
	driver->setTransform(video::ETS_PROJECTION, oldProjMat);

	// restore the view area
	driver->setViewPort(oldViewPort);
}

void Hud::drawStatbar(v2s32 pos, u16 corner, u16 drawdir,
		const std::string &texture, const std::string &bgtexture,
		s32 count, s32 maxcount, v2s32 offset, v2f size)
{
	const video::SColor color(255, 255, 255, 255);
	const video::SColor colors[] = {color, color, color, color};

	video::ITexture *stat_texture = tsrc->getTexture(texture);
	if (!stat_texture)
		return;

	video::ITexture *stat_texture_bg = nullptr;
	if (!bgtexture.empty()) {
		stat_texture_bg = tsrc->getTexture(bgtexture);
	}

	core::dimension2di srcd(stat_texture->getOriginalSize());
	core::dimension2di dstd;
	if (size == v2f()) {
		dstd = srcd;
		dstd.Height *= m_scale_factor;
		dstd.Width  *= m_scale_factor;
		offset.X *= m_scale_factor;
		offset.Y *= m_scale_factor;
	} else {
		dstd.Height = size.Y * m_scale_factor;
		dstd.Width  = size.X * m_scale_factor;
		offset.X *= m_scale_factor;
		offset.Y *= m_scale_factor;
	}

	v2s32 p = pos;
	if (corner & HUD_CORNER_LOWER)
		p -= dstd.Height;

	p += offset;

	v2s32 steppos;
	switch (drawdir) {
		case HUD_DIR_RIGHT_LEFT:
			steppos = v2s32(-1, 0);
			break;
		case HUD_DIR_TOP_BOTTOM:
			steppos = v2s32(0, 1);
			break;
		case HUD_DIR_BOTTOM_TOP:
			steppos = v2s32(0, -1);
			break;
		default:
			// From left to right
			steppos = v2s32(1, 0);
			break;
	}

	auto calculate_clipping_rect = [] (core::dimension2di src,
			v2s32 steppos) -> core::rect<s32> {

		// Create basic rectangle
		core::rect<s32> rect(0, 0,
			src.Width  - std::abs(steppos.X) * src.Width / 2,
			src.Height - std::abs(steppos.Y) * src.Height / 2
		);
		// Move rectangle left or down
		if (steppos.X == -1)
			rect += v2s32(src.Width / 2, 0);
		if (steppos.Y == -1)
			rect += v2s32(0, src.Height / 2);
		return rect;
	};
	// Rectangles for 1/2 the actual value to display
	core::rect<s32> srchalfrect, dsthalfrect;
	// Rectangles for 1/2 the "off state" texture
	core::rect<s32> srchalfrect2, dsthalfrect2;

	if (count % 2 == 1 || maxcount % 2 == 1) {
		// Need to draw halves: Calculate rectangles
		srchalfrect  = calculate_clipping_rect(srcd, steppos);
		dsthalfrect  = calculate_clipping_rect(dstd, steppos);
		srchalfrect2 = calculate_clipping_rect(srcd, steppos * -1);
		dsthalfrect2 = calculate_clipping_rect(dstd, steppos * -1);
	}

	steppos.X *= dstd.Width;
	steppos.Y *= dstd.Height;

	// Draw full textures
	for (s32 i = 0; i < count / 2; i++) {
		core::rect<s32> srcrect(0, 0, srcd.Width, srcd.Height);
		core::rect<s32> dstrect(0, 0, dstd.Width, dstd.Height);

		dstrect += p;
		draw2DImageFilterScaled(driver, stat_texture,
			dstrect, srcrect, NULL, colors, true);
		p += steppos;
	}

	if (count % 2 == 1) {
		// Draw half a texture
		draw2DImageFilterScaled(driver, stat_texture,
			dsthalfrect + p, srchalfrect, NULL, colors, true);

		if (stat_texture_bg && maxcount > count) {
			draw2DImageFilterScaled(driver, stat_texture_bg,
					dsthalfrect2 + p, srchalfrect2,
					NULL, colors, true);
			p += steppos;
		}
	}

	if (stat_texture_bg && maxcount > count) {
		// Draw "off state" textures
		s32 start_offset;
		if (count % 2 == 1)
			start_offset = count / 2 + 1;
		else
			start_offset = count / 2;
		for (s32 i = start_offset; i < maxcount / 2; i++) {
			core::rect<s32> srcrect(0, 0, srcd.Width, srcd.Height);
			core::rect<s32> dstrect(0, 0, dstd.Width, dstd.Height);

			dstrect += p;
			draw2DImageFilterScaled(driver, stat_texture_bg,
					dstrect, srcrect,
					NULL, colors, true);
			p += steppos;
		}

				if (maxcount % 2 == 1) {
			draw2DImageFilterScaled(driver, stat_texture_bg,
					dsthalfrect + p, srchalfrect, NULL, colors, true);
		}
	}
}

// Draws the saturation that Mineclonia keeps hidden. One saturation point is
// one half of a hunger icon, exactly like the AppleSkin mod of Minecraft.
void Hud::drawSaturationOverlay(const HudElement *e)
{
	if (!g_settings->getBool("saturation_hud_enabled"))
		return;
	if (!player)
		return;
	// A negative value means no hunger bar value is available. The number
	// then shows "?" instead of lying with a made-up value.
	const bool unknown = player->saturation < 0.0f;
	const bool estimated = !player->saturation_exact;

	video::ITexture *texture = tsrc->getTexture(e->text);
	if (!texture)
		return;

	// Same geometry as drawStatbar().
	core::dimension2di srcd(texture->getOriginalSize());
	core::dimension2di dstd;
	if (e->size == v2f()) {
		dstd = srcd;
		dstd.Height *= m_scale_factor;
		dstd.Width  *= m_scale_factor;
	} else {
		dstd.Height = e->size.Y * m_scale_factor;
		dstd.Width  = e->size.X * m_scale_factor;
	}
	if (dstd.Width <= 0 || dstd.Height <= 0)
		return;

	const v2s32 pos(
			floor(e->pos.X * (float)m_screensize.X + 0.5),
			floor(e->pos.Y * (float)m_screensize.Y + 0.5));
	v2s32 p = pos + v2s32(e->offset.X * m_scale_factor,
			e->offset.Y * m_scale_factor);
	// Nudge the overlay a little to the left (the statbar itself stays put).
	p.X -= std::max<s32>(1, (s32)std::round(4.0f * m_scale_factor));

	// Number of half-icons to fill. Round to the nearest half icon.
	const s32 max_units = e->item > 0 ? (s32)e->item : 20;
	const s32 units = std::min<s32>(
			(s32)std::floor(player->saturation + 0.5f), max_units);

	// Also show the value as text above the bar, so it stays readable when
	// the squares are covered by other HUD elements.
	if (e->dir == HUD_DIR_LEFT_RIGHT || e->dir == HUD_DIR_RIGHT_LEFT) {
		gui::IGUIFont *font = g_fontengine->getFont();
		const s32 icons = std::max<s32>(1, max_units / 2);
		const s32 bar_width = icons * dstd.Width;
		const s32 left = e->dir == HUD_DIR_RIGHT_LEFT ?
				p.X - bar_width + dstd.Width : p.X;
		std::string label;
		if (unknown) {
			label = "?/" + std::to_string(max_units);
		} else {
			const float shown = std::max(0.0f,
					std::min(player->saturation, (float)max_units));
			char buf[32];
			snprintf(buf, sizeof(buf), "%.1f/%d", shown, max_units);
			label = (estimated ? "~" : "") + std::string(buf);
		}
		std::wstring text = utf8_to_wide(label);
		const s32 text_width = font->getDimension(text.c_str()).Width;
		const s32 text_height = g_fontengine->getTextHeight();
		const core::rect<s32> text_rect(0, 0, text_width, text_height);
		const v2s32 text_pos(left + (bar_width - text_width) / 2,
				p.Y - text_height - 2);
		font->draw(text.c_str(), text_rect + text_pos + v2s32(1, 1),
				video::SColor(255, 0, 0, 0));
		font->draw(text.c_str(), text_rect + text_pos, unknown ?
				video::SColor(200, 200, 200, 200) :
				video::SColor(255, 255, 230, 90));
	}

	if (unknown || units <= 0)
		return;

	const bool horizontal = e->dir == HUD_DIR_LEFT_RIGHT ||
			e->dir == HUD_DIR_RIGHT_LEFT;
	const s32 half = horizontal ? dstd.Width / 2 : dstd.Height / 2;
	if (half <= 0)
		return;

	// Rectangle of the half-icon at the given index, in draw order.
	auto half_rect = [&] (s32 index) -> core::rect<s32> {
		if (horizontal) {
			s32 x = e->dir == HUD_DIR_RIGHT_LEFT ?
					p.X + dstd.Width - (index + 1) * half :
					p.X + index * half;
			return core::rect<s32>(x, p.Y, x + half, p.Y + dstd.Height);
		}
		s32 y = e->dir == HUD_DIR_BOTTOM_TOP ?
				p.Y + dstd.Height - (index + 1) * half :
				p.Y + index * half;
		return core::rect<s32>(p.X, y, p.X + dstd.Width, y + half);
	};

	auto unite = [] (const core::rect<s32> &a, const core::rect<s32> &b) {
		return core::rect<s32>(
				std::min(a.UpperLeftCorner.X, b.UpperLeftCorner.X),
				std::min(a.UpperLeftCorner.Y, b.UpperLeftCorner.Y),
				std::max(a.LowerRightCorner.X, b.LowerRightCorner.X),
				std::max(a.LowerRightCorner.Y, b.LowerRightCorner.Y));
	};

	// Dark border and yellow fill, so the squares stand out on any background.
	auto draw_cell = [&] (const core::rect<s32> &cell) {
		core::rect<s32> outer = cell;
		outer.UpperLeftCorner -= v2s32(1, 1);
		outer.LowerRightCorner += v2s32(1, 1);
		driver->draw2DRectangle(video::SColor(200, 45, 32, 0), outer);

		core::rect<s32> inner = cell;
		inner.UpperLeftCorner += v2s32(1, 1);
		inner.LowerRightCorner -= v2s32(1, 1);
		if (inner.getWidth() <= 0 || inner.getHeight() <= 0)
			return;
		driver->draw2DRectangle(video::SColor(255, 255, 215, 40), inner);
	};

	// Full squares first, then one half square if the value is odd.
	const s32 full = units / 2;
	for (s32 i = 0; i < full; i++)
		draw_cell(unite(half_rect(i * 2), half_rect(i * 2 + 1)));
	if (units % 2 == 1)
		draw_cell(half_rect(full * 2));
}

// Returns the screen rectangle covered by the hotbar. Used to anchor the armor
// HUD next to the hotbar.
static core::rect<s32> getHotbarScreenRect(LocalPlayer *player,
		const v2u32 &screensize, s32 icon_size, s32 padding, f32 scale_factor)
{
	const HudElement *hotbar = nullptr;
	for (const auto &e : player->hud.getElements()) {
		if (e && e->type == HUD_ELEM_HOTBAR) {
			hotbar = e.get();
			break;
		}
	}
	if (!hotbar) {
		for (const auto &e : player->csm_hud.getElements()) {
			if (e && e->type == HUD_ELEM_HOTBAR) {
				hotbar = e.get();
				break;
			}
		}
	}

	// Defaults of the hotbar element that builtin adds for old servers.
	v2f pos(0.5f, 1.0f);
	v2f align(0.0f, -1.0f);
	v2f offset(0.0f, -4.0f);
	u16 dir = HUD_DIR_LEFT_RIGHT;
	if (hotbar) {
		pos = hotbar->pos;
		align = hotbar->align;
		offset = hotbar->offset;
		dir = hotbar->dir;
	}

	s32 cell = icon_size + padding * 2;
	s32 count = std::max<s32>(1, player->getMaxHotbarItemcount());
	s32 width = count * cell;
	s32 height = cell;
	if (dir == HUD_DIR_TOP_BOTTOM || dir == HUD_DIR_BOTTOM_TOP)
		std::swap(width, height);

	v2s32 p(std::floor(pos.X * (float)screensize.X + 0.5f),
			std::floor(pos.Y * (float)screensize.Y + 0.5f));
	p += v2s32(offset.X * scale_factor, offset.Y * scale_factor);
	p.X += (align.X - 1.0f) * width * 0.5f;
	p.Y += (align.Y - 1.0f) * height * 0.5f;
	return core::rect<s32>(p, core::dimension2di(width, height));
}

// Anchors a small HUD group (armor icons, totem counter) at one of the
// positions selectable in the pause menu. Unknown values fall back to the
// bottom left corner, like the settings menu does.
static v2s32 getHudGroupOrigin(const std::string &position,
		const v2u32 &screensize, LocalPlayer *player, s32 icon_size,
		s32 padding, f32 scale_factor, s32 group_w, s32 group_h)
{
	v2s32 origin;
	const s32 gap = std::max<s32>(2, padding);
	const s32 margin = std::max<s32>(icon_size / 2, 4);

	if (position == "left_of_hotbar" || position == "right_of_hotbar" ||
			position == "above_hotbar") {
		core::rect<s32> hotbar = getHotbarScreenRect(player, screensize,
				icon_size, padding, scale_factor);
		if (position == "left_of_hotbar") {
			origin.X = hotbar.UpperLeftCorner.X - gap * 2 - group_w;
			origin.Y = hotbar.LowerRightCorner.Y - group_h;
		} else if (position == "right_of_hotbar") {
			origin.X = hotbar.LowerRightCorner.X + gap * 2;
			origin.Y = hotbar.LowerRightCorner.Y - group_h;
		} else {
			origin.X = (hotbar.UpperLeftCorner.X + hotbar.LowerRightCorner.X) / 2 - group_w / 2;
			origin.Y = hotbar.UpperLeftCorner.Y - gap * 2 - group_h;
		}
	} else if (position == "top_left") {
		origin = v2s32(margin, margin);
	} else if (position == "top_right") {
		origin = v2s32((s32)screensize.X - margin - group_w, margin);
	} else if (position == "bottom_right") {
		origin = v2s32((s32)screensize.X - margin - group_w,
				(s32)screensize.Y - margin - group_h);
	} else {
		origin = v2s32(margin, (s32)screensize.Y - margin - group_h);
	}

	// Keep the HUD on screen even on small windows
	origin.X = core::clamp(origin.X, 4, std::max<s32>(4, (s32)screensize.X - group_w - 4));
	origin.Y = core::clamp(origin.Y, 4, std::max<s32>(4, (s32)screensize.Y - group_h - 4));
	return origin;
}

void Hud::drawArmorHud()
{
	if (!player || !inventory)
		return;
	if (!g_settings->getBool("armor_hud_enabled"))
		return;

	InventoryList *armor = inventory->getList("armor");
	if (!armor)
		return;

	// Collect the equipped armor pieces. Mineclonia (like MineClone2) stores
	// them in slots 2..5 (helmet, chestplate, leggings, boots), while simpler
	// armor mods use 1..4. The list size tells us which layout to expect.
	const u32 first_slot = armor->getSize() >= 5 ? 2 : 1;
	std::vector<const ItemStack *> pieces;
	for (u32 i = first_slot; i <= armor->getSize() && pieces.size() < 4; i++) {
		const ItemStack &item = armor->getItem(i - 1);
		if (!item.empty())
			pieces.push_back(&item);
	}
	if (pieces.empty())
		return;

	const std::string position = g_settings->get("armor_hud_position");
	const std::string durability = g_settings->get("armor_hud_durability");
	const bool vertical = g_settings->get("armor_hud_orientation") != "horizontal";

	const s32 icon = std::max<s32>(m_hotbar_imagesize, 8);
	const s32 gap = std::max<s32>(2, m_padding);
	const s32 cell = icon + gap;
	const s32 pieces_count = (s32)pieces.size();
	const s32 group_w = vertical ? icon : pieces_count * cell - gap;
	const s32 group_h = vertical ? pieces_count * cell - gap : icon;

	const v2s32 origin = getHudGroupOrigin(position, m_screensize, player,
			icon, m_padding, m_scale_factor, group_w, group_h);

	const IItemDefManager *idef = client->getItemDefManager();
	const u32 font_size = std::max<u32>(9,
			(u32)std::round(g_fontengine->getDefaultFontSize() * m_hud_scaling * 0.85f));
	gui::IGUIFont *const hud_font = g_fontengine->getFont(font_size);

	for (s32 i = 0; i < pieces_count; i++) {
		const ItemStack &item = *pieces[i];
		v2s32 p = origin;
		if (vertical)
			p.Y += i * cell;
		else
			p.X += i * cell;
		core::rect<s32> rect(p.X, p.Y, p.X + icon, p.Y + icon);

		// Icon background and inventory image of the armor piece
		driver->draw2DRectangle(video::SColor(110, 0, 0, 0), rect);
		const ItemDefinition &def = item.getDefinition(idef);
		video::ITexture *tex = client->getItemVisualsManager()->getInventoryTexture(item,
				client);
		if (tex) {
			const video::SColor white(255, 255, 255, 255);
			const video::SColor colors[] = {white, white, white, white};
			core::dimension2di imgsize(tex->getOriginalSize());
			draw2DImageFilterScaled(driver, tex, rect,
					core::rect<s32>(core::position2d<s32>(0, 0), imgsize),
					nullptr, colors, true);
		}

		if (durability == "off" || durability == "hidden")
			continue;

		// Remaining durability, as a percentage or as durability points.
		// 65535 (no wear) to 0 (broken).
		const float fraction = 1.0f - (float)item.wear / 65535.0f;
		std::string text;
		if (durability == "points") {
			s32 max_points = 0;
			auto it = def.groups.find("mcl_armor_uses");
			if (it != def.groups.end())
				max_points = it->second;
			if (max_points <= 0)
				max_points = 65535; // No known maximum: use luanti wear points
			text = std::to_string(std::max(0, (s32)std::lround(fraction * max_points)));
		} else {
			text = std::to_string((s32)std::lround(fraction * 100.0f)) + "%";
		}

		video::SColor color;
		if (fraction > 0.66f)
			color = video::SColor(255, 90, 255, 90);
		else if (fraction > 0.33f)
			color = video::SColor(255, 255, 235, 80);
		else
			color = video::SColor(255, 255, 80, 80);

		std::wstring wtext = utf8_to_wide(text);
		core::dimension2d<u32> textsize = hud_font->getDimension(wtext.c_str());
		s32 text_w = (s32)textsize.Width;
		s32 text_h = (s32)textsize.Height;
		s32 tx = rect.UpperLeftCorner.X + (icon - text_w) / 2;
		s32 ty = rect.LowerRightCorner.Y - text_h - std::max<s32>(1, icon / 32);
		core::rect<s32> text_rect(tx, ty, tx + text_w, ty + text_h);
		// Simple shadow for readability on bright textures
		hud_font->draw(wtext.c_str(), text_rect + v2s32(1, 1),
				video::SColor(200, 0, 0, 0));
		hud_font->draw(wtext.c_str(), text_rect, color);
	}
}

static u32 countTotemsInInventory(Inventory *inventory)
{
	u32 count = 0;
	for (const char *listname : {"main", "offhand"}) {
		InventoryList *list = inventory->getList(listname);
		if (!list)
			continue;
		for (u32 i = 0; i < list->getSize(); i++) {
			const ItemStack &item = list->getItem(i);
			if (totem_counter::isTotemItem(item.name))
				count += item.count;
		}
	}
	return count;
}

void Hud::drawTotemCounter()
{
	if (!player || !inventory)
		return;
	if (!g_settings->getBool("totem_counter_enabled"))
		return;

	// Only draw the counter in games that actually have the totem of undying
	// (Mineclonia / MineClone2), so it doesn't show up as a missing texture
	// elsewhere.
	const IItemDefManager *idef = client->getItemDefManager();
	if (!idef->isKnown(totem_counter::ITEM_NAME))
		return;

	const u32 totems = countTotemsInInventory(inventory);
	const u32 pops = player->totem_pop_count;
	const std::string position = g_settings->get("totem_counter_position");

	const s32 icon = std::max<s32>(m_hotbar_imagesize, 8);
	const s32 gap = std::max<s32>(2, m_padding);
	const u32 font_size = std::max<u32>(9,
			(u32)std::round(g_fontengine->getDefaultFontSize() * m_hud_scaling * 0.85f));
	gui::IGUIFont *const hud_font = g_fontengine->getFont(font_size);

	const std::wstring count_text = utf8_to_wide("x" + std::to_string(totems));
	const std::wstring pops_text = utf8_to_wide(std::string("Pops: ") +
			std::to_string(pops));
	core::dimension2d<u32> count_size = hud_font->getDimension(count_text.c_str());
	core::dimension2d<u32> pops_size = hud_font->getDimension(pops_text.c_str());

	const s32 group_w = gap + icon + gap + (s32)pops_size.Width + gap;
	const s32 group_h = icon + gap * 2;
	const v2s32 origin = getHudGroupOrigin(position, m_screensize, player,
			icon, m_padding, m_scale_factor, group_w, group_h);

	driver->draw2DRectangle(video::SColor(110, 0, 0, 0),
			core::rect<s32>(origin, core::dimension2di(group_w, group_h)));

	const core::rect<s32> icon_rect(origin.X + gap, origin.Y + gap,
			origin.X + gap + icon, origin.Y + gap + icon);

	// Icon of the totem, using the item definition so texture packs apply.
	std::string texture = idef->get(totem_counter::ITEM_NAME).inventory_image.name;
	if (texture.empty())
		texture = "mcl_totems_totem.png";
	video::ITexture *tex = tsrc->getTexture(texture);
	if (tex) {
		const video::SColor white(255, 255, 255, 255);
		const video::SColor colors[] = {white, white, white, white};
		core::dimension2di imgsize(tex->getOriginalSize());
		draw2DImageFilterScaled(driver, tex, icon_rect,
				core::rect<s32>(core::position2d<s32>(0, 0), imgsize),
				nullptr, colors, true);
	}

	// Number of carried totems, drawn like an item stack count.
	const s32 count_x = icon_rect.LowerRightCorner.X - (s32)count_size.Width - 1;
	const s32 count_y = icon_rect.LowerRightCorner.Y - (s32)count_size.Height;
	const core::rect<s32> count_rect(count_x, count_y,
			count_x + (s32)count_size.Width, count_y + (s32)count_size.Height);
	hud_font->draw(count_text.c_str(), count_rect + v2s32(1, 1),
			video::SColor(200, 0, 0, 0));
	hud_font->draw(count_text.c_str(), count_rect,
			video::SColor(255, 255, 255, 255));

	// Number of totems used so far in this session.
	const s32 pops_x = icon_rect.LowerRightCorner.X + gap;
	const s32 pops_y = origin.Y + (group_h - (s32)pops_size.Height) / 2;
	const core::rect<s32> pops_rect(pops_x, pops_y,
			pops_x + (s32)pops_size.Width, pops_y + (s32)pops_size.Height);
	hud_font->draw(pops_text.c_str(), pops_rect + v2s32(1, 1),
			video::SColor(200, 0, 0, 0));
	hud_font->draw(pops_text.c_str(), pops_rect,
			video::SColor(255, 255, 215, 70));
}

// Closed captions: readable names for the sounds played by Mineclonia.
struct SoundCaptionRule
{
	const char *key;
	const char *text;
};

static const SoundCaptionRule SOUND_CAPTION_RULES[] = {
	{"totem", "Totem used"},
	{"level_up", "Level up"},
	{"orb", "Experience orb"},
	{"explosion", "Explosion"},
	{"firework", "Firework"},
	{"mob_hurt", "Mob hurts"},
	{"_hurt", "Hurt"},
	{"_die", "Mob dies"},
	{"death", "Death"},
	{"attack", "Attack"},
	{"punch", "Punch"},
	{"dig_", "Block broken"},
	{"dug_", "Block broken"},
	{"break", "Break"},
	{"_place", "Block placed"},
	{"place", "Block placed"},
	{"footstep", "Footsteps"},
	{"_step", "Footsteps"},
	{"glass", "Glass"},
	{"bow", "Arrow shot"},
	{"arrow", "Arrow shot"},
	{"eat", "Eating"},
	{"munch", "Eating"},
	{"drink", "Drinking"},
	{"gulp", "Drinking"},
	{"burp", "Burp"},
	{"click", "Click"},
	{"button", "Click"},
	{"door", "Door"},
	{"gate", "Door"},
	{"trapdoor", "Door"},
	{"chest", "Chest"},
	{"fuse", "Fuse"},
	{"fizz", "Fizz"},
	{"splash", "Splash"},
	{"swim", "Swim"},
	{"water", "Water"},
	{"lava", "Lava"},
	{"burn", "Burn"},
	{"fire", "Fire"},
	{"bell", "Bell"},
	{"anvil", "Anvil"},
	{"bottle", "Bottle"},
	{"potion", "Potion"},
	{"portal", "Portal"},
	{"teleport", "Teleport"},
	{"villager", "Villager"},
	{"creeper", "Creeper"},
	{"zombie", "Zombie"},
	{"skeleton", "Skeleton"},
	{"spider", "Spider"},
	{"enderman", "Enderman"},
	{"ghast", "Ghast"},
	{"blaze", "Blaze"},
	{"slime", "Slime"},
	{"witch", "Witch"},
	{"cow", "Cow"},
	{"pig", "Pig"},
	{"sheep", "Sheep"},
	{"chicken", "Chicken"},
	{"cat", "Cat"},
	{"wolf", "Wolf"},
	{"bat", "Bat"},
	{"squid", "Squid"},
	{"horse", "Horse"},
	{"rabbit", "Rabbit"},
	{"ambient", "Ambience"},
	{"cave", "Cave"},
	{"wind", "Wind"},
	{"mob", "Mob sounds"},
	{"say", "Mob sounds"},
};

static std::string soundCaptionText(const std::string &name)
{
	const std::string lower = lowercase(name);
	for (const auto &rule : SOUND_CAPTION_RULES) {
		if (lower.find(rule.key) != std::string::npos)
			return strgettext(rule.text);
	}

	// Fallback: make the raw sound name readable.
	std::string text = lower;
	static const char *const prefixes[] = {
		"mcl_mobs_", "mcl_sounds_", "mcl_player_", "mcl_totems_",
		"mcl_core_", "mcl_", "default_", "random_", "player_"
	};
	for (const char *prefix : prefixes) {
		const size_t len = strlen(prefix);
		if (text.compare(0, len, prefix) == 0) {
			text.erase(0, len);
			break;
		}
	}
	for (char &c : text) {
		if (c == '_' || c == '-')
			c = ' ';
	}
	if (!text.empty())
		text[0] = (char)std::toupper((unsigned char)text[0]);
	return text;
}

static void drawCaptionArrow(video::IVideoDriver *driver, const v2f &center,
		const v2f &dir, f32 size, const video::SColor &color)
{
	auto to_s32 = [] (const v2f &v) {
		return v2s32(core::round32(v.X), core::round32(v.Y));
	};
	const f32 half = size * 0.5f;
	const v2f perp(-dir.Y, dir.X);
	const v2f head = center + dir * half;
	const v2f tail = center - dir * half;
	const v2f wing1 = head - dir * (size * 0.55f) + perp * (size * 0.45f);
	const v2f wing2 = head - dir * (size * 0.55f) - perp * (size * 0.45f);
	driver->draw2DLine(to_s32(tail), to_s32(head), color);
	driver->draw2DLine(to_s32(head), to_s32(wing1), color);
	driver->draw2DLine(to_s32(head), to_s32(wing2), color);
}

void Hud::drawSoundCaptions()
{
	if (!client || !player || !driver)
		return;
	if (!g_settings->getBool("closed_captions"))
		return;

	const u64 now = porting::getTimeMs();
	const u64 lifetime = 3000;
	const u64 fade_time = 500;

	// Merge captions with the same text, keeping the newest one.
	struct Entry
	{
		std::string text;
		v3f pos;
		bool positional;
		u64 time_ms;
	};
	std::vector<Entry> entries;
	for (const auto &c : client->getSoundCaptions()) {
		if (now > c.time_ms + lifetime)
			continue;
		const std::string text = soundCaptionText(c.name);
		if (text.empty())
			continue;
		bool merged = false;
		for (auto &e : entries) {
			if (e.text == text) {
				if (c.time_ms >= e.time_ms) {
					e.pos = c.pos;
					e.positional = c.positional;
					e.time_ms = c.time_ms;
				}
				merged = true;
				break;
			}
		}
		if (!merged)
			entries.push_back({text, c.pos, c.positional, c.time_ms});
	}
	if (entries.empty())
		return;

	std::sort(entries.begin(), entries.end(),
			[] (const Entry &a, const Entry &b) {
				return a.time_ms < b.time_ms;
			});
	const size_t max_lines = 6;
	if (entries.size() > max_lines)
		entries.erase(entries.begin(), entries.end() - max_lines);

	const Camera *camera = client->getCamera();
	v3f forward = camera ? camera->getDirection() : v3f(0, 0, 1);
	forward.Y = 0.0f;
	if (forward.getLength() < 0.001f)
		forward = v3f(0, 0, 1);
	forward.normalize();
	// Screen right for the current view.
	const v3f right = v3f(0, 1, 0).crossProduct(forward);
	const v3f cam_pos = camera ? camera->getPosition() / BS
			: player->getPosition() / BS;
	constexpr f32 max_distance = 16.0f;

	const u32 font_size = std::max<u32>(12,
			(u32)std::round(g_fontengine->getDefaultFontSize() * m_hud_scaling));
	gui::IGUIFont *font = g_fontengine->getFont(font_size);
	if (!font)
		return;

	const f32 scale = std::max<f32>(1.0f, m_scale_factor);
	const s32 arrow_size = core::round32(9.0f * scale);
	const s32 pad_x = core::round32(5.0f * scale);
	const s32 pad_y = core::round32(2.0f * scale);
	const s32 arrow_gap = core::round32(4.0f * scale);
	const s32 line_gap = core::round32(2.0f * scale);
	const s32 text_h = font->getDimension(L"A").Height;
	const s32 line_h = text_h + pad_y * 2;
	// Anchor the captions at the bottom right corner of the screen.
	const s32 margin = std::max<s32>(4, core::round32(8.0f * scale));
	const s32 bottom = (s32)m_screensize.Y - margin;
	const s32 right_edge = (s32)m_screensize.X - margin;

	s32 row = 0;
	for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
		const Entry &e = *it;
		const u64 age = now > e.time_ms ? now - e.time_ms : 0;
		if (age >= lifetime)
			continue;
		f32 fade = 1.0f;
		if (age + fade_time > lifetime)
			fade = (f32)(lifetime - age) / (f32)fade_time;
		const u8 alpha = (u8)std::max(0, std::min(255, (s32)std::round(fade * 255.0f)));
		if (alpha == 0)
			continue;

		const std::wstring wtext = utf8_to_wide(e.text);
		const core::dimension2d<u32> text_size = font->getDimension(wtext.c_str());

		// Direction of the sound relative to the view: only left or right.
		bool has_arrow = false;
		bool arrow_left = false;
		if (e.positional && camera) {
			const v3f d = e.pos - cam_pos;
			const f32 distance = d.getLength();
			if (distance > max_distance)
				continue;
			const v3f flat(d.X, 0.0f, d.Z);
			const f32 flat_len = flat.getLength();
			if (flat_len > 0.05f) {
				const f32 side = flat.dotProduct(right);
				// No arrow for sounds straight ahead or behind.
				if (std::fabs(side) > flat_len * 0.05f) {
					has_arrow = true;
					arrow_left = side < 0.0f;
				}
			}
		}
		const s32 content_w = (s32)text_size.Width + pad_x * 2
				+ (has_arrow ? arrow_size + arrow_gap : 0);
		const s32 x1 = right_edge;
		const s32 x0 = x1 - content_w;
		const s32 y0 = bottom - (row + 1) * line_h - row * line_gap;
		const s32 y1 = y0 + line_h;
		row++;

		driver->draw2DRectangle(video::SColor((u8)(alpha * 150 / 255), 0, 0, 0),
				core::rect<s32>(x0, y0, x1, y1));

		s32 text_x = x0 + pad_x;
		if (arrow_left)
			text_x += arrow_size + arrow_gap;
		const s32 text_y = y0 + pad_y;

		font->draw(wtext.c_str(), core::rect<s32>(text_x + 1, text_y + 1,
				text_x + 1 + (s32)text_size.Width,
				text_y + 1 + (s32)text_size.Height),
				video::SColor((u8)(alpha * 2 / 3), 0, 0, 0));
		font->draw(wtext.c_str(), core::rect<s32>(text_x, text_y,
				text_x + (s32)text_size.Width,
				text_y + (s32)text_size.Height),
				video::SColor(alpha, 255, 255, 255));

		if (has_arrow) {
			const s32 ax = arrow_left ? x0 + pad_x + arrow_size / 2
					: x1 - pad_x - arrow_size / 2;
			const s32 ay = y0 + line_h / 2;
			drawCaptionArrow(driver, v2f((f32)ax, (f32)ay),
					v2f(arrow_left ? -1.0f : 1.0f, 0.0f),
					(f32)arrow_size, video::SColor(alpha, 255, 255, 255));
		}
	}
}

void Hud::drawHotbar(const v2s32 &pos, const v2f &offset, u16 dir, const v2f &align)
{
	if (g_touchcontrols)
		g_touchcontrols->resetHotbarRects();

	InventoryList *mainlist = inventory->getList("main");
	if (mainlist == NULL) {
		// Silently ignore this. We may not be initialized completely.
		return;
	}

	u16 playeritem = player->getWieldIndex();
	v2s32 screen_offset(offset.X, offset.Y);

	s32 hotbar_itemcount = player->getMaxHotbarItemcount();
	s32 width = hotbar_itemcount * (m_hotbar_imagesize + m_padding * 2);

	const v2u32 &window_size = RenderingEngine::getWindowSize();
	if ((float) width / (float) window_size.X <=
			g_settings->getFloat("hud_hotbar_max_width")) {
		drawItems(pos, screen_offset, hotbar_itemcount, align, 0,
			mainlist, playeritem + 1, dir, true);
	} else {
		v2s32 upper_pos = pos - v2s32(0, m_hotbar_imagesize + m_padding);

		drawItems(upper_pos, screen_offset, hotbar_itemcount / 2, align, 0,
			mainlist, playeritem + 1, dir, true);
		drawItems(pos, screen_offset, hotbar_itemcount, align,
			hotbar_itemcount / 2, mainlist, playeritem + 1, dir, true);
	}
}


void Hud::drawCrosshair()
{
	auto draw_image_crosshair = [this] (video::ITexture *tex) {
		core::dimension2di orig_size(tex->getOriginalSize());
		// Integer scaling to avoid artifacts, floor instead of round since too
		// small looks better than too large in this case.
		core::dimension2di scaled_size = orig_size * std::max(std::floor(m_scale_factor), 1.0f);

		core::rect<s32> src_rect(orig_size);
		core::position2d pos(m_displaycenter.X - scaled_size.Width / 2,
				m_displaycenter.Y - scaled_size.Height / 2);
		core::rect<s32> dest_rect(pos, scaled_size);

		video::SColor colors[] = { crosshair_argb, crosshair_argb,
				crosshair_argb, crosshair_argb };

		draw2DImageFilterScaled(driver, tex, dest_rect, src_rect,
				nullptr, colors, true);
	};

	if (pointing_at_object) {
		if (use_object_crosshair_image) {
			draw_image_crosshair(tsrc->getTexture("object_crosshair.png"));
		} else {
			s32 line_size = core::round32(OBJECT_CROSSHAIR_LINE_SIZE * m_scale_factor);

			driver->draw2DLine(
					m_displaycenter - v2s32(line_size, line_size),
					m_displaycenter + v2s32(line_size, line_size),
					crosshair_argb);
			driver->draw2DLine(
					m_displaycenter + v2s32(line_size, -line_size),
					m_displaycenter + v2s32(-line_size, line_size),
					crosshair_argb);
		}

		return;
	}

	if (use_crosshair_image) {
		draw_image_crosshair(tsrc->getTexture("crosshair.png"));
	} else {
		s32 line_size = core::round32(CROSSHAIR_LINE_SIZE * m_scale_factor);

		driver->draw2DLine(m_displaycenter - v2s32(line_size, 0),
				m_displaycenter + v2s32(line_size, 0), crosshair_argb);
		driver->draw2DLine(m_displaycenter - v2s32(0, line_size),
				m_displaycenter + v2s32(0, line_size), crosshair_argb);
	}
}

void Hud::drawAttackCooldownBar()
{
	if (!g_settings->getBool("attack_cooldown_bar_enabled"))
		return;

	const f32 ratio = core::clamp(m_attack_cooldown_ratio, 0.0f, 1.0f);
	// Hide the bar when the next hit already has maximum power.
	if (ratio >= 1.0f)
		return;

	const s32 bar_w = core::round32(48.0f * m_scale_factor);
	const s32 bar_h = core::round32(5.0f * m_scale_factor);
	if (bar_w < 8 || bar_h < 2)
		return;

	const s32 border = std::max(1, core::round32(1.0f * m_scale_factor));
	const s32 gap = core::round32(14.0f * m_scale_factor);
	const s32 x1 = m_displaycenter.X - bar_w / 2;
	const s32 y1 = m_displaycenter.Y + gap;
	const s32 x2 = x1 + bar_w;
	const s32 y2 = y1 + bar_h;

	// Border and dark background.
	driver->draw2DRectangle(video::SColor(190, 0, 0, 0),
			core::rect<s32>(x1 - border, y1 - border, x2 + border, y2 + border));
	driver->draw2DRectangle(video::SColor(120, 30, 30, 30),
			core::rect<s32>(x1, y1, x2, y2));

	// Fill: goes from red (just hit) to yellow/white (full power ready).
	const s32 fill_w = core::round32(bar_w * ratio);
	if (fill_w > 0) {
		const u32 r = (u32)std::lround(220.0f + 35.0f * ratio);
		const u32 g = (u32)std::lround(60.0f + 195.0f * ratio);
		const u32 b = (u32)std::lround(40.0f + 40.0f * ratio);
		driver->draw2DRectangle(video::SColor(235, r, g, b),
				core::rect<s32>(x1, y1, x1 + fill_w, y2));
	}
}

void Hud::setSelectionPos(const v3f &pos, const v3s16 &camera_offset)
{
	m_camera_offset = camera_offset;
	m_selection_pos = pos;
	m_selection_pos_with_offset = pos - intToFloat(camera_offset, BS);
}

void Hud::drawEntityHitboxes()
{
	if (m_entity_hitboxes.empty())
		return;

	driver->setMaterial(m_entity_hitbox_material);
	const core::matrix4 oldtransform = driver->getTransform(video::ETS_WORLD);

	core::matrix4 translate;
	translate.setTranslation(-intToFloat(m_camera_offset, BS));
	driver->setTransform(video::ETS_WORLD, translate);

	// Hitboxes of entities in reach are red, the others are white.
	static const video::SColor color_in_reach(255, 255, 40, 40);
	static const video::SColor color_out_of_reach(255, 220, 220, 220);

	for (const auto &hitbox : m_entity_hitboxes) {
		driver->draw3DBox(hitbox.box,
				hitbox.in_reach ? color_in_reach : color_out_of_reach);
	}

	driver->setTransform(video::ETS_WORLD, oldtransform);
}

void Hud::drawCobwebBorders()
{
	if (m_cobweb_borders.empty())
		return;

	driver->setMaterial(m_cobweb_border_material);
	const core::matrix4 oldtransform = driver->getTransform(video::ETS_WORLD);

	core::matrix4 translate;
	translate.setTranslation(-intToFloat(m_camera_offset, BS));
	driver->setTransform(video::ETS_WORLD, translate);

	for (const auto &box : m_cobweb_borders) {
		driver->draw3DBox(box, video::SColor(255, 255, 255, 255));
	}

	driver->setTransform(video::ETS_WORLD, oldtransform);
}

void Hud::drawSelectionMesh()
{
	if (m_mode == HIGHLIGHT_NONE || (m_mode == HIGHLIGHT_HALO && !m_selection_mesh))
		return;
	driver->setMaterial(m_selection_material);
	const core::matrix4 oldtransform = driver->getTransform(video::ETS_WORLD);

	core::matrix4 translate;
	translate.setTranslation(m_selection_pos_with_offset);
	core::matrix4 rotation;
	rotation.setRotationRadians(m_selection_rotation_radians);
	driver->setTransform(video::ETS_WORLD, translate * rotation);

	if (m_mode == HIGHLIGHT_BOX) {
		// Draw 3D selection boxes
		for (auto & selection_box : m_selection_boxes) {
			u32 r = (selectionbox_argb.getRed() *
					m_selection_mesh_color.getRed() / 255);
			u32 g = (selectionbox_argb.getGreen() *
					m_selection_mesh_color.getGreen() / 255);
			u32 b = (selectionbox_argb.getBlue() *
					m_selection_mesh_color.getBlue() / 255);
			driver->draw3DBox(selection_box, video::SColor(255, r, g, b));
		}
	} else if (m_mode == HIGHLIGHT_HALO && m_selection_mesh) {
		// Draw selection mesh
		setMeshColor(m_selection_mesh, m_selection_mesh_color);
		video::SColor face_color(0,
			MYMIN(255, m_selection_mesh_color.getRed() * 1.5),
			MYMIN(255, m_selection_mesh_color.getGreen() * 1.5),
			MYMIN(255, m_selection_mesh_color.getBlue() * 1.5));
		setMeshColorByNormal(m_selection_mesh, m_selected_face_normal,
			face_color);
		u32 mc = m_selection_mesh->getMeshBufferCount();
		for (u32 i = 0; i < mc; i++) {
			scene::IMeshBuffer *buf = m_selection_mesh->getMeshBuffer(i);
			driver->drawMeshBuffer(buf);
		}
	}
	driver->setTransform(video::ETS_WORLD, oldtransform);
}

enum Hud::BlockBoundsMode Hud::toggleBlockBounds()
{
	m_block_bounds_mode = static_cast<BlockBoundsMode>(m_block_bounds_mode + 1);

	if (m_block_bounds_mode > BLOCK_BOUNDS_NEAR) {
		m_block_bounds_mode = BLOCK_BOUNDS_OFF;
	}
	return m_block_bounds_mode;
}

void Hud::disableBlockBounds()
{
	m_block_bounds_mode = BLOCK_BOUNDS_OFF;
}

void Hud::drawBlockBounds()
{
	if (m_block_bounds_mode == BLOCK_BOUNDS_OFF) {
		return;
	}

	driver->setMaterial(m_block_bounds_material);

	u16 mesh_chunk_size = std::max<u16>(1, g_settings->getU16("client_mesh_chunk"));

	v3s16 block_pos = getContainerPos(player->getStandingNodePos(), MAP_BLOCKSIZE);

	v3f cam_offset = intToFloat(client->getCamera()->getOffset(), BS);

	v3f half_node = v3f(BS, BS, BS) / 2.0f;
	v3f base_corner = intToFloat(block_pos * MAP_BLOCKSIZE, BS) - cam_offset - half_node;

	s16 radius = m_block_bounds_mode == BLOCK_BOUNDS_NEAR ?
			rangelim(g_settings->getU16("show_block_bounds_radius_near"), 0, 1000) : 0;

	for (s16 x = -radius; x <= radius + 1; x++)
	for (s16 y = -radius; y <= radius + 1; y++) {
		// Red for mesh chunk edges, yellow for other block edges.
		auto choose_color = [&](s16 x_base, s16 y_base) {
			// See also MeshGrid::isMeshPos().
			// If the block is mesh pos, it means it's at the (-,-,-) corner of
			// the mesh. And we're drawing a (-,-) edge of this block. Hence,
			// it is an edge of the mesh grid.
			return (x + x_base) % mesh_chunk_size == 0
					&& (y + y_base) % mesh_chunk_size == 0 ?
				video::SColor(255, 255, 0, 0) :
				video::SColor(255, 255, 255, 0);
		};

		v3f pmin = v3f(x, y,    -radius) * MAP_BLOCKSIZE * BS;
		v3f pmax = v3f(x, y, 1 + radius) * MAP_BLOCKSIZE * BS;

		driver->draw3DLine(
			base_corner + pmin,
			base_corner + pmax,
			choose_color(block_pos.X, block_pos.Y)
		);
		driver->draw3DLine(
			base_corner + v3f(pmin.X, pmin.Z, pmin.Y),
			base_corner + v3f(pmax.X, pmax.Z, pmax.Y),
			choose_color(block_pos.X, block_pos.Z)
		);
		driver->draw3DLine(
			base_corner + v3f(pmin.Z, pmin.X, pmin.Y),
			base_corner + v3f(pmax.Z, pmax.X, pmax.Y),
			choose_color(block_pos.Y, block_pos.Z)
		);
	}
}

void Hud::updateSelectionMesh(const v3s16 &camera_offset)
{
	m_camera_offset = camera_offset;
	if (m_mode != HIGHLIGHT_HALO)
		return;

	if (m_selection_mesh) {
		m_selection_mesh->drop();
		m_selection_mesh = NULL;
	}

	if (m_selection_boxes.empty()) {
		// No pointed object
		return;
	}

	// New pointed object, create new mesh.

	// Texture UV coordinates for selection boxes
	static f32 texture_uv[24] = {
		0,0,1,1,
		0,0,1,1,
		0,0,1,1,
		0,0,1,1,
		0,0,1,1,
		0,0,1,1
	};

	// Use single halo box instead of multiple overlapping boxes.
	// Temporary solution - problem can be solved with multiple
	// rendering targets, or some method to remove inner surfaces.
	// Thats because of halo transparency.

	aabb3f halo_box(100.0, 100.0, 100.0, -100.0, -100.0, -100.0);
	m_halo_boxes.clear();

	for (const auto &selection_box : m_selection_boxes) {
		halo_box.addInternalBox(selection_box);
	}

	m_halo_boxes.push_back(halo_box);
	m_selection_mesh = convertNodeboxesToMesh(
		m_halo_boxes, texture_uv, 0.5);
}

void Hud::resizeHotbar() {
	const v2u32 &window_size = RenderingEngine::getWindowSize();

	if (m_screensize != window_size) {
		m_hotbar_imagesize = floor(HOTBAR_IMAGE_SIZE *
			RenderingEngine::getDisplayDensity() + 0.5);
		m_hotbar_imagesize *= m_hud_scaling;
		m_padding = m_hotbar_imagesize / 12;
		m_screensize = window_size;
		m_displaycenter = v2s32(m_screensize.X/2,m_screensize.Y/2);
	}
}
