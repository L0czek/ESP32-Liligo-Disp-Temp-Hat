#include "alarm_list.h"

#include <cstdio>

namespace core {

uint32_t AlarmList::post(int channel, const char* title, const char* line1, const char* line2) {
    if (n_ == kCap) --n_;  // drop the oldest
    for (int i = n_; i > 0; --i) e_[i] = e_[i - 1];
    AlarmEntry& a = e_[0];
    a = AlarmEntry{};
    a.id = next_id_++;
    if (!next_id_) next_id_ = 1;
    a.channel = channel;
    std::snprintf(a.title, sizeof a.title, "%s", title ? title : "");
    std::snprintf(a.line1, sizeof a.line1, "%s", line1 ? line1 : "");
    std::snprintf(a.line2, sizeof a.line2, "%s", line2 ? line2 : "");
    ++n_;
    return a.id;
}

bool AlarmList::next_unshown(AlarmEntry* out) {
    for (int i = n_ - 1; i >= 0; --i)
        if (!e_[i].shown) {
            e_[i].shown = true;
            *out = e_[i];
            return true;
        }
    return false;
}

bool AlarmList::ack(uint32_t id) {
    for (int i = 0; i < n_; ++i)
        if (e_[i].id == id) {
            for (int k = i; k < n_ - 1; ++k) e_[k] = e_[k + 1];
            --n_;
            return true;
        }
    return false;
}

bool AlarmList::channel_unacked(int ch) const {
    for (int i = 0; i < n_; ++i)
        if (e_[i].channel == ch) return true;
    return false;
}

}  // namespace core
