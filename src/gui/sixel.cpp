/*
	Sixel images, decoded into ARGB pixels for the terminal

	The format is that of the VT340 as xterm and other terminals take it:
	each data byte is a column of six pixels in the current colour, "#"
	selects or defines a colour, "!" repeats, "$" returns to the left edge
	and "-" goes down six pixels.

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include <string.h>
#include <algorithm>
#include <cmath>

#include <gui/sixel.h>

static uint32_t rgb(unsigned int r, unsigned int g, unsigned int b)
{
	r = std::min(r, 100u) * 255 / 100;
	g = std::min(g, 100u) * 255 / 100;
	b = std::min(b, 100u) * 255 / 100;
	return 0xff000000 | r << 16 | g << 8 | b;
}

/* hue 0 is blue in sixel, 120 red and 240 green */
static uint32_t hls(unsigned int h, unsigned int l, unsigned int s)
{
	float hue = ((h + 240) % 360) / 60.0f;
	float lum = std::min(l, 100u) / 100.0f;
	float sat = std::min(s, 100u) / 100.0f;
	float c = (1 - std::abs(2 * lum - 1)) * sat;
	float x = c * (1 - std::abs(hue - 2 * (int)(hue / 2) - 1));
	float m = lum - c / 2;
	float r = 0, g = 0, b = 0;
	switch ((int)hue)
	{
		case 0: r = c; g = x; break;
		case 1: r = x; g = c; break;
		case 2: g = c; b = x; break;
		case 3: g = x; b = c; break;
		case 4: r = x; b = c; break;
		default: r = c; b = x; break;
	}
	return rgb((r + m) * 100 + 0.5f, (g + m) * 100 + 0.5f, (b + m) * 100 + 0.5f);
}

CSixel::CSixel(const char *head, size_t len, unsigned int maxW, unsigned int maxH)
{
	width = height = 0;
	command = DATA;
	paramCount = 0;
	maxWidth = maxW;
	maxHeight = maxH;
	capWidth = capHeight = 0;
	rasterWidth = rasterHeight = 0;
	x = y = 0;
	repeat = 1;
	color = 0;

	/* P2 = 1: pixels nobody draws stay as they are */
	unsigned int n = 0, p = 0;
	for (size_t i = 0; i < len; i++)
	{
		if (head[i] == ';')
			n++;
		else if (n == 1 && head[i] >= '0' && head[i] <= '9')
			p = std::min(p * 10 + head[i] - '0', 9u);
	}
	transparent = p == 1;

	/* the VT340's colours, the rest black */
	static const unsigned char vt340[16][3] = {
		{  0,  0,  0 }, { 20, 20, 80 }, { 80, 13, 13 }, { 20, 80, 20 },
		{ 80, 20, 80 }, { 20, 80, 80 }, { 80, 80, 20 }, { 53, 53, 53 },
		{ 26, 26, 26 }, { 33, 33, 60 }, { 60, 26, 26 }, { 33, 60, 33 },
		{ 60, 33, 60 }, { 33, 60, 60 }, { 60, 60, 33 }, { 80, 80, 80 },
	};
	for (unsigned int i = 0; i < 1024; i++)
		palette[i] = i < 16 ? rgb(vt340[i][0], vt340[i][1], vt340[i][2]) : rgb(0, 0, 0);
}

void CSixel::reserve(unsigned int w, unsigned int h)
{
	w = std::min(w, maxWidth);
	h = std::min(h, maxHeight);
	if (w <= capWidth && h <= capHeight)
		return;
	/* grow in steps, an image without raster attributes grows band by band */
	unsigned int cw = std::min(std::max(w, capWidth + capWidth / 2), maxWidth);
	unsigned int ch = std::min(std::max(h, capHeight + capHeight / 2), maxHeight);
	std::vector<uint32_t> grown((size_t)cw * ch, 0);
	for (unsigned int row = 0; row < capHeight; row++)
		memcpy(&grown[(size_t)row * cw], &pixels[(size_t)row * capWidth], capWidth * sizeof(uint32_t));
	pixels.swap(grown);
	capWidth = cw;
	capHeight = ch;
}

void CSixel::endCommand()
{
	switch (command)
	{
		case COLOR:
			if (paramCount >= 5 && params[1] == 1)
				palette[params[0] % 1024] = hls(params[2], params[3], params[4]);
			else if (paramCount >= 5 && params[1] == 2)
				palette[params[0] % 1024] = rgb(params[2], params[3], params[4]);
			color = params[0] % 1024;
			break;
		case REPEAT:
			repeat = std::max(params[0], 1u);
			break;
		case RASTER:
			if (paramCount >= 4)
			{
				rasterWidth = std::min(params[2], maxWidth);
				rasterHeight = std::min(params[3], maxHeight);
				reserve(rasterWidth, rasterHeight);
			}
			break;
		case DATA:
			break;
	}
	command = DATA;
}

void CSixel::paint(unsigned int bits)
{
	unsigned int n = repeat;
	repeat = 1;
	if (x >= maxWidth || y >= maxHeight)
	{
		x += n;
		return;
	}
	n = std::min(n, maxWidth - x);
	if (bits)
	{
		unsigned int last = 5;
		while (!(bits & 1 << last))
			last--;
		reserve(x + n, y + last + 1);
		uint32_t c = palette[color];
		for (unsigned int i = 0; i <= last && y + i < capHeight; i++)
			if (bits & 1 << i)
				std::fill_n(&pixels[(size_t)(y + i) * capWidth + x], n, c);
		height = std::max(height, std::min(y + last + 1, maxHeight));
	}
	x += n;
	width = std::max(width, x);
}

void CSixel::feed(const char *data, size_t len)
{
	for (size_t i = 0; i < len; i++)
	{
		unsigned char c = data[i];
		if (command != DATA)
		{
			if (c >= '0' && c <= '9')
			{
				if (paramCount == 0)
					paramCount = 1;
				unsigned int &p = params[paramCount - 1];
				p = std::min(p * 10 + c - '0', 99999u);
				continue;
			}
			if (c == ';')
			{
				if (paramCount == 0)
					paramCount = 1;
				if (paramCount < 5)
					params[paramCount++] = 0;
				continue;
			}
			endCommand();
		}
		switch (c)
		{
			case '#':
			case '!':
			case '"':
				command = c == '#' ? COLOR : c == '!' ? REPEAT : RASTER;
				memset(params, 0, sizeof(params));
				paramCount = 0;
				break;
			case '$':
				x = 0;
				break;
			case '-':
				x = 0;
				y += 6;
				break;
			default:
				if (c >= '?' && c <= '~')
					paint(c - '?');
				break;
		}
	}
}

void CSixel::finish(uint32_t background)
{
	endCommand();
	width = std::max(width, rasterWidth);
	height = std::max(height, rasterHeight);
	if (!width || !height)
	{
		width = height = 0;
		pixels.clear();
		return;
	}
	reserve(width, height);
	if (capWidth != width || capHeight != height)
	{
		for (unsigned int row = 1; row < height; row++)
			memmove(&pixels[(size_t)row * width], &pixels[(size_t)row * capWidth], width * sizeof(uint32_t));
		pixels.resize((size_t)width * height);
		pixels.shrink_to_fit();
		capWidth = width;
		capHeight = height;
	}
	if (!transparent)
		for (uint32_t &p : pixels)
			if (!p)
				p = background;
}
