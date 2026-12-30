#pragma once
#if BOTHY_DEBUG_CONSOLE

#include <cstring>
#include <esp_heap_caps.h>
#include "app/Mesh.h"
#include "app/MeshSettings.h"
#include "protocol/RustInterfacePump.h"
#include "protocol/RustRrcEngine.h"
#include "protocol/RustWire.h"

// Service-task fixture for dbg check. All packets, keys and handles are synthetic.
// No radio, hub, storage worker or user configuration is attached to these objects.
struct BothyDebugChecks {
    struct Endpoint {
        rs_handheld_rns_t* ctx = nullptr;
        uint8_t* node = nullptr;
        ~Endpoint() {
            rs_handheld_rns_shutdown(ctx);
            heap_caps_free(node);
        }
    } endpoint;  // outlives links and pump
    RustClock clock;
    RustInterfacePump pump;
    RustLinkManager links;
    RustRrcEngine rooms;

    struct Announce {
        uint8_t dest[16]{}, payload[600]{};
        size_t length = 0;
    } lora, tcp;

    bool makeAnnounce(Announce& a, uint8_t id) {
        uint8_t fixture[64];
        std::memset(fixture, id, sizeof fixture);
        return rs_handheld_rns_load_identity(endpoint.ctx, fixture) == RS_HANDHELD_OK &&
               rs_handheld_rns_announce(endpoint.ctx, fixture, 100, nullptr, nullptr, 0,
                                         a.payload, sizeof a.payload, &a.length, a.dest) == RS_HANDHELD_OK;
    }

    int ingest(const Announce& a, uint8_t iface, uint8_t hops) {
        uint8_t raw[500], via[16] = {hops};
        size_t length = 0;
        if (rs_handheld_rns_packet_build(hops ? 1 : 0, RustWire::PT_ANNOUNCE, RustWire::DT_SINGLE,
                                         iface ? RustWire::CTX_PATH_RESPONSE : RustWire::CTX_NONE,
                                         hops ? via : nullptr, a.dest, a.payload, a.length,
                                         raw, sizeof raw, &length) != RS_HANDHELD_OK) return -1;
        raw[1] = hops;  // Reticulum wire hop count, as forwarded by a relay
        int32_t action = -1;
        const auto mode = iface ? RS_HANDHELD_IFACE_MODE_FULL : RS_HANDHELD_IFACE_MODE_ROAMING;
        return rs_handheld_rns_packet_ingest_with_mode(endpoint.ctx, raw, length, iface, mode, 1000,
                                                       &action, nullptr, nullptr) == RS_HANDHELD_OK ? action : -1;
    }

    bool route(const Announce& a, uint8_t iface, uint8_t hops) {
        rs_handheld_route_t r{};
        if (rs_handheld_rns_route(endpoint.ctx, a.dest, 1000, &r) != RS_HANDHELD_OK) return false;
        if (!hops) return r.kind == RS_HANDHELD_ROUTE_BROADCAST;
        return r.kind == RS_HANDHELD_ROUTE_DIRECT && r.interface_id == iface && r.hops == hops;
    }

    bool checkRetune() {
        using State = RustLinkManager::State;
        if (ingest(tcp, 1, 0) != RS_HANDHELD_INGEST_LEARNED_ANNOUNCE || !route(tcp, 1, 1) ||
            !route(lora, 0, 3)) return false;
        for (uint8_t i = 0; i < 2; ++i) {
            links._links[i].state = State::Active;
            links._links[i].iface = i;
            links._links[i].linkId[0] = i + 1;
        }
        pump.replaceLoRa();
        links.closeInterface(0);
        return route(lora, 0, 0) && route(tcp, 1, 1) &&
               links._links[0].state == State::Closed && links._links[1].state == State::Active;
    }

    bool checkJoin() {
        using handheld::rrc::RoomPhase;
        auto& room = rooms._rooms[0];
        room.used = room.wanted = true;
        for (uint8_t i = 0; i < 3; ++i) {
            room.view.phase = RoomPhase::Joining;
            rooms._joinRoom = 0;
            rooms._joinPreferenceLength = 10;
            auto& cmd = rooms._control;
            cmd.kind = 10;
            cmd.room = 0;
            cmd.token = i + 1;
            cmd.length = 1;
            rooms.onRrcTransmit(rooms._link, cmd.token, false);
            if (rooms._joinRoom != UINT8_MAX || rooms._joinPreferenceLength || cmd.length ||
                room.view.phase != (i < 2 ? RoomPhase::Recovering : RoomPhase::Error)) return false;
        }
        return room.joinTries == 2;
    }

    bool checkWelcome() {
        using handheld::rrc::Phase;
        rooms._status.phase = Phase::Greeting;
        auto& hello = rooms._control;
        hello.kind = 1;
        hello.length = 1;
        hello.token = 4;
        hello.admitted = true;
        links._rrcTx = {rooms._link, 0, 30000, 1, hello.token, false};
        rs_handheld_rrc_meta_t meta{};
        meta.kind = 2;
        meta.id[0] = 1;
        meta.source[0] = rooms._status.identity[0] = 2;
        uint8_t packet[128], hash[32]{};
        constexpr uint8_t body[] = {0xa0};  // WELCOME with an empty CBOR map
        size_t length = 0;
        if (rs_handheld_rrc_encode(&meta, nullptr, 0, nullptr, 0, body, sizeof body, 2,
                                   packet, sizeof packet, &length) != RS_HANDHELD_OK) return false;
        rooms.onRrcPacket(rooms._link, packet, length, hash);
        rooms.onRrcTransmit(rooms._link, 4, true);  // late completion of the retry
        return rooms._status.phase == Phase::Online && !hello.length && !links._rrcTx.sequence;
    }

    struct RefusingClient {
        UserConfig saved;
        bool attempted = false;
        const UserConfig& committed() const { return saved; }
        bool settingsPending() const { return false; }
        bool applySettings(UserConfig& draft, void (*)()) {
            attempted = draft.settings().loraSF != saved.settings().loraSF;
            return false;
        }
    } client;
    bothy::model::Model model;

    bool checkSettings() {
        using namespace bothy::fw;
        readMeshSettings(model, client.committed().settings());
        const auto original = model.settings.lora;
        ++model.settings.lora.sf;
        if (submitMeshSettings(client, model.settings, [] {}) || !client.attempted) return false;
        readMeshSettings(model, client.committed().settings());
        return model.settings.lora == original;
    }

    bool run(bothy::fw::mesh::debug::CheckResults& r) {
        constexpr auto profile = RS_HANDHELD_PROFILE_SMALL;
        const auto size = rs_handheld_rns_transport_size(profile);
        const auto align = rs_handheld_rns_transport_align(profile);
        if (!size || !align || heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < size + 65536) return false;
        endpoint.node = static_cast<uint8_t*>(heap_caps_aligned_alloc(align, size, MALLOC_CAP_SPIRAM));
        uint8_t local[64] = {3};
        if (!endpoint.node || rs_handheld_rns_init(&endpoint.ctx) != RS_HANDHELD_OK ||
            !makeAnnounce(lora, 1) || !makeAnnounce(tcp, 2) ||
            rs_handheld_rns_load_identity(endpoint.ctx, local) != RS_HANDHELD_OK ||
            rs_handheld_rns_open_transport(endpoint.ctx, profile, local, 0, endpoint.node, size) != RS_HANDHELD_OK ||
            rs_handheld_rns_set_announce_budget(endpoint.ctx, 2, 2) != RS_HANDHELD_OK) return false;
        pump.begin(endpoint.ctx, &clock);
        links.begin({endpoint.ctx, &clock, nullptr, &pump});
        rooms._d.links = &links;
        rooms._link = {1, 2};
        rooms._stopped = false;
        r.announce = ingest(lora, 0, 3) == RS_HANDHELD_INGEST_LEARNED_ANNOUNCE && route(lora, 0, 4) &&
                     ingest(lora, 0, 2) == RS_HANDHELD_INGEST_LEARNED_ANNOUNCE && route(lora, 0, 3) &&
                     ingest(lora, 0, 0) == RS_HANDHELD_INGEST_DROPPED && route(lora, 0, 3);
        r.retune = checkRetune();
        r.join = checkJoin();
        r.welcome = checkWelcome();
        r.settings = checkSettings();
        return true;
    }
};
#endif
