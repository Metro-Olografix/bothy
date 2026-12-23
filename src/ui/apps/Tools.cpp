// Tools (D45): is it working and through what, a LoRa range test, and what happened on the network. For a look while
// walking: few words, large type. What Mesh and Settings already show or do is not repeated here; a problem opens the
// Settings page where it is put right.
#include <algorithm>
#include <cstdio>

#include "../Health.h"
#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kStatus, kMore, kRange, kPick, kEvents };

constexpr uint32_t kLookMs = 10000;  // ages move without a Change; the panel refreshes only if a pixel changed
constexpr size_t kEventsShown = 40;

class Tools final : public PagedApp {
public:
    const char* id() const override { return "tools"; }
    const char* name() const override { return "Tools"; }
    const char* icon() const override { return LV_SYMBOL_GPS; }
    char shortcut() const override { return 't'; }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int k = top().kind;
        const bool status = c.what == Change::Status || c.what == Change::Settings;
        if ((k == kStatus && status) || (k == kEvents && c.what == Change::Events) ||
            (k == kRange && (status || c.what == Change::Range)))
            invalidate();
    }
    void tick(uint32_t now) override {
        const int k = top().kind;
        if ((k == kStatus || k == kMore || k == kEvents) && now - looked_ >= kLookMs) {
            looked_ = now;
            invalidate();
        }
        PagedApp::tick(now);
    }
    bool onAction() override {
        if (top().kind != kRange) return false;
        startStop();
        return true;
    }
    // Leaving the page ends the test. The lock screen does not: the device locks itself while its owner walks.
    bool onBack() override {
        if (top().kind == kRange) endRange();
        return PagedApp::onBack();
    }
    void onStop() override {
        endRange();
        PagedApp::onStop();
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kStatus: buildStatus(pg); break;
            case kMore: buildMore(pg); break;
            case kRange: buildRange(pg); break;
            case kPick: buildPick(pg); break;
            case kEvents: buildEvents(pg); break;
        }
    }

private:
    static void endRange() {  // and the position is off again for the next one
        shell::backend().rangeStop();
        shell::backend().rangePosition(false);
    }
    static void open(health::Go go) {
        using P = shell::SettingsPage;
        switch (go) {
            case health::Go::None: break;
            case health::Go::Interfaces: shell::openSettings(P::Interfaces); break;
            case health::Go::Wifi: shell::openSettings(P::Wifi); break;
            case health::Go::Lte: shell::openSettings(P::Lte); break;
            case health::Go::Hub: shell::openSettings(P::Hub); break;
            case health::Go::Privacy: shell::openSettings(P::Privacy); break;
        }
    }

    void buildStatus(lv_obj_t* pg) {
        const health::Report r = health::check(shell::model(), shell::now() > 0);
        w::header(pg, r.headline, "More", [this] { push(kMore); });
        body_ = w::scrollBody(pg);
        w::label(body_, r.through, r.problems.empty() ? theme::kFontTitle : theme::kFontBody);
        for (const auto& p : r.problems) {
            w::Fn fn;
            if (p.go != health::Go::None) fn = [go = p.go] { open(go); };
            w::row(body_, LV_SYMBOL_WARNING " " + p.what, p.fix, fn ? LV_SYMBOL_RIGHT : "", fn);
        }
        for (const auto& l : r.lines) w::infoRow(body_, l.first, l.second);
        lv_obj_t* b = w::buttonRow(pg);  // outside the body: always in reach
        w::button(b, "Range test", [this] { push(kRange); });
        w::button(b, "Events", [this] { push(kEvents); });
    }

    // Only what no other page shows.
    void buildMore(lv_obj_t* pg) {
        const Diag& d = shell::model().diag;
        w::header(pg, "More");
        body_ = w::scrollBody(pg);
        auto ago = [](uint32_t s) { return s == kNever ? std::string("never") : s < 60 ? std::string("just now") : health::since(s) + " ago"; };
        auto span = [](uint32_t s) { return s < 60 ? std::string("under 1 min") : health::since(s); };
        w::infoRow(body_, "LoRa heard", ago(d.lora_rx));
        if (d.lora_rx != kNever) w::infoRow(body_, "LoRa signal", std::to_string(d.lora_rssi) + " dBm");
        w::infoRow(body_, "LoRa sent", ago(d.lora_tx));
        if (!shell::model().settings.hub_host.empty()) {
            w::infoRow(body_, "Hub connected", d.hub == kNever ? "no" : "for " + span(d.hub));
            w::infoRow(body_, "Hub heard", ago(d.hub_rx));
            w::infoRow(body_, "Hub lost", times(d.hub_drops));
        }
        if (d.lte_redials) w::infoRow(body_, "LTE got stuck", times(d.lte_redials));
        const char* const stamp[] = {"not started", "being made", "ready", "failed"};
        w::infoRow(body_, "Announce stamp", stamp[size_t(d.stamp) & 3]);
        w::infoRow(body_, "Bothy on", "for " + span(d.up));
    }
    static std::string times(uint32_t n) { return n == 0 ? "never" : n == 1 ? "once" : std::to_string(n) + " times"; }

    void startStop() {
        Range& r = shell::model().range;
        if (r.state.running) shell::backend().rangeStop();
        else if (r.dest.empty()) push(kPick);
        else shell::backend().rangeStart(r.dest, r.name);
        invalidate();
    }

    void buildRange(lv_obj_t* pg) {
        const Model& m = shell::model();
        const Range& r = m.range;
        const net::RangeState& st = r.state;
        w::header(pg, "Range test", st.running ? "Stop" : "Start", [this] { startStop(); });
        body_ = w::scrollBody(pg);
        if (st.running) w::infoRow(body_, "Asking", r.name);
        else w::valueRow(body_, "Ask", r.dest.empty() ? "choose" : r.name, [this] { push(kPick); });
        // Changed only between tests: it decides what goes in the file.
        if (!st.running) w::valueRow(body_, "Save my position", r.position ? "Yes" : "No", [this] {
                shell::backend().rangePosition(!shell::model().range.position);
                invalidate();
            });
        else if (r.position) w::infoRow(body_, "My position", r.fix ? "saved" : "waiting for GPS");
        const char* end = nullptr;
        switch (st.end) {
            case net::RangeEnd::TimeUp: end = "Finished: 30 minutes."; break;
            case net::RangeEnd::Silence: end = "Radio silence is on: nothing is sent."; break;
            case net::RangeEnd::HourFull: end = "30 questions an hour is the limit. Try again later."; break;
            case net::RangeEnd::LoraDown: end = "LoRa is not working."; break;
            case net::RangeEnd::Stopped:
            case net::RangeEnd::None: break;
        }
        if (end) w::label(body_, end);
        if (st.running || st.asked) {
            char t[48];
            std::snprintf(t, sizeof t, "%u of %u answered", unsigned(st.by_lora), unsigned(st.asked));
            w::label(body_, st.asked ? t : st.waiting ? "Asking..." : "Asks within a minute", theme::kFontTitle);
            std::string sub = "over LoRa";
            if (st.by_hub) sub += ", " + std::to_string(st.by_hub) + " more over the internet";
            if (st.asked) w::label(body_, sub);
            if (!st.last.empty() && st.last[0].answered) {
                const net::RangeAnswer& a = st.last[0];
                if (a.lora) std::snprintf(t, sizeof t, "Last: %d dBm, %.1f s", int(a.rssi), double(a.ms) / 1000);
                else std::snprintf(t, sizeof t, "Last: %.1f s", double(a.ms) / 1000);
                w::label(body_, t, theme::kFontSmall);
            }
            for (const auto& a : st.last) w::infoRow(body_, a.utc ? text::shortTime(a.utc, shell::now()) : "--", answer(a));
        }
        if (st.running || st.asked) return;
        w::label(body_,
                 "Asks once a minute, for 30 minutes or until you leave this page. The nearest node that knows the way "
                 "answers.");
        if (m.status.uplink != Uplink::None || m.settings.wifiOn() || (m.settings.modem_power && m.settings.lteData() != LteData::Off))
            w::label(body_, "It also asks over Wi-Fi or LTE when they are connected.");
        w::label(body_, m.status.storage_ok ? "Results are saved on the SD card." : "No SD card: results are not saved.");
    }
    static std::string answer(const net::RangeAnswer& a) {
        if (!a.answered) return "no answer";
        if (!a.lora) return "internet";
        return std::string(health::loraSignal(a.snr)) + (a.hops <= 1 ? ", direct" : ", " + std::to_string(a.hops) + " hops");
    }

    void buildPick(lv_obj_t* pg) {
        const Model& m = shell::model();
        w::header(pg, "Ask who?");
        body_ = w::scrollBody(pg);
        std::vector<const Announce*> heard;
        for (const auto& a : m.mesh.announces) heard.push_back(&a);
        std::sort(heard.begin(), heard.end(), [](const Announce* a, const Announce* b) { return a->heard > b->heard; });
        std::vector<std::string> seen;
        auto add = [&](const std::string& name, const std::string& hash) {
            if (hash.size() != 32 || std::find(seen.begin(), seen.end(), hash) != seen.end()) return;
            seen.push_back(hash);
            w::row(body_, name, "", "", [this, name, hash] {
                Range& r = shell::model().range;
                if (r.dest != hash) r.state = net::RangeState{};
                r.dest = hash;
                r.name = name;
                shell::back();
            });
        };
        for (const Announce* a : heard) add(a->name.empty() ? text::shortHash(a->hash) : a->name, a->hash);
        for (const auto& c : m.contacts) add(c.name, c.lxmf);
        if (seen.empty()) w::label(body_, "Nobody heard yet, and no contacts.");
    }

    void buildEvents(lv_obj_t* pg) {
        const Model& m = shell::model();
        const int64_t now = shell::now();
        w::header(pg, "Events");
        body_ = w::scrollBody(pg);
        const size_t n = std::min(m.events.size(), kEventsShown);
        for (size_t i = 0; i < n; ++i) {
            const net::NetEvent& e = m.events.newest(i);
            // Without a clock at that moment: how long ago, from the time since the start.
            const std::string when = e.utc ? text::shortTime(e.utc, now) : health::since(m.diag.up > e.up_s ? m.diag.up - e.up_s : 0);
            w::label(body_, when + "  " + net::eventText(e));
        }
        if (!n) w::label(body_, "Nothing yet.");
        if (n && m.status.storage_ok) w::label(body_, "The full list is on the SD card.", theme::kFontSmall);
    }

    uint32_t looked_ = 0;
};

}  // namespace

App* makeTools() { return new Tools(); }

}  // namespace bothy::ui::apps
