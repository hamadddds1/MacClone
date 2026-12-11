// Calendar events for the menu bar calendar, from iCal (.ics) links: a calendar's secret
// address (Google Calendar, Outlook and iCloud all give one) and, if wanted, public holidays.
// Links are read on a background thread every 30 minutes and kept on disk for when offline.
#pragma once
#include "common.h"

#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ical {

struct Event {
    time_t start = 0, end = 0;
    bool allDay = false;
    bool holiday = false;      // from the holidays calendar
    std::wstring title;
};

// Events in [from, to), repeating ones expanded (daily, weekly with days, monthly, yearly).
std::vector<Event> Parse(const std::string& text, time_t from, time_t to);

// Google's public holiday calendar for Indonesia, in Indonesian or English.
std::wstring HolidaysUrl(bool indonesian);

class Feed {
public:
    ~Feed();
    // Links to read; posts WM_MC_CALENDAR to notify when new events are in.
    void Set(const std::vector<std::wstring>& urls, const std::wstring& holidays, HWND notify);
    void Refresh();                    // read the links again now (background)
    bool Busy() const { return busy_; }
    std::wstring LastError() const;
    // Events that touch a local day, sorted; all-day first.
    std::vector<Event> Day(int year, int month, int day) const;
    // For the self-test: use these events and no links.
    void SetForTest(std::vector<Event> events);

private:
    void Work(std::vector<std::wstring> urls, std::wstring holidays);
    mutable std::mutex m_;
    std::vector<Event> events_;
    std::vector<std::wstring> urls_;
    std::wstring holidays_, error_;
    HWND notify_ = nullptr;
    std::thread thread_;
    bool busy_ = false;
};

} // namespace ical
