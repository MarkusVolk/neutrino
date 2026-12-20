/*
	The bar of the player: title, position and buttons over a recording

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public License as published
	by the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <config.h>

#include "playerbar.h"

#include <global.h>
#include <neutrino.h>
#include <driver/abstime.h>
#include <driver/fontrenderer.h>
#include <gui/color.h>
#include <system/settings.h>

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>

/* after the last press of left or right */
static const int SEEK_DELAY = 750;

static Font *titleFont() { return g_Font[SNeutrinoSettings::FONT_TYPE_MENU_TITLE]; }
static Font *textFont() { return g_Font[SNeutrinoSettings::FONT_TYPE_MENU]; }
static int titleHeight() { return titleFont()->getHeight() + 2 * OFFSET_INNER_MID; }
static int timeHeight() { return textFont()->getHeight() + OFFSET_INNER_MID; }
static int buttonHeight() { return textFont()->getHeight() + 2 * OFFSET_INNER_SMALL; }

static std::string timeText(int ms)
{
	int s = std::max(ms, 0) / 1000;
	char text[32];
	snprintf(text, sizeof(text), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	return text;
}

CPlayerBar::CPlayerBar()
	: painted(false), until(0), x(0), y(0), w(0), h(0), focus(-1), steps(0), from(0), target(0), seek_at(0)
{
	scale.setType(CProgressBar::PB_TIMESCALE);
}

int CPlayerBar::top()
{
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	return fb->getScreenY() + fb->getScreenHeight() - titleHeight() - timeHeight() - buttonHeight()
		- OFFSET_INNER_MID - 2 * OFFSET_INNER_LARGE;
}

void CPlayerBar::show(bool stay)
{
	int seconds = g_settings.handling_infobar[SNeutrinoSettings::HANDLING_INFOBAR_MEDIA_VIDEO];
	until = stay || seconds <= 0 ? INT64_MAX : time_monotonic_ms() + seconds * 1000;
}

void CPlayerBar::hide(bool keep)
{
	if (painted)
		CFrameBuffer::getInstance()->paintBackgroundBoxRel(x, y, w, h);
	painted = false;
	focus = -1;
	steps = 0;
	if (!keep || !stays())
		until = 0;
}

bool CPlayerBar::wanted() const
{
	return steps || time_monotonic_ms() < until;
}

int CPlayerBar::wait(int ms) const
{
	int64_t now = time_monotonic_ms();
	int64_t left = ms;
	if (steps)
		left = std::min(left, seek_at - now);
	if (painted)
		left = std::min(left, until - now);
	return std::max<int64_t>(left, 1);
}

void CPlayerBar::moveButton(bool right)
{
	int n = buttons.size();
	focus = (focus + (right ? 1 : n - 1)) % n;
}

void CPlayerBar::seek(bool forward, int position, int end)
{
	static const int seconds[] = { 10, 30, 60, 180, 300, 600 };
	static const int count = sizeof(seconds) / sizeof(seconds[0]);

	seek_at = time_monotonic_ms() + SEEK_DELAY;
	if (!steps)
		from = position;
	end = std::max(end, from);
	/* at either end further presses lead nowhere */
	if (steps && (forward ? target >= end : target <= 0))
		return;
	steps += forward ? 1 : -1;

	int n = std::abs(steps);
	int jump = n == 0 ? 0 : seconds[std::min(n, count) - 1];
	/* past the last step as far again with each press */
	jump += std::max(n - count, 0) * seconds[count - 1];
	target = std::max(std::min(from + (steps < 0 ? -jump : jump) * 1000, end), 0);
}

bool CPlayerBar::seekDue() const
{
	return steps && time_monotonic_ms() >= seek_at;
}

int CPlayerBar::takeSeek()
{
	steps = 0;
	return target;
}

std::string CPlayerBar::seekText() const
{
	int s = std::abs(target - from) / 1000;
	char text[32];
	if (s < 3600)
		snprintf(text, sizeof(text), "%d:%02d", s / 60, s % 60);
	else
		snprintf(text, sizeof(text), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	return (target < from ? "-" : "+") + std::string(text);
}

bool CPlayerBar::changed(size_t row, const std::string &now)
{
	if (last[row] == now)
		return false;
	last[row] = now;
	return true;
}

void CPlayerBar::paint(const State &s)
{
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	const int pad = OFFSET_INNER_LARGE;
	const fb_pixel_t body = COL_MENUCONTENT_PLUS_0;

	if (!painted || last.empty()) {
		x = fb->getScreenX() + pad;
		w = fb->getScreenWidth() - 2 * pad;
		y = top();
		h = fb->getScreenY() + fb->getScreenHeight() - pad - y;
		last.assign(3, "\n");
		fb->paintBoxRel(x, y, w, h, body, RADIUS_LARGE);
		scale.reset();
		painted = true;
	}

	const int left = x + pad, inner = w - 2 * pad;
	int row = y + OFFSET_INNER_MID / 2;

	std::string right = seeking() ? seekText() : s.speed;
	if (changed(0, s.icon + "\n" + s.title + "\n" + right)) {
		int th = titleHeight() - OFFSET_INNER_MID, iw = 0, ih = 0;
		fb->paintBoxRel(left, row, inner, th, body);
		fb->getIconSize(s.icon.c_str(), &iw, &ih);
		fb->paintIcon(s.icon, left, row, th);
		int rw = right.empty() ? 0 : titleFont()->getRenderWidth(right) + pad;
		int tx = left + iw + OFFSET_INNER_MID;
		int base = row + (th + titleFont()->getHeight()) / 2;
		titleFont()->RenderString(tx, base, left + inner - tx - rw, s.title, COL_MENUCONTENT_TEXT);
		if (rw)
			titleFont()->RenderString(left + inner - rw + pad, base, rw, right, COL_MENUCONTENT_TEXT);
	}
	row += titleHeight() - OFFSET_INNER_MID / 2;

	int position = seeking() ? target : s.position;
	std::string now = timeText(position), all = timeText(s.duration);
	if (changed(1, now + all)) {
		int th = textFont()->getHeight();
		int tw = textFont()->getRenderWidth("00:00:00") + pad;
		fb->paintBoxRel(left, row, tw, th, body);
		fb->paintBoxRel(left + inner - tw, row, tw, th, body);
		textFont()->RenderString(left, row + th, tw, now, COL_MENUCONTENT_TEXT);
		textFont()->RenderString(left + inner - textFont()->getRenderWidth(all), row + th, tw, all, COL_MENUCONTENT_TEXT);
		int seconds = std::max(s.duration / 1000, 1);
		scale.setProgress(left + tw, row + th / 4, inner - 2 * tw, th / 2, std::min(std::max(position / 1000, 0), seconds), seconds);
		scale.paint();
	}
	row += timeHeight();

	if (changed(2, std::to_string(focus))) {
		int bx = left;
		for (size_t i = 0; i < buttons.size(); i++) {
			bool on = (int)i == focus;
			int bw = textFont()->getRenderWidth(buttons[i].text) + 2 * pad;
			fb->paintBoxRel(bx, row, bw, buttonHeight(), on ? COL_MENUCONTENTSELECTED_PLUS_0 : body, RADIUS_MID);
			textFont()->RenderString(bx + pad, row + (buttonHeight() + textFont()->getHeight()) / 2, bw, buttons[i].text,
				on ? COL_MENUCONTENTSELECTED_TEXT : COL_MENUCONTENT_TEXT);
			bx += bw + OFFSET_INNER_MID;
		}
	}
}

std::string CPlayerBar::describe(const State &s) const
{
	std::string text = s.title + ", " + timeText(s.position) + " of " + timeText(s.duration) + "\n";
	if (seeking())
		text += "Jumps to " + timeText(target) + " (" + seekText() + ")\n";
	if (painted) {
		text += "Buttons:";
		for (size_t i = 0; i < buttons.size(); i++)
			text += (i ? ", " : " ") + buttons[i].text + ((int)i == focus ? " (selected)" : "");
		text += "\n";
	}
	return text;
}
