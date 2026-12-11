// Focus, the Mac way: Do Not Disturb, Work, Personal or Sleep, for an hour, until this evening,
// until tomorrow morning or until turned off. While a Focus is on, banners stay quiet (the
// notices still land in Notification Center), Windows' own banners are paused, and the menu bar
// shows the Focus's symbol. When it ends, one banner says how many notices came in meanwhile.
// Sleep can also come on by itself at night.
#pragma once
#include "ui.h"

#include <ctime>
#include <string>

namespace focus {
enum Mode : int { kOff = 0, kDnd = 1, kWork = 2, kPersonal = 3, kSleep = 4, kModes = 5 };
// How long, as offered in Control Center.
enum Span : int { kHour = 0, kEvening = 1, kMorning = 2, kForever = 3 };

std::wstring Name(int mode);
// The Focus's symbol: moon, briefcase, person, bed.
void Glyph(ID2D1DeviceContext* dc, const D2D1_RECT_F& box, D2D1_COLOR_F c, int mode);

// When a Focus started at `now` (local time) for `span` ends; 0 = until turned off.
// "This evening" is 19:00 (an hour from now when it's already later); "tomorrow morning" is 08:00
// the next day (today, in the small hours).
time_t Until(int span, time_t now);
// Whether "this evening" still makes sense (before 18:00); otherwise Control Center offers the morning.
bool EveningLeft(time_t now);
// "Until 19:00", "Until tomorrow 08:00", "On".
std::wstring UntilText(time_t until, time_t now);
// Minutes after midnight inside [from, to), wrapping past midnight (23:00 to 07:00).
bool InWindow(int fromMin, int toMin, int nowMin);
// Seconds from `now` until the clock next reads `minuteOfDay`.
int SecondsUntil(int minuteOfDay, time_t now);
} // namespace focus
