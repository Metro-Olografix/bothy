// GPS: fix status and "share my position" over LXMF. No map tiles yet (a 1-bit tile renderer is future work).
#include <cmath>
#include <cstdio>

#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

std::string coord(double v, char pos, char neg) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%.5f %c", std::fabs(v), v >= 0 ? pos : neg);
    return buf;
}

class Gps final : public PagedApp {
public:
    const char* id() const override { return "gps"; }
    const char* name() const override { return "GPS"; }
    const char* icon() const override { return LV_SYMBOL_GPS; }
    char shortcut() const override { return 'g'; }

    void onChange(const Change& c) override {
        if (isOpen() && (c.what == Change::Status || c.what == Change::Settings)) invalidate();
    }
    bool onAction() override {
        share();
        return true;
    }

protected:
    void build(lv_obj_t* root, const Page&) override {
        Model& m = shell::model();
        const Status& st = m.status;
        lv_obj_t* pg = w::page(root);
        w::header(pg, "GPS");
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_row(body_, 4, 0);

        if (!m.settings.gnss_power) {
            w::label(body_, "GNSS is off.", theme::kFontTitle);
            w::label(body_, "The receiver's power rail is off, so it uses no battery and reports nothing.",
                     theme::kFontSmall);
            w::button(w::buttonRow(body_), "Turn on", [] {
                shell::model().settings.gnss_power = true;
                shell::settingsChanged();
            }, true);
            return;
        }

        switch (st.gnss) {
            case GnssState::Off:
            case GnssState::Searching:
                w::label(body_, "Searching...", theme::kFontTitle);
                w::label(body_, std::to_string(st.sats_seen) + " satellites in view, " + std::to_string(st.sats_used) +
                                    " used. A first fix outdoors can take a minute.",
                         theme::kFontSmall);
                break;
            case GnssState::Fix: {
                w::label(body_, coord(st.lat, 'N', 'S'), theme::kFontTitle);
                w::label(body_, coord(st.lon, 'E', 'W'), theme::kFontTitle);
                char info[96];
                std::snprintf(info, sizeof info, "alt %.0f m · +/-%.0f m · %u sats", double(st.alt_m),
                              double(st.hacc_m), unsigned(st.sats_used));
                w::label(body_, info, theme::kFontSmall);
                lv_obj_t* r = w::buttonRow(body_);
                w::button(r, LV_SYMBOL_UPLOAD " Share position", [this] { share(); }, true);
                break;
            }
        }
        w::button(w::buttonRow(body_), "Turn GNSS off", [] {
            shell::model().settings.gnss_power = false;
            shell::settingsChanged();
        });
    }

private:
    void share() {
        const Model& m = shell::model();
        if (m.status.gnss != GnssState::Fix) {
            shell::toast("No position yet", "Wait for a GNSS fix");
            return;
        }
        char msg[128];
        std::snprintf(msg, sizeof msg, "My position: %s, %s (+/-%.0f m) geo:%.5f,%.5f",
                      coord(m.status.lat, 'N', 'S').c_str(), coord(m.status.lon, 'E', 'W').c_str(),
                      double(m.status.hacc_m), m.status.lat, m.status.lon);
        const std::string text = msg;
        std::vector<std::pair<std::string, w::Fn>> opts;
        for (const auto& c : m.conversations) {
            if (c.kind != Kind::Lxmf) continue;  // position stays on the mesh: no SMS, no gateway
            const uint32_t id = c.id;
            opts.push_back({c.title, [id, text] {
                                shell::backend().sendMessage(id, text);
                                shell::toast("Position sent", "Over LXMF");
                            }});
        }
        if (opts.empty()) {
            shell::toast("Nobody to share with", "Start an LXMF conversation first");
            return;
        }
        w::choose("Share position with", opts);
    }
};

}  // namespace

App* makeGps() { return new Gps(); }

}  // namespace bothy::ui::apps
