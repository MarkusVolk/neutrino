/*
	The bar of the player: title, position and buttons over a recording

	It is drawn over the picture while the player goes on reading the keys,
	and collects the presses of left and right into one jump.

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

#ifndef __playerbar_h__
#define __playerbar_h__

#include <gui/components/cc.h>

#include <functional>
#include <stdint.h>
#include <string>
#include <vector>

class CPlayerBar
{
	public:
		struct Button
		{
			std::string text;
			std::function<void()> press;
		};
		struct State
		{
			std::string icon;
			std::string title;
			std::string speed;
			int position;
			int duration;
		};

		CPlayerBar();

		/* where it starts on the screen */
		static int top();
		bool visible() const { return painted; }
		/* on the screen for the time of the infobar, or until it is dropped */
		void show(bool stay = false);
		/* off the screen; keep leaves one that stays its time */
		void hide(bool keep = false);
		bool wanted() const;
		bool stays() const { return until == INT64_MAX; }
		/* something else was drawn over it */
		void repaint() { last.clear(); }
		void paint(const State &s);

		void setButtons(const std::vector<Button> &b) { buttons = b; focus = -1; }
		bool onButtons() const { return focus >= 0; }
		void enterButtons() { focus = buttons.empty() ? -1 : 0; }
		void leaveButtons() { focus = -1; }
		void moveButton(bool right);
		std::function<void()> button() const { return buttons[focus].press; }

		/* each press jumps further, one the other way takes a step back */
		void seek(bool forward, int position, int end);
		bool seeking() const { return steps != 0; }
		bool seekDue() const;
		/* the position to jump to; there is no jump any more then */
		int takeSeek();
		/* how long to wait for a key at most */
		int wait(int ms) const;

		std::string describe(const State &s) const;

	private:
		bool painted;
		int64_t until;
		int x, y, w, h;
		CProgressBar scale;
		/* what each row shows, to paint only what changed */
		std::vector<std::string> last;

		std::vector<Button> buttons;
		int focus;

		int steps;
		int from;
		int target;
		int64_t seek_at;

		std::string seekText() const;
		bool changed(size_t row, const std::string &now);
};

#endif
