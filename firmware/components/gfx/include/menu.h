// Panel settings menu, built from the settings table (core/setting_table.h): groups ->
// (channels ->) settings, with a number editor, a choice list, a character picker for the
// Wi-Fi password, and two actions. Pure logic and drawing: the app supplies a MenuHost
// that takes the state lock and stores changes; the host tests supply a fake one.
#pragma once

#include <cstddef>
#include <functional>

#include "alarm_list.h"
#include "framebuffer.h"
#include "input.h"
#include "setting_table.h"

namespace gfx {

struct MenuHost {
    virtual void read(const std::function<void(const core::Env&)>& f) = 0;
    virtual core::Result change(const std::function<core::Result(core::Env&)>& f) = 0;
    virtual void reset_learned() = 0;
    virtual bool calibrate_current(float meter_a, char* msg, size_t n) = 0;
    // Whether "Service mode" may be entered now; if not, the reason for the bottom line.
    virtual bool can_enter_service(char* msg, size_t n) = 0;
    // Unacknowledged alarms, newest first (the app's alarm list).
    virtual int alarms(core::AlarmEntry* out, int max) = 0;
    virtual void ack_all_alarms() = 0;
    virtual ~MenuHost() = default;
};

// Alarm: an alarm was picked from the Alarms list; the app shows its popup (alarm_id())
// over the menu, which stays open.
enum class MenuExit { None, Closed, Service, Alarm };

class Menu {
public:
    explicit Menu(MenuHost& h) : h_(h) {}
    // Opens where the user is; BACK at the level it opened at closes it again, so the app
    // is back on the screen it came from.
    void open();                  // top level (hotplate, STOP)
    void open_channels(int ch);   // Channels, ch highlighted (heater list)
    void open_channel(int ch);    // that channel's settings (a heater's screen)
    bool active() const { return active_; }
    // Closed: BACK at the top level. Service: "Service mode" chosen (the app asks first).
    MenuExit event(Ev ev, int detents);
    void draw(Framebuffer& fb, bool blink);
    // Refusal or note from the last action; cleared by the next event.
    const char* message() const { return msg_; }
    uint32_t alarm_id() const { return alarm_id_; }

private:
    enum class Level : uint8_t { Top, Channels, Settings, Alarms };
    enum class Edit : uint8_t { None, Number, Choice, Text, Calibrate, ConfirmReset };
    enum class LineKind : uint8_t { Group, Channel, Setting, Calibrate, Reset, Service, Alarms, Alarm, AckAll };
    struct Line {
        LineKind kind;
        int index;  // group, channel, or ref index (core::ref_at)
    };
    static constexpr int kMaxLines = 16;
    static constexpr int kRows = 7;

    int lines(Line* out) const;
    MenuExit activate(const Line& l);
    void edit_event(Ev ev, int detents);
    void store(const core::Result& r);
    void title(Framebuffer& fb, const char* t) const;
    void line_value(const Line& l, const core::Env& e, char* buf, size_t n) const;

    MenuHost& h_;
    bool active_ = false;
    Level level_ = Level::Top;
    Level root_ = Level::Top;  // the level it was opened at
    int group_ = 0;  // Settings level: group index (0 = Channels, then ch_)
    int ch_ = 0;
    int sel_ = 0, top_ = 0;
    int choice_top_ = 0;  // the choice list's own scroll position
    Edit edit_ = Edit::None;
    core::Ref ref_{0, -1};
    float num_ = 0;
    int choice_ = 0;
    char text_[64] = "";
    int pick_ = 0;
    char msg_[48] = "";
    uint32_t alarm_id_ = 0;
    int alarm_count() const;
};

}  // namespace gfx
