// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <IGUIElement.h>
#include <SColor.h>

/*
 * Three RGB bars that can be dragged with the mouse, plus a live preview.
 */
class GUIColorPicker final : public gui::IGUIElement
{
public:
	GUIColorPicker(gui::IGUIEnvironment *environment, gui::IGUIElement *parent,
			s32 id, const core::rect<s32> &rectangle, video::SColor color);

	void draw() override;
	bool OnEvent(const SEvent &event) override;

	video::SColor getColor() const { return m_color; }

private:
	core::rect<s32> getBarRect(int channel) const;
	core::rect<s32> getPreviewRect() const;
	void updateFromMouse(s32 x);
	void setChannel(int channel, s32 value);
	s32 getChannel(int channel) const;

	video::SColor m_color;
	int m_drag_channel = -1;
};
