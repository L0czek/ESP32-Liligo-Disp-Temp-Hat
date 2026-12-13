// Unacknowledged alarms, newest first: what the panel's popup, its Alarms menu, the web
// page and the console all show. An alarm stays until acknowledged; hiding its popup only
// marks it shown. Not thread-safe: the app holds the state lock around every call.
#pragma once
#include <cstdint>

namespace core {

struct AlarmEntry {
    uint32_t id = 0;   // unique for the run; 0 = none
    int channel = -1;  // -1 = not a channel's
    char title[22] = "";
    char line1[22] = "";
    char line2[22] = "";
    bool shown = false;  // its popup has been on screen
};

class AlarmList {
public:
    static constexpr int kCap = 8;  // when full the oldest one is dropped
    uint32_t post(int channel, const char* title, const char* line1, const char* line2);
    int count() const { return n_; }
    const AlarmEntry& at(int i) const { return e_[i]; }  // 0 = newest
    bool next_unshown(AlarmEntry* out);                  // oldest not yet shown; marks it
    bool ack(uint32_t id);
    void ack_all() { n_ = 0; }
    bool channel_unacked(int ch) const;

private:
    AlarmEntry e_[kCap];
    int n_ = 0;
    uint32_t next_id_ = 1;
};

}  // namespace core
