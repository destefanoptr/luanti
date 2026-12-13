// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "guiColorPicker.h"
#include <IGUIEnvironment.h>
#include <IGUIFont.h>
#include <IVideoDriver.h>
#include <algorithm>

static void draw_outline(video::IVideoDriver *driver,
		const core::rect<s32> &r, const video::SColor &color)
{
	driver->draw2DRectangle(color, core::rect<s32>(r.UpperLeftCorner.X,
			r.UpperLeftCorner.Y, r.LowerRightCorner.X,
			r.UpperLeftCorner.Y + 1));
	driver->draw2DRectangle(color, core::rect<s32>(r.UpperLeftCorner.X,
			r.LowerRightCorner.Y - 1, r.LowerRightCorner.X,
			r.LowerRightCorner.Y));
	driver->draw2DRectangle(color, core::rect<s32>(r.UpperLeftCorner.X,
			r.UpperLeftCorner.Y, r.UpperLeftCorner.X + 1,
			r.LowerRightCorner.Y));
	driver->draw2DRectangle(color, core::rect<s32>(r.LowerRightCorner.X - 1,
			r.UpperLeftCorner.Y, r.LowerRightCorner.X,
			r.LowerRightCorner.Y));
}

GUIColorPicker::GUIColorPicker(gui::IGUIEnvironment *environment,
		gui::IGUIElement *parent, s32 id, const core::rect<s32> &rectangle,
		video::SColor color) :
	gui::IGUIElement(gui::EGUIET_ELEMENT, environment, parent, id, rectangle),
	m_color(color)
{
	m_color.setAlpha(255);
}

core::rect<s32> GUIColorPicker::getPreviewRect() const
{
	const core::rect<s32> &r = AbsoluteRect;
	s32 width = std::max(1, r.getWidth());
	s32 height = std::max(1, r.getHeight());
	s32 preview_w = std::min(height, std::max(1, width / 4));
	return core::rect<s32>(r.LowerRightCorner.X - preview_w,
			r.UpperLeftCorner.Y, r.LowerRightCorner.X, r.LowerRightCorner.Y);
}

core::rect<s32> GUIColorPicker::getBarRect(int channel) const
{
	channel = std::max(0, std::min(2, channel));
	const core::rect<s32> &r = AbsoluteRect;
	core::rect<s32> preview = getPreviewRect();
	s32 gap = std::max(2, r.getHeight() / 24);
	s32 bar_h = std::max(1, (r.getHeight() - 2 * gap) / 3);
	s32 x1 = r.UpperLeftCorner.X;
	s32 x2 = std::max(x1 + 1, preview.UpperLeftCorner.X - gap);
	s32 y1 = r.UpperLeftCorner.Y + channel * (bar_h + gap);
	return core::rect<s32>(x1, y1, x2, y1 + bar_h);
}

void GUIColorPicker::draw()
{
	if (!isVisible())
		return;

	video::IVideoDriver *driver = Environment->getVideoDriver();
	if (!driver)
		return;

	const video::SColor border(255, 30, 30, 30);
	const video::SColor handle(255, 255, 255, 255);

	for (int ch = 0; ch < 3; ch++) {
		core::rect<s32> bar = getBarRect(ch);
		if (bar.getWidth() <= 0 || bar.getHeight() <= 0)
			continue;

		// Gradient from black to the channel color.
		const int steps = 64;
		for (int i = 0; i < steps; i++) {
			s32 x1 = bar.UpperLeftCorner.X + bar.getWidth() * i / steps;
			s32 x2 = bar.UpperLeftCorner.X + bar.getWidth() * (i + 1) / steps;
			if (x2 <= x1)
				continue;
			u32 v = 255 * i / (steps - 1);
			video::SColor c(255, ch == 0 ? v : 0, ch == 1 ? v : 0,
					ch == 2 ? v : 0);
			driver->draw2DRectangle(c, core::rect<s32>(x1,
					bar.UpperLeftCorner.Y, x2, bar.LowerRightCorner.Y));
		}

		draw_outline(driver, bar, border);

		// Channel letter, readable on the dark left side of the bar.
		gui::IGUIFont *font = Environment->getBuiltInFont();
		if (font) {
			static const wchar_t *labels[] = {L"R", L"G", L"B"};
			core::dimension2d<u32> dim = font->getDimension(labels[ch]);
			s32 tx = bar.UpperLeftCorner.X + 3;
			s32 ty = bar.UpperLeftCorner.Y +
					(bar.getHeight() - (s32)dim.Height) / 2;
			font->draw(labels[ch], core::rect<s32>(tx + 1, ty + 1,
					tx + 1 + dim.Width, ty + 1 + dim.Height),
					video::SColor(200, 0, 0, 0));
			font->draw(labels[ch], core::rect<s32>(tx, ty,
					tx + dim.Width, ty + dim.Height),
					video::SColor(255, 255, 255, 255));
		}

		// Handle at the current value.
		s32 value = getChannel(ch);
		s32 hx = bar.UpperLeftCorner.X + (bar.getWidth() - 1) * value / 255;
		core::rect<s32> h(hx - 2, bar.UpperLeftCorner.Y - 1, hx + 3,
				bar.LowerRightCorner.Y + 1);
		driver->draw2DRectangle(handle, h);
		draw_outline(driver, h, border);
	}

	core::rect<s32> preview = getPreviewRect();
	driver->draw2DRectangle(m_color, preview);
	draw_outline(driver, preview, border);
}

bool GUIColorPicker::OnEvent(const SEvent &event)
{
	if (event.EventType == EET_MOUSE_INPUT_EVENT && isVisible()) {
		const auto &mouse = event.MouseInput;
		switch (mouse.Event) {
		case EMIE_LMOUSE_PRESSED_DOWN: {
			core::position2di pos(mouse.X, mouse.Y);
			if (!AbsoluteRect.isPointInside(pos))
				return gui::IGUIElement::OnEvent(event);

			for (int ch = 0; ch < 3; ch++) {
				if (getBarRect(ch).isPointInside(pos)) {
					m_drag_channel = ch;
					updateFromMouse(mouse.X);
					Environment->setFocus(this);
					return true;
				}
			}
			return true;
		}
		case EMIE_MOUSE_MOVED:
			if (m_drag_channel >= 0) {
				updateFromMouse(mouse.X);
				return true;
			}
			break;
		case EMIE_LMOUSE_LEFT_UP:
			if (m_drag_channel >= 0) {
				m_drag_channel = -1;
				return true;
			}
			break;
		default:
			break;
		}
	}

	return gui::IGUIElement::OnEvent(event);
}

void GUIColorPicker::updateFromMouse(s32 x)
{
	if (m_drag_channel < 0)
		return;

	core::rect<s32> bar = getBarRect(m_drag_channel);
	s32 width = std::max(1, bar.getWidth());
	s32 rel = std::max(0, std::min(width - 1, x - bar.UpperLeftCorner.X));
	s32 value = width <= 1 ? 0 : (rel * 255 + (width - 1) / 2) / (width - 1);
	setChannel(m_drag_channel, value);
}

void GUIColorPicker::setChannel(int channel, s32 value)
{
	value = std::max(0, std::min(255, value));
	switch (channel) {
	case 0:
		m_color.setRed(value);
		break;
	case 1:
		m_color.setGreen(value);
		break;
	case 2:
		m_color.setBlue(value);
		break;
	default:
		return;
	}
	m_color.setAlpha(255);
}

s32 GUIColorPicker::getChannel(int channel) const
{
	switch (channel) {
	case 0:
		return m_color.getRed();
	case 1:
		return m_color.getGreen();
	case 2:
		return m_color.getBlue();
	default:
		return 0;
	}
}
