// Host tests for core::AlarmList.
#include <cstdio>
#include <cstring>

#include "alarm_list.h"

static int g_fail = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                   \
        }                                                               \
    } while (0)

using core::AlarmEntry;
using core::AlarmList;

static void newest_first_and_popups_oldest_first() {
    AlarmList l;
    CHECK(l.oldest() == nullptr);
    const uint32_t a = l.post(2, "ALARM  TC2", "Thermocouple OPEN", "Heater K3 is OFF");
    const uint32_t b = l.post(-1, "POWER", "OVERLOAD", "");
    CHECK(a && b && a != b);
    CHECK(l.count() == 2 && l.at(0).id == b && l.at(1).id == a);
    CHECK(!std::strcmp(l.at(1).line1, "Thermocouple OPEN"));
    // The panel shows one popup at a time, oldest first, until it is acknowledged.
    CHECK(l.oldest() && l.oldest()->id == a);
    CHECK(l.has(a) && l.has(b));
    CHECK(l.ack(a));
    CHECK(!l.has(a));  // acknowledged elsewhere: the popup showing it closes
    CHECK(l.oldest() && l.oldest()->id == b);
}

static void ack_one_and_all() {
    AlarmList l;
    const uint32_t a = l.post(2, "A", "", "");
    const uint32_t b = l.post(2, "B", "", "");
    l.post(5, "C", "", "");
    CHECK(l.channel_unacked(2) && l.channel_unacked(5) && !l.channel_unacked(0));
    CHECK(l.ack(a));
    CHECK(l.channel_unacked(2));  // b still open for that channel
    CHECK(!l.ack(a));             // already gone
    CHECK(l.ack(b) && !l.channel_unacked(2));
    CHECK(l.count() == 1 && !std::strcmp(l.at(0).title, "C"));
    l.ack_all();
    CHECK(l.count() == 0 && !l.channel_unacked(5));
}

static void full_drops_oldest() {
    AlarmList l;
    const uint32_t first = l.post(0, "0", "", "");
    for (int i = 1; i < AlarmList::kCap + 2; ++i) l.post(0, "x", "", "");
    CHECK(l.count() == AlarmList::kCap);
    CHECK(!l.ack(first));
}

static void long_text_is_cut() {
    AlarmList l;
    l.post(-1, "0123456789012345678901234567", "", "");
    CHECK(std::strlen(l.at(0).title) == 21);
}

int main() {
    newest_first_and_popups_oldest_first();
    ack_one_and_all();
    full_drops_oldest();
    long_text_is_cut();
    std::printf("alarms\n%s\n", g_fail ? "FAILED" : "all passed");
    return g_fail ? 1 : 0;
}
