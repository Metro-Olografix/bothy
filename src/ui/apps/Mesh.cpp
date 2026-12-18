#include "../I18n.h"
// Mesh: the Reticulum node live — identity, interface state, propagation node, heard nodes. Configuration lives in
// Settings (Interfaces, Reticulum).
#include <algorithm>
#include <cstdio>

#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kOverview, kHeard, kNode, kLinks };

class Mesh final : public PagedApp {
public:
    const char* id() const override { return "mesh"; }
    const char* name() const override { return TR("LXMF node"); }
    const char* icon() const override { return LV_SYMBOL_SHUFFLE; }
    char shortcut() const override { return 'r'; }  // Reticulum

    void onChange(const Change& c) override {
        if (isOpen() && (c.what == Change::Mesh || c.what == Change::Status || c.what == Change::Settings))
            invalidate();
    }
    bool onAction() override {
        shell::backend().announce();
        return true;
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kOverview: buildOverview(pg); break;
            case kHeard: buildHeard(pg); break;
            case kNode: buildNode(pg); break;
            case kLinks: buildLinks(pg); break;
        }
    }

private:
    void buildOverview(lv_obj_t* pg) {
        Model& m = shell::model();
        const int64_t now = shell::now();
        w::header(pg, TR("LXMF node"), TR("Announce"), [] {
            shell::backend().announce();
            shell::toast(TR("Announce sent"), TR("On every interface that is up"));
        });
        body_ = w::scrollBody(pg);

        // One screen, no scrolling (owner, 2026-12-09): the live state of each interface is one page down.
        w::row(body_, m.settings.nameFor(m.settings.lxmf_name), "LXMF " + m.mesh.identity_hash, "", {});
        w::row(body_, TR("Last announce"), "", text::ago(m.mesh.last_announce, now), {});
        const Settings& set = m.settings;
        const char* lora = !m.status.lora_ok ? TR("down") : m.loraTransmits() ? "RX/TX" : TR("RX only");
        const std::string hub = set.hub_host.empty() ? TR("no hub")
                                : m.status.hub_up ? (m.status.uplink == Uplink::Wifi ? TR("hub via Wi-Fi") : TR("hub via LTE"))
                                                  : TR("hub waiting");
        w::row(body_, TR("Interfaces"), std::string("LoRa ") + lora + " · " + hub, LV_SYMBOL_RIGHT, [this] { push(kLinks); });
        if (!m.settings.propagation) {
            w::row(body_, TR("Propagation node"), TR("off (Settings > Reticulum)"), "", {});
        } else {
            std::string sub = TR("last sync ") + text::ago(m.mesh.last_sync, now);
            if (!m.mesh.sync_state.empty()) sub += std::string(" · ") + TR(m.mesh.sync_state.c_str());
            w::row(body_, m.mesh.propagation_node.empty() ? TR("No propagation node yet") : m.mesh.propagation_node, sub,
                   TR("Sync"), [] { shell::sync(); });
        }
        w::row(body_, TR("Heard nodes"), "", std::to_string(m.mesh.announces.size()), [this] { push(kHeard); });
        w::row(body_, TR("Known paths"), "", std::to_string(m.mesh.paths), {});
    }

    // Live state only; the configuration is in Settings > Interfaces.
    void buildLinks(lv_obj_t* pg) {
        Model& m = shell::model();
        w::header(pg, TR("Interfaces"));
        body_ = w::scrollBody(pg);
        const char* lora = !m.status.lora_ok ? TR("down") : m.loraTransmits() ? "RX/TX" : TR("RX only");
        w::row(body_, "LoRa", m.mesh.lora_summary, lora, {});
        const Settings& set = m.settings;
        std::string wifi = !set.wifiOn() ? TR("off")
                           : m.status.wifi == WifiState::Connected ? TR("connected")
                           : m.status.wifi == WifiState::Connecting ? TR("joining")
                                                                     : TR("no network");
        w::row(body_, "Wi-Fi", m.status.wifi == WifiState::Connected ? m.status.wifi_ssid : "", wifi, {});
        std::string lte;
        if (!set.modem_power || m.status.modem == ModemState::Off) lte = TR("modem off");
        else if (set.lteData() == LteData::Off) lte = set.radio_silence ? TR("silenced") : TR("data off");
        else if (m.status.data == DataLink::Up) lte = TR("data up");
        else if (m.status.data == DataLink::Starting) lte = TR("connecting");
        else lte = set.lteData() == LteData::OnDemand ? TR("on demand") : TR("down");
        w::row(body_, "LTE", "", lte, {});
        std::string hub = set.hub_host.empty() ? TR("no hub")
                          : m.status.hub_up ? (m.status.uplink == Uplink::Wifi ? TR("via Wi-Fi") : TR("via LTE"))
                                            : TR("waiting");
        w::row(body_, "Hub", set.hub_host.empty() ? TR("Settings > Interfaces") : set.hub_host, hub, {});
    }

    void buildHeard(lv_obj_t* pg) {
        Model& m = shell::model();
        const int64_t now = shell::now();
        w::header(pg, TR("Heard nodes"));
        body_ = w::scrollBody(pg);
        std::vector<const Announce*> list;
        for (const auto& a : m.mesh.announces) list.push_back(&a);
        std::sort(list.begin(), list.end(), [](const Announce* a, const Announce* b) { return a->heard > b->heard; });
        for (const Announce* a : list) {
            char sub[80];
            std::snprintf(sub, sizeof sub, TR("%u hops · %d dBm · SNR %.1f"), unsigned(a->hops),
                          int(a->rssi), double(a->snr));
            const std::string hash = a->hash;
            lv_obj_t* r = w::row(body_, a->name.empty() ? text::shortHash(a->hash) : a->name, sub,
                                 text::ago(a->heard, now), [this, hash] {
                                     selected_ = hash;
                                     push(kNode);
                                 });
            if (a->propagation_node) lv_obj_move_to_index(w::tag(lv_obj_get_child(r, 0), "PN"), 0);
        }
        if (list.empty()) w::label(body_, TR("Nothing heard yet. LoRa RX is continuous; announces arrive over time."),
                                   theme::kFontSmall);
    }

    void buildNode(lv_obj_t* pg) {
        const Announce* a = nullptr;
        for (const auto& x : shell::model().mesh.announces)
            if (x.hash == selected_) a = &x;
        w::header(pg, a ? (a->name.empty() ? text::shortHash(a->hash) : a->name) : TR("Node"));
        body_ = w::scrollBody(pg);
        if (!a) return;
        const Announce an = *a;
        w::section(body_, an.propagation_node ? TR("Propagation node") : TR("LXMF destination"));
        w::label(body_, an.hash, theme::kFontSmall);
        char info[96];
        std::snprintf(info, sizeof info, TR("%u hops · %d dBm · SNR %.1f dB · heard %s ago"), unsigned(an.hops),
                      int(an.rssi), double(an.snr), text::ago(an.heard, shell::now()).c_str());
        w::label(body_, info, theme::kFontSmall);
        lv_obj_t* r = w::buttonRow(body_);
        const std::string title = an.name.empty() ? text::shortHash(an.hash) : an.name;
        if (!an.propagation_node) {
            w::button(r, TR(LV_SYMBOL_ENVELOPE " Message"), [an, title] { shell::compose(Kind::Lxmf, an.hash, title); },
                      true);
            w::button(r, TR("Add contact"), [an, title] {
                Model& m = shell::model();
                for (const auto& c : m.contacts)
                    if (c.lxmf == an.hash) {
                        shell::toast(TR("Already in contacts"), c.name);
                        return;
                    }
                Contact c;
                uint32_t max_id = 0;
                for (const auto& x : m.contacts) max_id = std::max(max_id, x.id);
                c.id = max_id + 1;
                c.name = title;
                c.lxmf = an.hash;
                m.contacts.push_back(c);
                shell::backend().saveContact(c);
                shell::toast(TR("Contact added"), title);
            });
        }
    }

    std::string selected_;
};

}  // namespace

App* makeMesh() { return new Mesh(); }

}  // namespace bothy::ui::apps
