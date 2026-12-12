/*
	Sixel images, decoded into ARGB pixels for the terminal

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

#ifndef __SIXEL_H__
#define __SIXEL_H__

#include <stddef.h>
#include <stdint.h>
#include <vector>

class CSixel
{
	public:
		/* head is the DCS header (parameters and final byte); the image
		 * is cut to maxWidth x maxHeight */
		CSixel(const char *head, size_t len, unsigned int maxWidth, unsigned int maxHeight);
		void feed(const char *data, size_t len);
		/* ends the image; pixels nobody drew get background unless the
		 * image asked for them to stay transparent */
		void finish(uint32_t background);

		unsigned int width, height;
		std::vector<uint32_t> pixels; /* ARGB, width * height */

	private:
		enum { DATA, COLOR, REPEAT, RASTER } command;
		unsigned int params[5];
		unsigned int paramCount;
		bool transparent;
		unsigned int maxWidth, maxHeight;
		unsigned int capWidth, capHeight; /* of the pixels allocated */
		unsigned int rasterWidth, rasterHeight;
		unsigned int x, y;
		unsigned int repeat;
		unsigned int color;
		uint32_t palette[1024];

		void endCommand();
		void paint(unsigned int bits);
		void reserve(unsigned int w, unsigned int h);
};

#endif
