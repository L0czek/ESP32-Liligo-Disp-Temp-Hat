// Power manager: decides which heater relays may be on, so the shared 500 W supply is
// never overloaded. Pure logic, no ESP-IDF dependency: tested on the host.
// Design: firmware/README.md, "Power manager (500 W supply)".
#pragma once

#include <cstdint>

namespace core {

struct PowerConfig {
    float supply_w = 500.0f;        // supply rating
    float usable_fraction = 0.90f;  // budget = supply * fraction - reserve
    float reserve_w = 10.0f;        // T-Relay + hat, drawn before the shunt
    float nominal_hot_w = 48.0f;    // heater rating (ZD-937 ceramic, 24 V 48 W)
    float surge_factor = 2.0f;      // cold peak / hot power
    float relay_limit_w = 240.0f;   // HRS4H: 10 A per contact at 24 V
    float min_bus_v = 22.0f;        // supply sagging below this while a relay closes
    uint32_t start_interval_ms = 2000;
    uint32_t settle_samples = 3;      // fresh INA226 readings required after a turn-on
    uint32_t bounce_ms = 20;          // ignore readings this soon after a relay change
    uint32_t peak_window_ms = 1000;   // a turn-on's peak is searched in this window
    uint32_t recent_window_ms = 100;  // budget check uses the max over this window
    uint32_t overload_ms = 500;       // over budget for this long -> shed
    uint32_t block_after_overload_ms = 10000;
    uint32_t hot_after_ms = 60000;   // on this long before a turn-off gives P_hot
    uint32_t stale_ms = 1000;        // no reading for this long -> all off
    uint32_t starve_ms = 60000;      // waited this long -> goes first

    float budget_w() const { return supply_w * usable_fraction - reserve_w; }
};

enum class PowerAlarm : uint8_t {
    None = 0,
    Overload,      // measured power over budget / supply: last started heater shed
    SupplySag,     // bus voltage dropped below min_bus_v after a turn-on
    NoReading,     // INA226 readings stale: all heaters off
    OverRelay,     // a heater's cold peak exceeds the relay rating
    NeverFits,     // a heater's cold peak alone exceeds the budget
};

class PowerManager {
public:
    static constexpr int kN = 8;

    explicit PowerManager(const PowerConfig& cfg = PowerConfig());

    const PowerConfig& config() const { return cfg_; }
    void set_config(const PowerConfig& cfg) { cfg_ = cfg; }

    // Control layer: heater k wants to be on (or not). priority: larger = more urgent
    // (e.g. setpoint - temperature).
    void request(int k, bool on, float priority = 0.0f);

    // Every INA226 reading. power_w = heater power through the shunt, bus_v after it.
    void on_sample(uint32_t now_ms, float power_w, float bus_v);

    // Run the scheduler. Call at >= 10 Hz. Afterwards relay_on() gives the outputs.
    void step(uint32_t now_ms);

    // Immediately switch everything off and forget pending starts (STOP, safety trip).
    void all_off(uint32_t now_ms);

    bool relay_on(int k) const { return st_[k].on; }
    bool waiting(int k) const { return st_[k].requested && !st_[k].on; }
    int queue_position(int k) const;  // 1 = next to start, 0 = not waiting

    float cold_w(int k) const { return st_[k].cold_w; }  // 0 = not learned
    float hot_w(int k) const { return st_[k].hot_w; }    // 0 = not learned
    float start_cost_w(int k) const;  // what the budget check charges for heater k
    void set_learned(int k, float cold_w, float hot_w);

    float last_power_w() const { return last_power_; }
    float last_bus_v() const { return last_bus_v_; }
    float recent_max_w(uint32_t now_ms) const;
    bool reading_ok(uint32_t now_ms) const;

    // Oldest untaken alarm (queue of 8) and the heater it concerns (-1 = global).
    PowerAlarm take_alarm(int* heater = nullptr);

private:
    struct Heater {
        bool requested = false;
        bool fresh = false;  // newly requested: wait time starts at the next step()
        bool on = false;
        float priority = 0.0f;
        uint32_t wait_since_ms = 0;
        uint32_t on_since_ms = 0;
        float start_before_w = 0.0f;
        float cold_w = 0.0f;
        float hot_w = 0.0f;
        bool warned_relay = false;
        bool warned_fit = false;
    };
    // Measurement of one relay change in progress.
    struct Change {
        int heater = -1;
        bool turn_on = false;
        uint32_t t_ms = 0;
        float before_w = 0.0f;
        float peak_w = 0.0f;   // turn-on: max reading after bounce
        float sum_w = 0.0f;    // turn-off: sum of readings after bounce
        int n = 0;
        bool spoiled = false;  // another relay changed during the window
        bool on_long = false;  // turn-off after >= hot_after_ms
    };
    struct Sample {
        uint32_t t_ms;
        float w;
    };
    struct AlarmEntry {
        PowerAlarm alarm;
        int heater;
    };

    void switch_on(int k, uint32_t now_ms);
    void switch_off(int k, uint32_t now_ms);
    void begin_change(int k, bool turn_on, uint32_t now_ms);
    void finish_change();
    void shed(uint32_t now_ms, float power_w, PowerAlarm why);
    void raise(PowerAlarm a, int heater);
    int most_recent_on() const;
    bool eligible(int k) const;
    bool ranks_before(int a, int b, uint32_t now_ms) const;
    int pick_candidate(uint32_t now_ms) const;

    PowerConfig cfg_;
    Heater st_[kN];
    Change chg_;
    static constexpr int kRing = 64;
    Sample ring_[kRing] = {};
    int ring_head_ = 0;
    int ring_count_ = 0;
    float last_power_ = 0.0f;
    float last_bus_v_ = 0.0f;
    uint32_t last_sample_ms_ = 0;
    bool have_sample_ = false;
    uint32_t last_on_ms_ = 0;
    bool any_on_yet_ = false;
    uint32_t samples_since_on_ = 0;
    int last_started_ = -1;
    uint32_t over_since_ms_ = 0;
    bool over_ = false;
    uint32_t blocked_until_ms_ = 0;
    bool blocked_ = false;
    bool no_reading_raised_ = false;
    uint32_t last_step_ms_ = 0;
    int rr_next_ = 0;
    static constexpr uint32_t kAlarmQ = 8;
    AlarmEntry alarms_[kAlarmQ] = {};
    uint32_t alarm_head_ = 0;
    uint32_t alarm_tail_ = 0;
};

}  // namespace core
