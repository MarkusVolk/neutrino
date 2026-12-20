/*
	A wall of covers on shelves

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

#include "coverwall.h"

#include <global.h>
#include <neutrino.h>
#include <cs_api.h>
#include <driver/fontrenderer.h>
#include <driver/pictureviewer/pictureviewer.h>
#include <gui/color.h>
#include <system/helpers.h>
#include <system/settings.h>

#include <algorithm>
#include <sys/stat.h>

extern CPictureViewer *g_PicViewer;

/* covers kept decoded at tile size; a screen shows about fourteen */
static const size_t COVER_CACHE = 48;

static Font *titleFont() { return g_Font[SNeutrinoSettings::FONT_TYPE_MENU]; }
static Font *captionFont() { return g_Font[SNeutrinoSettings::FONT_TYPE_MOVIEBROWSER_LIST]; }
static Font *lineFont() { return g_Font[SNeutrinoSettings::FONT_TYPE_MOVIEBROWSER_INFO]; }

void CCoverWall::addShelf(std::vector<Shelf> &shelves, const std::string &title, std::vector<Tile> tiles)
{
	if (!tiles.empty())
		shelves.push_back({ title, std::move(tiles), 0, 0 });
}

void CCoverWall::setArea(int ax, int ay, int aw, int ah)
{
	x = ax;
	y = ay;
	width = aw;
	height = ah;
	layout();
}

/* two shelves on screen, the covers upright as the posters are, and a line
   below them with what the tile in the cursor is */
void CCoverWall::layout()
{
	int margin = OFFSET_INNER_MID;
	rows = 2;
	info_h = captionFont()->getHeight() + margin;
	shelf_h = (height - margin - info_h) / rows;
	int w = (shelf_h - titleFont()->getHeight() - captionFont()->getHeight() - lineFont()->getHeight() - 2 * margin) * 2 / 3;
	int h = w * 3 / 2;
	if (w != tile_w || h != tile_h)
		covers.clear();
	tile_w = std::max(w, 1);
	tile_h = std::max(h, 1);
	per_row = std::max(1, (width - margin) / (tile_w + margin));
}

const CCoverWall::Tile *CCoverWall::tile() const
{
	if (shelf >= shelves.size() || shelves[shelf].cursor >= shelves[shelf].tiles.size())
		return NULL;
	return &shelves[shelf].tiles[shelves[shelf].cursor];
}

bool CCoverWall::onGroup() const
{
	const Tile *t = tile();
	return t && t->group;
}

/* a group's items, a row of tiles per shelf */
std::vector<CCoverWall::Shelf> CCoverWall::groupShelves(const Tile &t) const
{
	std::vector<Shelf> shelves;
	size_t row = std::max(per_row, 1);
	for (size_t i = 0; i < t.items.size(); i++) {
		if (i % row == 0)
			shelves.push_back({ i ? "" : t.caption, {}, 0, 0 });
		shelves.back().tiles.push_back(part(t.items[i]));
	}
	return shelves;
}

void CCoverWall::show(const std::vector<Shelf> &wall, const std::function<bool(size_t)> &same)
{
	bool was = tile();
	std::string was_shelf = shelf < shelves.size() ? shelves[shelf].title : "";

	if (inGroup()) {
		std::vector<Shelf> inside;
		for (const Shelf &s : wall)
			for (const Tile &g : s.tiles)
				if (g.group && g.caption == group && inside.empty())
					inside = groupShelves(g);
		if (inside.empty()) {
			group.clear();
			shelves = wall;
			shelf = outside_shelf;
			first_shelf = outside_first;
		} else {
			outside = wall;
			shelves = inside;
		}
	} else
		shelves = wall;

	/* back to the item the cursor was on, on the shelf it was on */
	if (shelf >= shelves.size())
		shelf = shelves.empty() ? 0 : shelves.size() - 1;
	for (size_t s = 0; s < shelves.size() && was; s++)
		for (size_t i = 0; i < shelves[s].tiles.size(); i++)
			if (std::any_of(shelves[s].tiles[i].items.begin(), shelves[s].tiles[i].items.end(), same)
			    && (shelves[s].title == was_shelf || s == shelf)) {
				shelf = s;
				shelves[s].cursor = i;
				was = false;
				break;
			}
	keepVisible();
}

void CCoverWall::enter()
{
	const Tile *t = tile();
	if (!t || !t->group)
		return;
	group = t->caption;
	outside = shelves;
	outside_shelf = shelf;
	outside_first = first_shelf;
	shelves = groupShelves(*t);
	shelf = first_shelf = 0;
}

void CCoverWall::leave()
{
	if (!inGroup())
		return;
	group.clear();
	shelves = outside;
	shelf = outside_shelf;
	first_shelf = outside_first;
	keepVisible();
}

void CCoverWall::keepVisible()
{
	if (shelf < first_shelf)
		first_shelf = shelf;
	if (shelf >= first_shelf + rows)
		first_shelf = shelf - rows + 1;
	if (shelf >= shelves.size())
		return;
	Shelf &s = shelves[shelf];
	if (s.cursor < s.first)
		s.first = s.cursor;
	if (s.cursor >= s.first + per_row)
		s.first = s.cursor - per_row + 1;
}

bool CCoverWall::key(neutrino_msg_t msg)
{
	if (shelves.empty())
		return false;
	Shelf &s = shelves[shelf];
	if (msg == CRCInput::RC_left) {
		if (s.cursor > 0)
			s.cursor--;
	} else if (msg == CRCInput::RC_right) {
		if (s.cursor + 1 < s.tiles.size())
			s.cursor++;
	} else if (msg == CRCInput::RC_up) {
		if (shelf > 0)
			shelf--;
	} else if (msg == CRCInput::RC_down) {
		if (shelf + 1 < shelves.size())
			shelf++;
	} else if (msg == (neutrino_msg_t) g_settings.key_pageup) {
		s.cursor = s.cursor > (size_t) per_row ? s.cursor - per_row : 0;
	} else if (msg == (neutrino_msg_t) g_settings.key_pagedown) {
		s.cursor = std::min(s.cursor + per_row, s.tiles.size() - 1);
	} else
		return false;
	/* a shelf of a group continues the row above it, column for column */
	if (inGroup() && (msg == CRCInput::RC_up || msg == CRCInput::RC_down))
		shelves[shelf].cursor = std::min(s.cursor, shelves[shelf].tiles.size() - 1);
	keepVisible();
	paint();
	return true;
}

/* The wall copies a picture to the screen as it is, so an icon with
   transparent parts would show the TV picture there: it is laid on the
   ground of the tile. A picture of one transparency all over has it from
   the theme and stays. */
static void onGround(fb_pixel_t *pixels, int count, fb_pixel_t ground)
{
	bool even = true;
	for (int i = 1; i < count && even; i++)
		even = (pixels[i] >> 24) == (pixels[0] >> 24);
	if (even)
		return;
	for (int i = 0; i < count; i++)
	{
		unsigned a = pixels[i] >> 24;
		if (a == 0xff)
			continue;
		fb_pixel_t out = (a + (ground >> 24) * (255 - a) / 255) << 24;
		for (int s = 0; s < 24; s += 8)
			out |= ((((pixels[i] >> s) & 0xff) * a + ((ground >> s) & 0xff) * (255 - a)) / 255) << s;
		pixels[i] = out;
	}
}

/* the picture fitted into a tile, decoded once */
const CCoverWall::Cover *CCoverWall::cover(const std::string &path)
{
	struct stat st;
	if (path.empty() || stat(path.c_str(), &st) != 0)
		return NULL;
	for (auto it = covers.begin(); it != covers.end(); ++it)
		if (it->path == path && it->mtime == st.st_mtime) {
			covers.splice(covers.begin(), covers, it);
			return &covers.front();
		}
	int w = 0, h = 0;
	g_PicViewer->getSize(path.c_str(), &w, &h);
	if (w < 1 || h < 1)
		return NULL;
	int fw = tile_w, fh = h * tile_w / w;
	if (fh > tile_h) {
		fh = tile_h;
		fw = w * tile_h / h;
	}
	fb_pixel_t *pixels = g_PicViewer->getImage(path, fw, fh);
	if (!pixels)
		return NULL;
	onGround(pixels, fw * fh, COL_MENUCONTENTDARK_PLUS_0);
	covers.push_front({ path, st.st_mtime, fw, fh, std::shared_ptr<fb_pixel_t>(pixels, [](fb_pixel_t *p) { cs_free_uncached(p); }) });
	if (covers.size() > COVER_CACHE)
		covers.pop_back();
	return &covers.front();
}

void CCoverWall::paintTile(const Tile &t, int tx, int ty, bool cursor)
{
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	int frame = fb->scale2Res(3);
	if (cursor)
		fb->paintBoxFrame(tx - frame, ty - frame, tile_w + 2 * frame, tile_h + 2 * frame, frame, COL_MENUCONTENTSELECTED_PLUS_0, RADIUS_SMALL);

	const Cover *c = NULL;
	for (size_t item : t.items)
		if ((c = cover(picture(item))))
			break;
	if (c) {
		if (c->w < tile_w || c->h < tile_h)
			fb->paintBoxRel(tx, ty, tile_w, tile_h, COL_MENUCONTENTDARK_PLUS_0);
		fb->blitBox2FB(c->pixels.get(), c->w, c->h, tx + (tile_w - c->w) / 2, ty + (tile_h - c->h) / 2);
	} else {
		fb->paintBoxRel(tx, ty, tile_w, tile_h, COL_MENUCONTENTDARK_PLUS_0, RADIUS_SMALL);
		int lh = captionFont()->getHeight();
		captionFont()->RenderString(tx + OFFSET_INNER_SMALL, ty + (tile_h + lh) / 2, tile_w - 2 * OFFSET_INNER_SMALL, t.caption, COL_MENUCONTENTDARK_TEXT);
	}
	paintBadge(t, tx + OFFSET_INNER_SMALL, ty + OFFSET_INNER_SMALL);

	int cy = ty + tile_h + OFFSET_INNER_SMALL;
	int ch = captionFont()->getHeight(), lh = lineFont()->getHeight();
	fb_pixel_t colour = COL_MENUCONTENT_TEXT;
	if (cursor) {
		fb->paintBoxRel(tx - frame, cy, tile_w + 2 * frame, ch + lh, COL_MENUCONTENTSELECTED_PLUS_0, RADIUS_SMALL);
		colour = COL_MENUCONTENTSELECTED_TEXT;
	}
	captionFont()->RenderString(tx, cy + ch, tile_w, t.caption, colour);
	lineFont()->RenderString(tx, cy + ch + lh, tile_w, t.line2, cursor ? colour : COL_MENUCONTENTINACTIVE_TEXT);
}

void CCoverWall::paintInfo()
{
	const Tile *t = tile();
	if (!t)
		return;
	int margin = OFFSET_INNER_MID;
	captionFont()->RenderString(x + margin, y + height - margin / 2, width - 2 * margin, info(*t), COL_MENUCONTENT_TEXT);
}

void CCoverWall::paint()
{
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	fb->paintBoxRel(x, y, width, height, COL_MENUCONTENT_PLUS_0);
	int margin = OFFSET_INNER_MID;
	int th = titleFont()->getHeight();
	if (shelves.empty()) {
		titleFont()->RenderString(x + margin, y + margin + th, width - 2 * margin, emptyText(), COL_MENUCONTENTINACTIVE_TEXT);
		return;
	}
	for (int r = 0; r < rows && first_shelf + r < shelves.size(); r++) {
		size_t index = first_shelf + r;
		const Shelf &s = shelves[index];
		int sy = y + margin + r * shelf_h;
		titleFont()->RenderString(x + margin, sy + th, width - 2 * margin, s.title, COL_MENUCONTENT_TEXT);
		if (index == shelf && s.tiles.size() > (size_t) per_row) {
			std::string where = to_string(s.cursor + 1) + "/" + to_string(s.tiles.size());
			int ww = titleFont()->getRenderWidth(where);
			titleFont()->RenderString(x + width - margin - ww, sy + th, ww, where, COL_MENUCONTENTINACTIVE_TEXT);
		}
		for (size_t i = s.first, k = 0; i < s.tiles.size() && k < (size_t) per_row; i++, k++)
			paintTile(s.tiles[i], x + margin + (int) k * (tile_w + margin), sy + th + margin, index == shelf && i == s.cursor);
	}
	paintInfo();
}

void CCoverWall::hide()
{
	CFrameBuffer::getInstance()->paintBackgroundBoxRel(x, y, width, height);
}

size_t CCoverWall::count() const
{
	size_t n = 0;
	for (const Shelf &s : shelves)
		n += s.tiles.size();
	return n;
}

std::string CCoverWall::text(size_t i) const
{
	for (const Shelf &s : shelves) {
		if (i < s.tiles.size()) {
			const Tile &t = s.tiles[i];
			return (s.title.empty() ? "" : s.title + ": ") + t.caption + (t.line2.empty() ? "" : " - " + t.line2);
		}
		i -= s.tiles.size();
	}
	return "";
}

std::string CCoverWall::tileName() const
{
	const Tile *t = tile();
	return !t ? "" : t->caption + (t->line2.empty() ? "" : ", " + t->line2);
}

/* an open group is one shelf to the listener, however many rows it takes */
std::string CCoverWall::shelfName() const
{
	return inGroup() ? group : shelf < shelves.size() ? shelves[shelf].title : "";
}

size_t CCoverWall::current() const
{
	size_t n = 0;
	for (size_t s = 0; s < shelf && s < shelves.size(); s++)
		n += shelves[s].tiles.size();
	return shelf < shelves.size() ? n + shelves[shelf].cursor : 0;
}

void CCoverWall::select(size_t i)
{
	for (size_t s = 0; s < shelves.size(); s++) {
		if (i < shelves[s].tiles.size()) {
			shelf = s;
			shelves[s].cursor = i;
			keepVisible();
			return;
		}
		i -= shelves[s].tiles.size();
	}
}
