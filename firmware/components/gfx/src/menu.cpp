#include "menu.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include "screens.h"

namespace gfx {
namespace {

const char* const kGroups[] = {"Channels", "Sensors", "Power", "Safety", "Network", "Display"};
constexpr int kGroupCount = 6;
constexpr int kTopLines = kGroupCount + 3;  // "Heater list", "Diagnostics", groups, "Service mode"
constexpr int kFirstGroupLine = 2;
constexpr char kChars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&*+-=?@_. ";  // space last: network names have them
constexpr int kCharCount = sizeof(kChars) - 1;
constexpr int kRowH = 8;
constexpr int kValueRight = 123;  // scroll bar to the right of it
constexpr int kHelpWidth = 20;     // description lines: 120 px, the scroll bar beside them
constexpr int kHelpLines = 24;

int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void number_text(const core::Info& in, float v, char* buf, size_t n) {
    if (in.zero_text && v == 0)
        std::snprintf(buf, n, "%s", in.zero_text);
    else
        std::snprintf(buf, n, "%.*f%s", in.decimals, v, in.unit);
}

// Label left, value right; the value is cut so the two never overlap.
void row(Framebuffer& fb, int y, const char* label, const char* value) {
    fb.text(1, y, label);
    const int room = (kValueRight - Framebuffer::text_width(label) - 6) / 6;
    char v[24];  // cut to fit: a copy, not snprintf (which warns about the truncation)
    size_t k = 0;
    for (; value[k] && k + 1 < sizeof v; ++k) v[k] = value[k];
    v[k] = 0;
    if (room >= 0 && static_cast<int>(std::strlen(v)) > room) v[room] = 0;
    fb.text(kValueRight - Framebuffer::text_width(v), y, v);
}

}  // namespace

void Menu::open() {
    active_ = true;
    level_ = root_ = Level::Top;
    edit_ = Edit::None;
    sel_ = top_ = 0;
    msg_[0] = 0;
}

void Menu::open_channels(int ch) {
    open();
    level_ = root_ = Level::Channels;
    ch_ = sel_ = clamp(ch, 0, core::kN - 1);
}

void Menu::open_channel(int ch) {
    open();
    level_ = root_ = Level::Settings;
    group_ = 0;
    ch_ = clamp(ch, 0, core::kN - 1);
}

int Menu::lines(Line* out) const {
    int n = 0;
    if (level_ == Level::Top) {
        out[n++] = {LineKind::Heaters, 0};  // the screens first, in the web page's tab order
        out[n++] = {LineKind::Diagnostics, 0};
        for (int g = 0; g < kGroupCount; ++g) out[n++] = {LineKind::Group, g};
        out[n++] = {LineKind::Service, 0};
        return n;
    }
    if (level_ == Level::Channels) {
        for (int c = 0; c < core::kN; ++c) out[n++] = {LineKind::Channel, c};
        return n;
    }
    char want[24], g[24];
    if (group_ == 0)
        std::snprintf(want, sizeof want, "Channels/TC%d", ch_);
    else
        std::snprintf(want, sizeof want, "%s", kGroups[group_]);
    for (int i = 0; i < core::ref_count() && n < kMaxLines - 1; ++i) {
        core::group_of(core::ref_at(i), g, sizeof g);
        if (!std::strcmp(g, want)) out[n++] = {LineKind::Setting, i};
    }
    if (!std::strcmp(want, "Sensors")) out[n++] = {LineKind::Calibrate, 0};
    if (!std::strcmp(want, "Power")) out[n++] = {LineKind::Reset, 0};
    return n;
}

MenuExit Menu::event(Ev ev, int detents) {
    if (!active_ || ev == Ev::None || ev == Ev::BackLong) return MenuExit::None;
    // A setting's description: the knob scrolls, any key closes it.
    if (edit_ == Edit::Help) {
        if (ev == Ev::Rotate) {
            char lines[kHelpLines][22];
            const int n = wrap(core::info(ref_).help, kHelpWidth, lines, kHelpLines);
            help_top_ = clamp(help_top_ + detents, 0, std::max(0, n - kRows));
        } else {
            edit_ = Edit::None;
        }
        return MenuExit::None;
    }
    if (ev == Ev::PushLong) {  // push held on a setting line: what it does
        if (edit_ != Edit::None) return MenuExit::None;
        Line l[kMaxLines];
        lines(l);
        if (l[sel_].kind != LineKind::Setting) return MenuExit::None;
        ref_ = core::ref_at(l[sel_].index);
        if (!core::info(ref_).help) return MenuExit::None;
        edit_ = Edit::Help;
        help_top_ = 0;
        msg_[0] = 0;
        return MenuExit::None;
    }
    msg_[0] = 0;
    if (edit_ != Edit::None) {
        edit_event(ev, detents);
        return MenuExit::None;
    }
    Line l[kMaxLines];
    const int n = lines(l);
    switch (ev) {
        case Ev::Rotate:
            sel_ = clamp(sel_ + detents, 0, n - 1);
            break;
        case Ev::Push:
        case Ev::Confirm:
            return activate(l[sel_]);
        case Ev::Back:
            if (level_ == root_) {
                active_ = false;
                return MenuExit::Closed;
            }
            if (level_ == Level::Settings && group_ == 0) {
                level_ = Level::Channels;
                sel_ = ch_;
            } else {
                sel_ = kFirstGroupLine + (level_ == Level::Settings ? group_ : 0);
                level_ = Level::Top;
            }
            top_ = 0;
            break;
        default:
            break;
    }
    return MenuExit::None;
}

MenuExit Menu::activate(const Line& l) {
    switch (l.kind) {
        case LineKind::Group:
            if (l.index == 0) {
                level_ = Level::Channels;
                sel_ = ch_;
            } else {
                level_ = Level::Settings;
                group_ = l.index;
                sel_ = 0;
            }
            top_ = 0;
            break;
        case LineKind::Channel:
            level_ = Level::Settings;
            group_ = 0;
            ch_ = l.index;
            sel_ = top_ = 0;
            break;
        case LineKind::Diagnostics:
            active_ = false;
            return MenuExit::Diagnostics;
        case LineKind::Heaters:
            active_ = false;
            return MenuExit::Heaters;
        case LineKind::Service:
            if (!h_.can_enter_service(msg_, sizeof msg_)) break;
            active_ = false;
            return MenuExit::Service;
        case LineKind::Calibrate:
            edit_ = Edit::Calibrate;
            num_ = 1.0f;
            break;
        case LineKind::Reset:
            edit_ = Edit::ConfirmReset;
            break;
        case LineKind::Setting: {
            ref_ = core::ref_at(l.index);
            const core::Info in = core::info(ref_);
            switch (in.kind) {
                case core::Kind::Number:
                    h_.read([&](const core::Env& e) { num_ = core::get_number(ref_, e); });
                    edit_ = Edit::Number;
                    break;
                case core::Kind::Choice:
                    h_.read([&](const core::Env& e) { choice_ = core::choice_index(ref_, e); });
                    if (choice_ < 0) choice_ = 0;
                    choice_top_ = 0;  // from the top; draw scrolls only if the choice is below
                    edit_ = Edit::Choice;
                    break;
                case core::Kind::Toggle: {
                    const core::Ref r = ref_;
                    store(h_.change([r](core::Env& e) {
                        return core::set_choice(r, e, core::choice_index(r, e) ? 0 : 1);
                    }));
                    break;
                }
                case core::Kind::Text:
                    text_[0] = 0;
                    pick_ = 0;
                    edit_ = Edit::Text;
                    break;
                case core::Kind::Info:
                    break;
            }
            break;
        }
    }
    return MenuExit::None;
}

void Menu::store(const core::Result& r) {
    if (!r.ok || r.reboot) std::snprintf(msg_, sizeof msg_, "%s", r.msg);
}

void Menu::edit_event(Ev ev, int detents) {
    const bool accept = ev == Ev::Push || ev == Ev::Confirm;
    const core::Ref r = ref_;
    switch (edit_) {
        case Edit::Number:
        case Edit::Calibrate:
            if (ev == Ev::Rotate) {
                core::Info in = core::info(ref_);
                if (edit_ == Edit::Calibrate) {
                    in.min = 0;
                    in.max = 50;
                    in.step = 0.01f;
                    in.decimals = 2;
                }
                const float step = in.step * (std::abs(detents) >= 3 ? 10.0f : 1.0f);
                const float scale = std::pow(10.0f, in.decimals);
                const float v = std::round((num_ + detents * step) * scale) / scale;
                num_ = v < in.min ? in.min : v > in.max ? in.max : v;
            } else if (accept) {
                const Edit was = edit_;
                edit_ = Edit::None;
                const float v = num_;
                if (was == Edit::Calibrate)
                    h_.calibrate_current(v, msg_, sizeof msg_);
                else
                    store(h_.change([r, v](core::Env& e) { return core::set_number(r, e, v); }));
            } else if (ev == Ev::Back) {
                edit_ = Edit::None;
            }
            break;
        case Edit::Choice: {
            if (ev == Ev::Rotate) {
                int n = 0;
                h_.read([&](const core::Env& e) { n = core::choice_count(ref_, e); });
                choice_ = clamp(choice_ + detents, 0, n - 1);
            } else if (accept) {
                edit_ = Edit::None;
                const int i = choice_;
                store(h_.change([r, i](core::Env& e) { return core::set_choice(r, e, i); }));
            } else if (ev == Ev::Back) {
                edit_ = Edit::None;
            }
            break;
        }
        case Edit::Text: {
            const size_t len = std::strlen(text_);
            if (ev == Ev::Rotate) {
                pick_ = ((pick_ + detents) % kCharCount + kCharCount) % kCharCount;
            } else if (ev == Ev::Push) {
                if (len + 1 < sizeof text_) {
                    text_[len] = kChars[pick_];
                    text_[len + 1] = 0;
                }
            } else if (ev == Ev::Confirm) {
                edit_ = Edit::None;
                // Nothing typed: the editor was only showing the current value. Keep it;
                // clearing a text setting is done from the web page or the console.
                if (!len) {
                    std::snprintf(msg_, sizeof msg_, "unchanged");
                    break;
                }
                const char* t = text_;
                store(h_.change([r, t](core::Env& e) { return core::set_text(r, e, t); }));
            } else if (ev == Ev::Back) {
                if (len)
                    text_[len - 1] = 0;
                else
                    edit_ = Edit::None;
            }
            break;
        }
        case Edit::Help:  // handled in event()
            break;
        case Edit::ConfirmReset:
            if (ev == Ev::Confirm) {
                h_.reset_learned();
                std::snprintf(msg_, sizeof msg_, "learned powers cleared");
                edit_ = Edit::None;
            } else if (ev == Ev::Back) {
                edit_ = Edit::None;
            }
            break;
        case Edit::None:
            break;
    }
}

// ------------------------------------------------------------------ drawing
void Menu::title(Framebuffer& fb, const char* t) const {
    fb.fill(0, 0, Framebuffer::kW, kRowH - 1);
    fb.text(1, 0, t, font_small, false);
}

void Menu::line_value(const Line& l, const core::Env& e, char* buf, size_t n) const {
    buf[0] = 0;
    if (l.kind == LineKind::Channel) {
        const core::ChannelCfg& c = e.cfg->ch[l.index];
        std::snprintf(buf, n, "%s", c.enabled ? "fitted" : "-");
    } else if (l.kind == LineKind::Setting) {
        core::format(core::ref_at(l.index), e, buf, n);
    } else if (l.kind == LineKind::Group || l.kind == LineKind::Calibrate || l.kind == LineKind::Reset) {
        std::snprintf(buf, n, ">");
    }
}

void Menu::draw(Framebuffer& fb, bool blink) {
    fb.clear();
    if (edit_ == Edit::ConfirmReset) {
        draw_dialog(fb, "RESET LEARNED", "Forget the heater", "powers learned?", "CON=yes  BACK=no");
        return;
    }
    if (edit_ == Edit::Help) {
        title(fb, core::info(ref_).label);
        char lines[kHelpLines][22];
        const int n = wrap(core::info(ref_).help, kHelpWidth, lines, kHelpLines);
        for (int i = 0; i < kRows && help_top_ + i < n; ++i) fb.text(0, kRowH * (i + 1), lines[help_top_ + i]);
        if (n > kRows) {
            const int track = Framebuffer::kH - kRowH;
            const int h = track * kRows / n, y = kRowH + track * help_top_ / n;
            fb.vline(Framebuffer::kW - 2, y, h);
            fb.vline(Framebuffer::kW - 1, y, h);
        }
        return;
    }
    if (edit_ == Edit::Text) {
        // Nothing typed yet: the current value, whole (the list line cuts it), so the panel
        // can still show a long Wi-Fi password. Up to 63 characters on three lines.
        char t[32], shown[72];
        if (text_[0]) {
            std::snprintf(t, sizeof t, "%s: new", core::info(ref_).label);
            std::snprintf(shown, sizeof shown, "%s%c", text_, blink ? '_' : ' ');
        } else {
            std::snprintf(t, sizeof t, "%s: now", core::info(ref_).label);
            h_.read([&](const core::Env& e) { core::format(ref_, e, shown, sizeof shown); });
        }
        title(fb, t);
        const size_t len = std::strlen(shown);
        for (int line = 0; line < 3 && static_cast<size_t>(line * 21) < len; ++line) {
            char part[22] = {};
            std::memcpy(part, shown + line * 21, std::min<size_t>(21, len - line * 21));
            fb.text(0, 9 + line * 8, part);
        }
        // Character strip, the picked one in the middle, inverted.
        for (int k = -9; k <= 9; ++k) {
            const char c[2] = {kChars[((pick_ + k) % kCharCount + kCharCount) % kCharCount], 0};
            fb.text(61 + k * 6, 36, c);
        }
        fb.invert(60, 35, 7, 9);
        fb.text(1, 47, "push add  BACK del");
        fb.text(1, 56, "CON save");
        return;
    }
    if (edit_ == Edit::Choice) {
        title(fb, core::info(ref_).label);
        h_.read([&](const core::Env& e) {
            const int n = core::choice_count(ref_, e);
            if (choice_ < choice_top_) choice_top_ = choice_;
            if (choice_ >= choice_top_ + kRows) choice_top_ = choice_ - kRows + 1;
            char c[40];
            for (int i = choice_top_; i < n && i < choice_top_ + kRows; ++i) {
                const int y = kRowH * (1 + i - choice_top_);
                core::choice_text(ref_, e, i, c, sizeof c);
                fb.text(1, y, c);
                if (i == choice_) fb.invert(0, y - 1, kValueRight + 2, kRowH);
            }
        });
        return;
    }
    Line l[kMaxLines];
    const int n = lines(l);
    char t[40];
    if (level_ == Level::Top)
        std::snprintf(t, sizeof t, "SETTINGS");
    else if (level_ == Level::Channels)
        std::snprintf(t, sizeof t, "Channels");
    else if (group_ == 0)
        std::snprintf(t, sizeof t, "Channels > TC%d (K%d)", ch_, ch_ + 1);
    else
        std::snprintf(t, sizeof t, "%s", kGroups[group_]);
    title(fb, t);
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + kRows) top_ = sel_ - kRows + 1;
    h_.read([&](const core::Env& e) {
        for (int i = top_; i < n && i < top_ + kRows; ++i) {
            const int y = kRowH * (1 + i - top_);
            char label[32], value[72];
            const Line& li = l[i];
            switch (li.kind) {
                case LineKind::Group: std::snprintf(label, sizeof label, "%s", kGroups[li.index]); break;
                case LineKind::Channel: std::snprintf(label, sizeof label, "TC%d (K%d)", li.index, li.index + 1); break;
                case LineKind::Setting: std::snprintf(label, sizeof label, "%s", core::info(core::ref_at(li.index)).label); break;
                case LineKind::Calibrate: std::snprintf(label, sizeof label, "Calibrate I"); break;
                case LineKind::Reset: std::snprintf(label, sizeof label, "Reset learned"); break;
                case LineKind::Diagnostics: std::snprintf(label, sizeof label, "Diagnostics"); break;
                case LineKind::Heaters: std::snprintf(label, sizeof label, "Heater list"); break;
                case LineKind::Service: std::snprintf(label, sizeof label, "Service mode"); break;
            }
            line_value(li, e, value, sizeof value);
            const bool editing = i == sel_ && (edit_ == Edit::Number || edit_ == Edit::Calibrate);
            if (editing) {
                if (edit_ == Edit::Calibrate) {
                    std::snprintf(value, sizeof value, "%.2fA", num_);
                } else {
                    number_text(core::info(ref_), num_, value, sizeof value);
                }
            }
            row(fb, y, label, value);
            if (editing) {
                const int w = Framebuffer::text_width(value);
                fb.invert(kValueRight - w - 1, y - 1, w + 2, kRowH);
            } else if (i == sel_) {
                fb.invert(0, y - 1, kValueRight + 2, kRowH);
            }
        }
    });
    // Scroll bar.
    if (n > kRows) {
        const int track = Framebuffer::kH - kRowH;
        const int h = track * kRows / n, y = kRowH + track * top_ / n;
        fb.vline(Framebuffer::kW - 2, y, h);
        fb.vline(Framebuffer::kW - 1, y, h);
    }
    if (msg_[0]) {
        fb.fill(0, Framebuffer::kH - kRowH - 1, Framebuffer::kW, kRowH + 1, false);
        fb.fill(0, Framebuffer::kH - kRowH, Framebuffer::kW, kRowH);
        fb.text(1, Framebuffer::kH - kRowH, msg_, font_small, false);
    }
}

}  // namespace gfx
