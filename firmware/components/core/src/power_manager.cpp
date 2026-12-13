#include "power_manager.h"

namespace core {

namespace {
// Wrap-safe "a is at or after b".
inline bool after_eq(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) >= 0; }
inline float fmax2(float a, float b) { return a > b ? a : b; }
}  // namespace

PowerManager::PowerManager(const PowerConfig& cfg) : cfg_(cfg) {}

void PowerManager::request(int k, bool on, float priority) {
    if (k < 0 || k >= kN) return;
    Heater& h = st_[k];
    if (on && !h.requested) h.fresh = true;
    h.requested = on;
    h.priority = priority;
}

void PowerManager::set_learned(int k, float cold_w, float hot_w) {
    if (k < 0 || k >= kN) return;
    st_[k].cold_w = cold_w > 0 ? cold_w : 0;
    st_[k].hot_w = hot_w > 0 ? hot_w : 0;
}

float PowerManager::start_cost_w(int k) const {
    const Heater& h = st_[k];
    // Not learned yet: the rating times the surge factor (2 x 48 W = 96 W).
    float base = h.cold_w > 0 ? h.cold_w : cfg_.nominal_hot_w * cfg_.surge_factor;
    return fmax2(base, h.hot_w * cfg_.surge_factor);
}

float PowerManager::recent_max_w(uint32_t now_ms) const {
    float m = last_power_;
    bool any = false;
    for (int i = 0; i < ring_count_; ++i) {
        const Sample& s = ring_[(ring_head_ - 1 - i + kRing) % kRing];
        if (now_ms - s.t_ms > cfg_.recent_window_ms) break;
        m = any ? fmax2(m, s.w) : s.w;
        any = true;
    }
    return m;
}

bool PowerManager::reading_ok(uint32_t now_ms) const {
    return have_sample_ && now_ms - last_sample_ms_ <= cfg_.stale_ms;
}

void PowerManager::raise(PowerAlarm a, int heater) {
    alarms_[alarm_tail_ % kAlarmQ] = {a, heater};
    ++alarm_tail_;
    if (alarm_tail_ - alarm_head_ > kAlarmQ) alarm_head_ = alarm_tail_ - kAlarmQ;
}

PowerAlarm PowerManager::take_alarm(int* heater) {
    if (alarm_head_ == alarm_tail_) {
        if (heater) *heater = -1;
        return PowerAlarm::None;
    }
    const AlarmEntry e = alarms_[alarm_head_ % kAlarmQ];
    ++alarm_head_;
    if (heater) *heater = e.heater;
    return e.alarm;
}

void PowerManager::begin_change(int k, bool turn_on, uint32_t now_ms) {
    bool spoil = false;
    if (chg_.heater >= 0) {
        // A previous change is still being measured: neither can be learned from.
        chg_.spoiled = true;
        finish_change();
        spoil = true;
    }
    chg_ = Change();
    chg_.heater = k;
    chg_.turn_on = turn_on;
    chg_.t_ms = now_ms;
    chg_.before_w = last_power_;
    chg_.spoiled = spoil || !have_sample_;
    chg_.on_long = !turn_on && (now_ms - st_[k].on_since_ms >= cfg_.hot_after_ms);
}

void PowerManager::finish_change() {
    const int k = chg_.heater;
    chg_.heater = -1;
    if (k < 0 || chg_.spoiled || chg_.n == 0) return;
    Heater& h = st_[k];
    if (chg_.turn_on) {
        const float step = chg_.peak_w - chg_.before_w;
        if (step > 1.0f) {
            if (h.cold_w <= 0 || step > h.cold_w)
                h.cold_w = step;  // fast up
            else
                h.cold_w = fmax2(step, h.cold_w * 0.95f);  // slow down
        }
    } else {
        const float drop = chg_.before_w - chg_.sum_w / chg_.n;
        if (chg_.on_long && drop > 1.0f) h.hot_w = h.hot_w <= 0 ? drop : 0.8f * h.hot_w + 0.2f * drop;
    }
    if (h.hot_w > 0) h.cold_w = fmax2(h.cold_w, h.hot_w * cfg_.surge_factor);
    if (!h.warned_relay && h.cold_w > cfg_.relay_limit_w) {
        h.warned_relay = true;
        raise(PowerAlarm::OverRelay, k);
    }
}

void PowerManager::switch_on(int k, uint32_t now_ms) {
    Heater& h = st_[k];
    h.on = true;
    h.on_since_ms = now_ms;
    h.start_before_w = last_power_;
    last_on_ms_ = now_ms;
    any_on_yet_ = true;
    samples_since_on_ = 0;
    last_started_ = k;
    rr_next_ = (k + 1) % kN;
    begin_change(k, true, now_ms);
}

void PowerManager::switch_off(int k, uint32_t now_ms) {
    Heater& h = st_[k];
    if (!h.on) return;
    begin_change(k, false, now_ms);
    h.on = false;
    if (h.requested) {  // shed while still wanted: back into the queue
        h.fresh = true;
    }
}

int PowerManager::most_recent_on() const {
    int best = -1;
    for (int k = 0; k < kN; ++k)
        if (st_[k].on && (best < 0 || after_eq(st_[k].on_since_ms, st_[best].on_since_ms))) best = k;
    return best;
}

void PowerManager::shed(uint32_t now_ms, float power_w, PowerAlarm why) {
    const int k = most_recent_on();
    if (k < 0) return;
    // That heater drew at least this much: raise its cold estimate.
    const float step = power_w - st_[k].start_before_w;
    if (step > st_[k].cold_w) st_[k].cold_w = step;
    switch_off(k, now_ms);
    raise(why, k);
    blocked_until_ms_ = now_ms + cfg_.block_after_overload_ms;
    blocked_ = true;
    over_ = false;
}

void PowerManager::on_sample(uint32_t now_ms, float power_w, float bus_v) {
    ring_[ring_head_] = {now_ms, power_w};
    ring_head_ = (ring_head_ + 1) % kRing;
    if (ring_count_ < kRing) ++ring_count_;
    last_power_ = power_w;
    last_bus_v_ = bus_v;
    last_sample_ms_ = now_ms;
    have_sample_ = true;
    ++samples_since_on_;

    // Learning from the relay change in progress.
    if (chg_.heater >= 0) {
        const uint32_t dt = now_ms - chg_.t_ms;
        if (dt >= cfg_.bounce_ms) {
            if (chg_.turn_on) {
                chg_.peak_w = chg_.n == 0 ? power_w : fmax2(chg_.peak_w, power_w);
                ++chg_.n;
                if (dt >= cfg_.peak_window_ms) finish_change();
            } else {
                chg_.sum_w += power_w;
                ++chg_.n;
                if (dt >= cfg_.bounce_ms + 100) finish_change();
            }
        }
    }

    // Supply sagging right after a turn-on: the supply is current-limiting.
    if (any_on_yet_ && bus_v > 1.0f && bus_v < cfg_.min_bus_v &&
        now_ms - last_on_ms_ <= cfg_.peak_window_ms && last_started_ >= 0 &&
        st_[last_started_].on) {
        shed(now_ms, power_w, PowerAlarm::SupplySag);
        return;
    }

    // Overload.
    if (power_w > cfg_.supply_w) {
        shed(now_ms, power_w, PowerAlarm::Overload);
    } else if (power_w > cfg_.budget_w()) {
        if (!over_) {
            over_ = true;
            over_since_ms_ = now_ms;
        } else if (now_ms - over_since_ms_ >= cfg_.overload_ms) {
            shed(now_ms, power_w, PowerAlarm::Overload);
        }
    } else {
        over_ = false;
    }
}

bool PowerManager::ranks_before(int a, int b, uint32_t now_ms) const {
    const Heater& ha = st_[a];
    const Heater& hb = st_[b];
    const uint32_t wa = now_ms - ha.wait_since_ms, wb = now_ms - hb.wait_since_ms;
    const bool sa = wa >= cfg_.starve_ms, sb = wb >= cfg_.starve_ms;
    if (sa != sb) return sa;
    if (sa && sb && wa != wb) return wa > wb;
    if (ha.priority != hb.priority) return ha.priority > hb.priority;
    const int da = (a - rr_next_ + kN) % kN, db = (b - rr_next_ + kN) % kN;
    return da < db;
}

bool PowerManager::eligible(int k) const {
    return st_[k].requested && !st_[k].on && start_cost_w(k) <= cfg_.budget_w();
}

int PowerManager::pick_candidate(uint32_t now_ms) const {
    int best = -1;
    for (int k = 0; k < kN; ++k)
        if (eligible(k) && (best < 0 || ranks_before(k, best, now_ms))) best = k;
    return best;
}

int PowerManager::queue_position(int k) const {
    if (!waiting(k)) return 0;
    if (!eligible(k)) return 0;
    int pos = 1;
    for (int j = 0; j < kN; ++j)
        if (j != k && eligible(j) && ranks_before(j, k, last_step_ms_)) ++pos;
    return pos;
}

void PowerManager::all_off(uint32_t now_ms) {
    for (int k = 0; k < kN; ++k) {
        st_[k].requested = false;
        switch_off(k, now_ms);
    }
}

void PowerManager::step(uint32_t now_ms) {
    last_step_ms_ = now_ms;

    for (int k = 0; k < kN; ++k) {
        Heater& h = st_[k];
        if (h.fresh) {
            h.fresh = false;
            h.wait_since_ms = now_ms;
        }
    }

    // No trustworthy power reading: nothing may be on.
    if (!reading_ok(now_ms)) {
        bool any = false;
        for (int k = 0; k < kN; ++k) {
            if (st_[k].on) {
                switch_off(k, now_ms);
                any = true;
            }
        }
        if (any || !no_reading_raised_) {
            if (have_sample_ || any) raise(PowerAlarm::NoReading, -1);
            no_reading_raised_ = true;
        }
        return;
    }
    no_reading_raised_ = false;

    // Turning off is never delayed.
    for (int k = 0; k < kN; ++k)
        if (st_[k].on && !st_[k].requested) switch_off(k, now_ms);

    // Heaters that can never start.
    for (int k = 0; k < kN; ++k) {
        Heater& h = st_[k];
        if (h.requested && !h.warned_fit && start_cost_w(k) > cfg_.budget_w()) {
            h.warned_fit = true;
            raise(PowerAlarm::NeverFits, k);
        }
    }

    // Turning on: one at a time.
    if (blocked_) {
        if (!after_eq(now_ms, blocked_until_ms_)) return;
        blocked_ = false;
    }
    if (any_on_yet_) {
        if (now_ms - last_on_ms_ < cfg_.start_interval_ms) return;
        if (samples_since_on_ < cfg_.settle_samples) return;
    }
    if (chg_.heater >= 0 && chg_.turn_on) return;  // still measuring the last surge

    const int k = pick_candidate(now_ms);
    if (k < 0) return;
    if (recent_max_w(now_ms) + start_cost_w(k) <= cfg_.budget_w()) switch_on(k, now_ms);
}

}  // namespace core
