// Unacknowledged alarms, newest first: the one record of them. The panel shows the oldest
// as a popup until it is acknowledged (by any front end); the web page and the console list
// them all. Counts and per-channel flags are read from here, never stored elsewhere.
// Not thread-safe: the app holds the state lock around every call.
#pragma once
#include <cstdint>

namespace core {

struct AlarmEntry {
    uint32_t id = 0;   // unique for the run; 0 = none
    int channel = -1;  // -1 = not a channel's
    char title[22] = "";
    char line1[22] = "";
    char line2[22] = "";
};

class AlarmList {
public:
    static constexpr int kCap = 8;  // when full the oldest one is dropped
    uint32_t post(int channel, const char* title, const char* line1, const char* line2);
    int count() const { return n_; }
    const AlarmEntry& at(int i) const { return e_[i]; }  // 0 = newest
    const AlarmEntry* oldest() const { return n_ ? &e_[n_ - 1] : nullptr; }
    bool has(uint32_t id) const;
    bool ack(uint32_t id);
    void ack_all() { n_ = 0; }
    bool channel_unacked(int ch) const;

private:
    AlarmEntry e_[kCap];
    int n_ = 0;
    uint32_t next_id_ = 1;
};

}  // namespace core
