// Mesh: the Reticulum node live — identity, interface state, propagation node, heard nodes and RRC hubs.
// Configuration lives in Settings (Interfaces, Reticulum).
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

enum PageKind { kOverview, kHeard, kNode, kLinks, kRrcHub };

class Mesh final : public PagedApp {
public:
    const char* id() const override { return "mesh"; }
    const char* name() const override { return "Mesh"; }
    const char* icon() const override { return LV_SYMBOL_SHUFFLE; }
    char shortcut() const override { return 'e'; }  // mEsh ('m' is Messages, 'r' is Rooms)

    void onChange(const Change& c) override {
        if (isOpen() && (c.what == Change::Mesh || c.what == Change::Status || c.what == Change::Settings))
            invalidate();
        // RRC also changes with every room line: only a page that shows hubs, and only when they changed.
        if (isOpen() && c.what == Change::Rrc &&
            (top().kind == kOverview || top().kind == kHeard || top().kind == kRrcHub) && hubsKey() != hubs_shown_)
            invalidate();
        // Said once the service answered, not when the button was pressed.
        if (!asked_ || c.what != Change::Mesh) return;
        const AnnounceState st = shell::model().mesh.announce_state;
        if (st == AnnounceState::Asked) return;
        asked_ = false;
        if (!isOpen()) return;
        if (st == AnnounceState::Sent) shell::toast("Announce sent", "On every interface that is up");
        else if (st == AnnounceState::Queued) shell::toast("Announce queued", "It goes out when an interface is free");
        else shell::toast(LV_SYMBOL_WARNING " Announce not sent", "The mesh is not ready. Try again.");
    }
    void onStop() override {
        asked_ = false;
        PagedApp::onStop();
    }
    // The page's own main control: Announce on the overview, Message on a node, Connect on an RRC hub.
    bool onAction() override {
        if (top().kind == kOverview) askAnnounce();
        else if (top().kind == kNode) messageNode();
        else if (top().kind == kRrcHub) openHub();
        else return false;
        return true;
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        lv_obj_t* pg = w::page(root);
        hubs_shown_ = hubsKey();
        switch (p.kind) {
            case kOverview: buildOverview(pg); break;
            case kHeard: buildHeard(pg); break;
            case kNode: buildNode(pg); break;
            case kLinks: buildLinks(pg); break;
            case kRrcHub: buildRrcHub(pg); break;
        }
    }

private:
    void askAnnounce() {
        if (asked_ && shell::model().mesh.announce_state == AnnounceState::Asked) return;
        asked_ = true;
        shell::backend().announce();
    }
    const Announce* node() const {
        for (const auto& x : shell::model().mesh.announces)
            if (x.hash == selected_) return &x;
        return nullptr;
    }
    void messageNode() {
        const Announce* a = node();
        if (a && !a->propagation_node)
            shell::compose(Kind::Lxmf, a->hash, a->name.empty() ? text::shortHash(a->hash) : a->name);
    }

    void buildOverview(lv_obj_t* pg) {
        Model& m = shell::model();
        const int64_t now = shell::now();
        w::header(pg, "Mesh", "Announce", [this] { askAnnounce(); });
        body_ = w::scrollBody(pg);

        // One screen, no scrolling (owner, 2026-12-09): the live state of each interface is one page down.
        w::row(body_, m.settings.display_name, "LXMF " + m.mesh.identity_hash, "", {});
        const AnnounceState as = m.mesh.announce_state;
        w::row(body_, "Last announce", "",
               as == AnnounceState::Asked ? "asking..." : as == AnnounceState::Queued ? "queued"
               : as == AnnounceState::Failed ? LV_SYMBOL_WARNING " not sent" : text::ago(m.mesh.last_announce, now), {});
        const Settings& set = m.settings;
        const char* lora = !m.status.lora_ok ? "down" : m.loraTransmits() ? "RX/TX" : "RX only";
        const std::string hub = set.hub_host.empty() ? "no hub"
                                : m.status.hub_up ? (m.status.uplink == Uplink::Wifi ? "hub via Wi-Fi" : "hub via LTE")
                                                  : "hub waiting";
        w::row(body_, "Interfaces", std::string("LoRa ") + lora + " · " + hub, LV_SYMBOL_RIGHT, [this] { push(kLinks); });
        if (!m.settings.propagation) {
            w::row(body_, "Propagation node", "off (Settings > Reticulum)", "", {});
        } else {
            std::string sub = "last sync " + text::ago(m.mesh.last_sync, now);
            if (!m.mesh.sync_state.empty()) sub += " · " + m.mesh.sync_state;
            w::row(body_, m.mesh.propagation_node.empty() ? "No propagation node yet" : m.mesh.propagation_node, sub,
                   "Sync", [] { shell::sync(); });
        }
        std::string heard = std::to_string(m.mesh.announces.size());
        if (const size_t n = m.rrc.hubs.size()) heard += " + " + std::to_string(n) + (n == 1 ? " hub" : " hubs");
        w::row(body_, "Heard nodes", "", heard, [this] { push(kHeard); });
        w::row(body_, "Known paths", "", std::to_string(m.mesh.paths), {});
    }

    // Live state only; the configuration is in Settings > Interfaces.
    void buildLinks(lv_obj_t* pg) {
        Model& m = shell::model();
        w::header(pg, "Interfaces");
        body_ = w::scrollBody(pg);
        const char* lora = !m.status.lora_ok ? "down" : m.loraTransmits() ? "RX/TX" : "RX only";
        w::row(body_, "LoRa", m.mesh.lora_summary, lora, {});
        const Settings& set = m.settings;
        std::string wifi = !set.wifiOn() ? "off"
                           : m.status.wifi == WifiState::Connected ? "connected"
                           : m.status.wifi == WifiState::Connecting ? "joining"
                                                                     : "no network";
        w::row(body_, "Wi-Fi", m.status.wifi == WifiState::Connected ? m.status.wifi_ssid : "", wifi, {});
        std::string lte;
        if (!set.modem_power || m.status.modem == ModemState::Off) lte = "modem off";
        else if (set.lteData() == LteData::Off) lte = set.radio_silence ? "silenced" : "data off";
        else if (m.status.data == DataLink::Up) lte = "data up";
        else if (m.status.data == DataLink::Starting) lte = "connecting";
        else lte = set.lteData() == LteData::OnDemand ? "on demand" : "down";
        w::row(body_, "LTE", "", lte, {});
        std::string hub = set.hub_host.empty() ? "no hub"
                          : m.status.hub_up ? (m.status.uplink == Uplink::Wifi ? "via Wi-Fi" : "via LTE")
                                            : "waiting";
        w::row(body_, "Hub", set.hub_host.empty() ? "Settings > Interfaces" : set.hub_host, hub, {});
    }

    void buildHeard(lv_obj_t* pg) {
        Model& m = shell::model();
        const int64_t now = shell::now();
        w::header(pg, "Heard nodes");
        body_ = w::scrollBody(pg);
        // Relay chat hubs (D31) first: they are few, and Rooms is where they are used.
        if (!m.rrc.hubs.empty()) {
            w::section(body_, "Chat hubs (RRC)");
            for (const auto& h : m.rrc.hubs) {
                const std::string address = h.address;
                w::row(body_, hubName(h), hubRoute(h), h.active ? LV_SYMBOL_OK : "", [this, address] {
                    selected_ = address;
                    push(kRrcHub);
                });
            }
            w::section(body_, "Nodes");
        }
        std::vector<const Announce*> list;
        for (const auto& a : m.mesh.announces) list.push_back(&a);
        std::sort(list.begin(), list.end(), [](const Announce* a, const Announce* b) { return a->heard > b->heard; });
        for (const Announce* a : list) {
            char sub[80];
            if (a->rssi)
                std::snprintf(sub, sizeof sub, "%u hop%s · %d dBm · SNR %.1f", unsigned(a->hops), a->hops == 1 ? "" : "s",
                              int(a->rssi), double(a->snr));
            else  // heard through the hub only: there is no signal to show
                std::snprintf(sub, sizeof sub, "%u hop%s · not heard on LoRa", unsigned(a->hops), a->hops == 1 ? "" : "s");
            const std::string hash = a->hash;
            lv_obj_t* r = w::row(body_, a->name.empty() ? text::shortHash(a->hash) : a->name, sub,
                                 text::ago(a->heard, now), [this, hash] {
                                     selected_ = hash;
                                     push(kNode);
                                 });
            if (a->propagation_node) lv_obj_move_to_index(w::tag(lv_obj_get_child(r, 0), "PN"), 0);
        }
        if (list.empty()) w::label(body_, "Nothing heard yet. LoRa RX is continuous; announces arrive over time.",
                                   theme::kFontSmall);
    }

    void buildNode(lv_obj_t* pg) {
        const Announce* a = node();
        w::header(pg, a ? (a->name.empty() ? text::shortHash(a->hash) : a->name) : "Node");
        body_ = w::scrollBody(pg);
        if (!a) return;
        const Announce an = *a;
        w::section(body_, an.propagation_node ? "Propagation node" : "LXMF destination");
        w::label(body_, an.hash, theme::kFontSmall);
        char info[96];
        const std::string heard = text::ago(an.heard, shell::now());
        if (an.rssi)
            std::snprintf(info, sizeof info, "%u hops · %d dBm · SNR %.1f dB · heard %s ago", unsigned(an.hops),
                          int(an.rssi), double(an.snr), heard.c_str());
        else
            std::snprintf(info, sizeof info, "%u hops · not heard on LoRa · heard %s ago", unsigned(an.hops), heard.c_str());
        w::label(body_, info, theme::kFontSmall);
        lv_obj_t* r = w::buttonRow(body_);
        const std::string title = an.name.empty() ? text::shortHash(an.hash) : an.name;
        if (!an.propagation_node) {
            w::button(r, LV_SYMBOL_ENVELOPE " Message", [this] { messageNode(); },
                      true);
            w::button(r, "Add contact", [an, title] {
                Model& m = shell::model();
                for (const auto& c : m.contacts)
                    if (c.lxmf == an.hash) {
                        shell::toast("Already in contacts", c.name);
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
                shell::toast("Contact added", title);
            });
        }
    }

    // ---- RRC hubs heard from their announces (model.rrc.hubs, kept across reboots: D40)
    static std::string hubName(const RrcHub& h) { return h.name.empty() ? "Hub " + text::shortHash(h.address) : h.name; }
    static std::string hubRoute(const RrcHub& h) {
        std::string s = h.route.empty() ? std::string("no path yet")
                                        : h.route + " · " + std::to_string(h.hops) + (h.hops == 1 ? " hop" : " hops");
        if (h.saved) s += " · saved";
        return s;
    }
    static std::string hubsKey() {
        std::string k;
        for (const auto& h : shell::model().rrc.hubs)
            k += h.address + h.name + hubRoute(h) + (h.active ? "+" : "-") + (h.heard ? "h" : "") + "\n";
        return k;
    }
    const RrcHub* hub() const {
        for (const auto& h : shell::model().rrc.hubs)
            if (h.address == selected_) return &h;
        return nullptr;
    }
    // The user's own choice, so D32 holds: nothing connects by itself.
    void openHub() {
        const RrcHub* h = hub();
        if (!h) return;
        if (!h->active) shell::backend().rrcConnect(h->address);
        shell::openApp("rrc");
    }
    void buildRrcHub(lv_obj_t* pg) {
        const RrcHub* h = hub();
        w::header(pg, h ? hubName(*h) : "Hub");
        body_ = w::scrollBody(pg);
        if (!h) return;
        w::section(body_, "Chat hub (RRC)");
        w::label(body_, h->address, theme::kFontSmall);
        w::label(body_, hubRoute(*h) + (h->heard ? "" : " · not heard since the restart"), theme::kFontSmall);
        lv_obj_t* r = w::buttonRow(body_);
        w::button(r, h->active ? "Open Rooms" : "Connect", [this] { openHub(); }, true);
        const std::string address = h->address;
        const bool saved = h->saved;
        w::button(r, saved ? "Forget hub" : "Save hub",
                  [address, saved] { shell::backend().rrcSaveHub(address, !saved); });
    }

    std::string selected_;  // node or hub hash
    std::string hubs_shown_;
    bool asked_ = false;  // an announce was asked for here and its result not said yet
};

}  // namespace

App* makeMesh() { return new Mesh(); }

}  // namespace bothy::ui::apps
