#include "focus.h"
#include "common.h"

#include <cmath>

using namespace ui;

namespace focus {

std::wstring Name(int mode) {
    switch (mode) {
    case kDnd: return mc::T(L"Jangan Ganggu", L"Do Not Disturb");
    case kWork: return mc::T(L"Kerja", L"Work");
    case kPersonal: return mc::T(L"Pribadi", L"Personal");
    case kSleep: return mc::T(L"Tidur", L"Sleep");
    default: return mc::T(L"Mati", L"Off");
    }
}

void Glyph(ID2D1DeviceContext* dc, const D2D1_RECT_F& b, D2D1_COLOR_F c, int mode) {
    const float w = b.right - b.left, h = b.bottom - b.top;
    const float s = std::min(w, h);
    const float cx = (b.left + b.right) / 2, cy = (b.top + b.bottom) / 2;
    const float lw = std::max(1.2f, s * 0.11f);
    switch (mode) {
    case kWork: {
        // A briefcase: body, handle and a band.
        const D2D1_RECT_F body = D2D1::RectF(cx - s * 0.46f, cy - s * 0.2f, cx + s * 0.46f, cy + s * 0.38f);
        FillRR(dc, body, s * 0.1f, c);
        StrokeRR(dc, D2D1::RectF(cx - s * 0.17f, cy - s * 0.38f, cx + s * 0.17f, cy - s * 0.17f), s * 0.06f, c, lw);
        break;
    }
    case kPersonal:
        // A person: head and shoulders.
        FillCircle(dc, cx, cy - s * 0.2f, s * 0.2f, c);
        FillRR(dc, D2D1::RectF(cx - s * 0.36f, cy + s * 0.08f, cx + s * 0.36f, cy + s * 0.44f), s * 0.18f, c);
        break;
    case kSleep: {
        // A bed: headboard, mattress, pillow.
        FillRR(dc, D2D1::RectF(cx - s * 0.48f, cy - s * 0.32f, cx - s * 0.36f, cy + s * 0.38f), s * 0.05f, c);
        FillRR(dc, D2D1::RectF(cx - s * 0.48f, cy + s * 0.02f, cx + s * 0.48f, cy + s * 0.22f), s * 0.05f, c);
        FillRR(dc, D2D1::RectF(cx + s * 0.38f, cy + s * 0.1f, cx + s * 0.48f, cy + s * 0.38f), s * 0.04f, c);
        FillRR(dc, D2D1::RectF(cx - s * 0.3f, cy - s * 0.14f, cx - s * 0.02f, cy + s * 0.0f), s * 0.07f, c);
        break;
    }
    default:
        GMoon(dc, b, c);
        break;
    }
}

namespace {
time_t At(time_t day, int hour, int addDays) {
    tm t = {};
    localtime_s(&t, &day);
    t.tm_mday += addDays;
    t.tm_hour = hour;
    t.tm_min = 0;
    t.tm_sec = 0;
    t.tm_isdst = -1;
    return mktime(&t);
}
int HourOf(time_t v) {
    tm t = {};
    localtime_s(&t, &v);
    return t.tm_hour;
}
} // namespace

time_t Until(int span, time_t now) {
    switch (span) {
    case kHour: return now + 3600;
    case kEvening: {
        const time_t e = At(now, 19, 0);
        return e > now + 900 ? e : now + 3600;
    }
    case kMorning: return HourOf(now) < 5 ? At(now, 8, 0) : At(now, 8, 1);
    default: return 0;
    }
}

bool EveningLeft(time_t now) { return HourOf(now) < 18; }

std::wstring UntilText(time_t until, time_t now) {
    if (until == 0) return mc::T(L"Nyala", L"On");
    tm u = {}, n = {};
    localtime_s(&u, &until);
    localtime_s(&n, &now);
    wchar_t hm[16];
    swprintf(hm, 16, L"%02d:%02d", u.tm_hour, u.tm_min);
    if (u.tm_yday != n.tm_yday || u.tm_year != n.tm_year) return std::wstring(mc::T(L"Sampai besok ", L"Until tomorrow ")) + hm;
    return std::wstring(mc::T(L"Sampai ", L"Until ")) + hm;
}

bool InWindow(int from, int to, int now) {
    if (from == to) return false;
    if (from < to) return now >= from && now < to;
    return now >= from || now < to; // past midnight
}

int SecondsUntil(int minuteOfDay, time_t now) {
    tm t = {};
    localtime_s(&t, &now);
    const int nowSec = t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
    int d = minuteOfDay * 60 - nowSec;
    if (d <= 0) d += 86400;
    return d;
}
} // namespace focus
