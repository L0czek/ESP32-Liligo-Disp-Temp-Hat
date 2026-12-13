// Host tests for the pure-logic core (no ESP-IDF). Build and run:
//   cmake -S test/host -B build-host && cmake --build build-host && ./build-host/test_core
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "power_manager.h"
#include "thermo.h"

static int g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_fail;                                                        \
        }                                                                    \
    } while (0)
#define NEAR(a, b, tol) CHECK(std::fabs((a) - (b)) <= (tol))

using core::PowerAlarm;
using core::PowerConfig;
using core::PowerManager;

// Simulated ZD-937-style ceramic heater: 48 W hot, 2x when cold. Power decays from the
// cold value towards the hot value while on (tau_on) and recovers while off (tau_off).
struct SimHeater {
    float hot_w = 48.0f;
    float surge = 2.0f;
    float tau_on_s = 8.0f;
    float tau_off_s = 20.0f;
    float warmth = 0.0f;  // 0 = cold, 1 = hot
    bool on = false;
    float power() const { return on ? hot_w * (surge - (surge - 1.0f) * warmth) : 0.0f; }
    void tick(float dt) {
        if (on)
            warmth += (1.0f - warmth) * (dt / tau_on_s);
        else
            warmth -= warmth * (dt / tau_off_s);
    }
};

struct Rig {
    PowerManager pm;
    SimHeater h[8];
    uint32_t t = 0;
    float max_seen = 0;
    bool ina_ok = true;
    float bus_v = 24.0f;
    explicit Rig(const PowerConfig& c = PowerConfig()) : pm(c) {}
    float total() const {
        float s = 0;
        for (auto& x : h) s += x.power();
        return s;
    }
    // Advance 10 ms: one INA226 reading + one scheduler step.
    void tick() {
        t += 10;
        for (auto& x : h) x.tick(0.010f);
        float p = total();
        if (p > max_seen) max_seen = p;
        if (ina_ok) pm.on_sample(t, p, bus_v);
        pm.step(t);
        for (int k = 0; k < 8; ++k) h[k].on = pm.relay_on(k);
    }
    void run_ms(uint32_t ms) {
        for (uint32_t i = 0; i < ms / 10; ++i) tick();
    }
};

static void test_cold_start_respects_budget() {
    Rig r;
    for (int k = 0; k < 8; ++k) r.pm.request(k, true, 0);
    r.run_ms(10);  // first sample before anything switches
    r.run_ms(120000);
    int on = 0;
    for (int k = 0; k < 8; ++k) on += r.pm.relay_on(k);
    CHECK(on == 8);  // 8 x 48 W hot = 384 W fits in 440 W
    std::printf("  cold start: peak %.0f W (budget %.0f W)\n", r.max_seen, r.pm.config().budget_w());
    CHECK(r.max_seen <= r.pm.config().budget_w() + 1.0f);
    // Learned values: cold ~96 W (peak), floor 2 x hot.
    for (int k = 0; k < 8; ++k) {
        if (!(r.pm.cold_w(k) > 80.0f && r.pm.cold_w(k) <= 97.0f))
            std::printf("  heater %d learned cold %.1f W\n", k, r.pm.cold_w(k));
        CHECK(r.pm.cold_w(k) > 80.0f && r.pm.cold_w(k) <= 97.0f);
    }
}

static void test_one_start_at_a_time() {
    Rig r;
    for (int k = 0; k < 8; ++k) r.pm.request(k, true, 0);
    r.run_ms(10);
    int prev = 0;
    uint32_t last_change = 0;
    for (int k = 0; k < 8; ++k)
        if (r.pm.relay_on(k)) {
            ++prev;
            last_change = r.t;
        }
    bool ok = true;
    for (int i = 0; i < 3000; ++i) {
        r.tick();
        int on = 0;
        for (int k = 0; k < 8; ++k) on += r.pm.relay_on(k);
        if (on > prev) {
            if (on - prev > 1) ok = false;
            if (last_change && r.t - last_change < r.pm.config().start_interval_ms) {
                std::printf("  start %u ms after previous\n", (unsigned)(r.t - last_change));
                ok = false;
            }
            last_change = r.t;
        }
        prev = on;
    }
    CHECK(ok);
}

static void test_turn_off_immediate() {
    Rig r;
    r.pm.request(3, true, 0);
    r.run_ms(3000);
    CHECK(r.pm.relay_on(3));
    r.pm.request(3, false);
    r.tick();
    CHECK(!r.pm.relay_on(3));
}

static void test_no_reading_all_off() {
    Rig r;
    for (int k = 0; k < 4; ++k) r.pm.request(k, true, 0);
    r.run_ms(20000);
    CHECK(r.pm.relay_on(0));
    r.ina_ok = false;
    r.run_ms(1100);
    for (int k = 0; k < 8; ++k) CHECK(!r.pm.relay_on(k));
    bool saw = false;
    PowerAlarm a;
    while ((a = r.pm.take_alarm()) != PowerAlarm::None) saw |= (a == PowerAlarm::NoReading);
    CHECK(saw);
    // Nothing starts without readings.
    r.run_ms(5000);
    for (int k = 0; k < 8; ++k) CHECK(!r.pm.relay_on(k));
}

static void test_overload_sheds_last() {
    // Heaters much bigger than the pm assumes after learning lies: force with set_learned.
    Rig r;
    for (int k = 0; k < 8; ++k) {
        r.h[k].hot_w = 100.0f;  // 200 W cold: unknown to the pm
        r.pm.set_learned(k, 60.0f, 0.0f);  // wrong, too low
    }
    for (int k = 0; k < 8; ++k) r.pm.request(k, true, 0);
    r.run_ms(10);
    r.run_ms(30000);
    // It must never stay above budget for long; any Overload must shed.
    int overloads = 0;
    PowerAlarm a;
    int who;
    while ((a = r.pm.take_alarm(&who)) != PowerAlarm::None)
        if (a == PowerAlarm::Overload) ++overloads;
    std::printf("  wrong learned values: peak %.0f W, %d overload sheds\n", r.max_seen, overloads);
    CHECK(r.total() <= r.pm.config().budget_w() + 1.0f);
    // After learning from the surges, cold estimates must have gone up.
    for (int k = 0; k < 8; ++k)
        if (r.pm.cold_w(k) > 60.0f) return;
    CHECK(false);
}

static void test_supply_sag() {
    Rig r;
    r.pm.request(0, true, 0);
    r.run_ms(10);
    r.bus_v = 21.0f;  // supply current-limiting as soon as the heater closes
    r.run_ms(3000);
    bool saw = false;
    PowerAlarm a;
    while ((a = r.pm.take_alarm()) != PowerAlarm::None) saw |= (a == PowerAlarm::SupplySag);
    CHECK(saw);
}

static void test_priority_order() {
    Rig r;
    r.pm.request(2, true, 5.0f);
    r.pm.request(6, true, 50.0f);
    r.run_ms(10);
    r.tick();
    CHECK(r.pm.relay_on(6));
    CHECK(!r.pm.relay_on(2));
    CHECK(r.pm.queue_position(2) == 1);
}

static void test_max31856_codec() {
    using namespace core::max31856;
    // Datasheet examples: +1600 degC = 0x640000, -250 degC = 0xF06000, 0.0078125 = 0x000020
    NEAR(decode_tc(0x64, 0x00, 0x00), 1600.0f, 1e-3);
    NEAR(decode_tc(0xF0, 0x60, 0x00), -250.0f, 1e-3);
    NEAR(decode_tc(0x00, 0x00, 0x20), 0.0078125f, 1e-6);
    // CJ: +125 = 0x7D00, -55 = 0xC900, 0.015625 = 0x0004
    NEAR(decode_cj(0x7D, 0x00), 125.0f, 1e-3);
    NEAR(decode_cj(0xC9, 0x00), -55.0f, 1e-3);
    NEAR(decode_cj(0x00, 0x04), 0.015625f, 1e-6);
    uint8_t h, l;
    encode_cj(31.25f, &h, &l);
    NEAR(decode_cj(h, l), 31.25f, 1e-3);
    encode_cj(-10.5f, &h, &l);
    NEAR(decode_cj(h, l), -10.5f, 1e-3);
    CHECK(cr0(true, true) == (kCR0_1SHOT | kCR0_OC01 | kCR0_CJDIS | kCR0_50HZ));
    CHECK(fault_text(kSR_OPEN) != nullptr);
    CHECK(fault_text(0) == nullptr);
}

static void test_cold_junction() {
    // Top sensor y = 32.06 reads 30, bottom y = 108.30 reads 40.
    const float top = 30, bot = 40;
    const float c0 = core::cold_junction_at(0, top, bot);  // y = 28.265: just above top
    const float c7 = core::cold_junction_at(7, top, bot);  // y = 117.165: below bottom
    CHECK(c0 < 30.0f && c0 > 29.0f);
    CHECK(c7 > 40.0f && c7 < 41.5f);
    NEAR(core::cold_junction_at(3, 25, NAN), 25.0f, 1e-6);
    CHECK(std::isnan(core::cold_junction_at(3, NAN, NAN)));
}

static void test_choose_cj() {
    using core::CjSource;
    const uint64_t probe = 0xbf00001175544928ull;
    core::CjChoice c = core::choose_cj(3, core::kCjBoard, 30, 30, NAN);
    CHECK(c.src == CjSource::Board && c.ok);
    NEAR(c.c, 30.0f, 1e-6);
    c = core::choose_cj(3, core::kCjBoard, 30, NAN, 20);  // U8 missing: error, no guess
    CHECK(c.src == CjSource::Board && !c.ok);
    c = core::choose_cj(3, core::kCjInternal, NAN, NAN, NAN);
    CHECK(c.src == CjSource::Internal && c.ok && std::isnan(c.c));
    c = core::choose_cj(3, probe, 30, 30, 20);
    CHECK(c.src == CjSource::Probe && c.ok);
    NEAR(c.c, 20.0f, 1e-6);
    c = core::choose_cj(3, probe, 30, 30, NAN);  // probe unplugged: error, not U7/U8
    CHECK(c.src == CjSource::Probe && !c.ok);
}

int main() {
    std::printf("power manager\n");
    test_cold_start_respects_budget();
    test_one_start_at_a_time();
    test_turn_off_immediate();
    test_no_reading_all_off();
    test_overload_sheds_last();
    test_supply_sag();
    test_priority_order();
    std::printf("thermo\n");
    test_max31856_codec();
    test_cold_junction();
    test_choose_cj();
    if (g_fail) {
        std::printf("%d check(s) failed\n", g_fail);
        return EXIT_FAILURE;
    }
    std::printf("all passed\n");
    return EXIT_SUCCESS;
}
