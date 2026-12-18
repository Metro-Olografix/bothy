// Telephony core transcripts: boot, init, SIM, registration, SMS store-then-delete, sending, calls, sleep, errors.
// The scripted modem (FakeModem.h) answers with the AT manual's examples; call flows follow what Meck and LilyGO
// handle on this board (RING / +CLIP / VOICE CALL: BEGIN|END / NO CARRIER / BUSY, +CLCC polling).
#include <algorithm>
#include <string>
#include <vector>

#include "FakeModem.h"
#include "check.h"

using namespace bothy::modem;
using fake::L;
using fake::Rig;

namespace {

// [DF] dreamfabric SMS-DELIVER "hellohello" from 27838890001 (see test_pdu.cpp): TPDU length 28.
const char* kHello = "07917283010010F5040BC87238880900F10000993092516195800AE8329BFD4697D9EC37";
// [GEN] 2-part concatenated message, ref CC, "Hello " + "world" (see test_pdu.cpp): TPDU lengths 31 and 30.
const char* kPart1 = "00440C919333133254760000621152010000400D050003CC0201906536FB0D02";
const char* kPart2 = "00440C919333133254760000621152010000400C050003CC0202EE6F399B0C";

bool noForbidden(const Rig& r) {
    std::string which;
    const bool bad = r.forbiddenSeen(&which);
    if (bad) std::fprintf(stderr, "forbidden command written: %s\n", which.c_str());
    return !bad;
}

std::vector<ModemEvent> calls(const Rig& r) { return r.events.of(ModemEvent::Type::Call); }

}  // namespace

// ---- boot and init ------------------------------------------------------------------------------------------------

TEST(warm_boot_runs_the_init_sequence) {
    Rig r;
    CHECK(r.bootToIdle());
    const std::vector<std::string> want = {
        "AT", "ATE0", "AT+CMEE=1", "AT+CGMM", "AT+CPIN?", "AT+CICCID", "AT+CIMI",
        // The §9.2.9 example "+CNMI: 2,1,0,0,0" lacks <bm>=2 and the factory CTZU is 0: two D18 writes.
        "AT+CMGF?", "AT+CNMI?", "AT+CNMI=2,1,2,0,0", "AT+CLIP?", "AT+CTZU?", "AT+CTZU=1", "AT+CSCB?",
        "AT+CTZR=1", "AT+CSDVC=3", "AT+CFGRI=1", "AT+CURCD=100,1", "AT+CSCLK=1", "AT+CREG=1", "AT+CEREG=1", "AT+CPMS?", "AT+CLVL=?",
        "AT+CREG?", "AT+CEREG?", "AT+COPS=3,0", "AT+COPS?", "AT+CSQ", "AT+CCLK?", "AT+CMGL=4",
    };
    CHECK_EQ(r.uart.cmds.size(), want.size());
    for (size_t i = 0; i < want.size() && i < r.uart.cmds.size(); ++i) CHECK_EQ(r.uart.cmds[i], want[i]);
    CHECK_EQ(r.board.pulses, 0);  // already on: no PWRKEY pulse
    CHECK(r.board.rail);
    CHECK(noForbidden(r));
    // Events: model, registration, operator, signal, clock.
    auto info = r.events.of(ModemEvent::Type::ModemInfo);
    CHECK_EQ(info.size(), 1u);
    if (!info.empty()) CHECK_EQ(info[0].text, std::string("A7600E"));
    auto reg = r.events.of(ModemEvent::Type::Registration);
    CHECK(!reg.empty() && reg.back().registered && !reg.back().roaming);
    auto sig = r.events.of(ModemEvent::Type::Signal);
    CHECK(!sig.empty() && sig.back().value == 31 && sig.back().value2 == -51);
    auto t = r.events.of(ModemEvent::Type::NetworkTime);
    CHECK_EQ(t.size(), 1u);
    if (!t.empty()) {
        CHECK_EQ(t[0].utc, static_cast<int64_t>(1795597200));  // 2026-11-25 10:00 +01:00 = 09:00Z
        CHECK_EQ(t[0].tz_quarters, 4);
    }
}

TEST(cold_boot_pulses_pwrkey_per_docs02) {
    Rig r;
    r.needs_pwrkey = true;
    r.m->start();
    CHECK(r.board.rail);
    r.step(1490);
    CHECK(r.uart.cmds.empty());  // 1.5 s rail settle before the first AT
    r.step(20);
    CHECK_EQ(r.uart.cmds.size(), 1u);
    r.step(1500);                // first probe gets 1.5 s
    CHECK_EQ(r.uart.cmds.size(), 1u);
    r.step(2000);
    CHECK_EQ(r.board.pulses, 1);
    CHECK(r.board.last_pulse_ms >= 1100 && r.board.last_pulse_ms <= 1120);
    r.step(5000);
    CHECK(r.m->state() == ModemState::Idle);
    CHECK_EQ(r.uart.cmds[0], std::string("AT"));
    CHECK_EQ(r.uart.cmds[1], std::string("AT"));  // polled after the pulse
}

TEST(any_answer_to_the_first_probe_means_on) {
    Rig r;
    r.resp["AT"] = L("ERROR");
    r.m->start();
    r.step(5000);
    CHECK_EQ(r.board.pulses, 0);
    CHECK(r.m->state() == ModemState::Idle);
}

TEST(boot_timeout_is_an_error_and_cuts_the_rail) {
    Rig r;
    r.powered = false;
    r.m->start();
    r.step(31000, 50);
    CHECK(r.m->state() == ModemState::Error);
    CHECK(r.m->error() == ErrorReason::BootTimeout);
    CHECK(!r.board.rail);
    // restart() power-cycles and tries again.
    r.powered = true;
    r.m->restart();
    CHECK(!r.board.rail);
    r.step(2100);
    CHECK(r.board.rail);
    r.step(8000);
    CHECK(r.m->state() == ModemState::Idle);
}

TEST(echo_before_ate0_is_ignored) {
    Rig r;
    r.echo = true;  // a modem that keeps echoing (ATE0 refused): every response starts with the command line
    r.resp["ATE0"] = L("ERROR");
    CHECK(r.bootToIdle());
    CHECK(noForbidden(r));
    CHECK(r.sim->has);
}

TEST(sim_pin_is_an_error_state_with_no_pin_entry) {
    Rig r;
    r.resp["AT+CPIN?"] = L("+CPIN: SIM PIN") + L("OK");
    r.m->start();
    r.step(5000);
    CHECK(r.m->state() == ModemState::Error);
    CHECK(r.m->error() == ErrorReason::SimPinRequired);
    CHECK_EQ(r.uart.cmds.back(), std::string("AT+CPIN?"));  // nothing after it
    CHECK(noForbidden(r));
}

TEST(sim_services_user_pin_and_puk_no_automatic_retry) {
    Rig r;
    r.resp["AT+CPIN?"]=L("+CPIN: SIM PIN")+L("OK");
    r.resp["AT+SPIC"]=L("+SPIC: 3,10,3,10")+L("OK");
    r.m->start();r.step(5000);
    CHECK(r.m->simService(SimAction::Info));r.step(300);
    auto events=r.events.of(ModemEvent::Type::SimService);
    CHECK(!events.empty());CHECK(events.back().flag);CHECK_EQ(events.back().value,3);CHECK_EQ(events.back().value2,10);
    CHECK(!r.m->simService(SimAction::Pin,"12"));CHECK(!r.m->simService(SimAction::Pin,"1234\rAT"));
    CHECK(!r.m->simService(SimAction::Puk,"12345678","1234"));
    CHECK(noForbidden(r));
    r.resp["AT+CPIN=\"1234\""]=L("+CME ERROR: 16");
    CHECK(r.m->simService(SimAction::Pin,"1234"));CHECK(!r.m->simService(SimAction::Pin,"1234"));r.step(1000);
    CHECK(r.m->state()==ModemState::Error);
    CHECK_EQ(std::count(r.uart.cmds.begin(),r.uart.cmds.end(),"AT+CPIN=\"1234\""),1);
    r.resp["AT+CPIN=\"4321\""]=L("OK");r.resp["AT+CPIN?"]=L("+CPIN: READY")+L("OK");
    CHECK(r.m->simService(SimAction::Pin,"4321"));r.step(20000);
    CHECK(r.m->state()==ModemState::Idle);
    Rig p;p.resp["AT+CPIN?"]=L("+CPIN: SIM PUK")+L("OK");p.m->start();p.step(5000);
    CHECK(!p.m->simService(SimAction::Puk,"1234567","4321"));CHECK(!p.m->simService(SimAction::Puk,"12345678","A123"));
    p.resp["AT+CPIN=\"12345678\",\"4321\""]=L("OK");p.resp["AT+CPIN?"]=L("+CPIN: READY")+L("OK");
    CHECK(p.m->simService(SimAction::Puk,"12345678","4321"));p.step(20000);CHECK(p.m->state()==ModemState::Idle);
}

TEST(sim_ussd_bounded_and_no_ims_mutation) {
    Rig r;CHECK(r.bootToIdle());
    CHECK(!r.m->simService(SimAction::Ussd,"*123#\rAT"));CHECK(!r.m->simService(SimAction::Ussd,"\""));CHECK(!r.m->simService(SimAction::Ussd,std::string(81,'1')));
    r.resp["AT+CUSD=1,\"*123#\""]=L("OK")+L("+CUSD: 1,\"Reply 1\",15");
    CHECK(r.m->simService(SimAction::Ussd,"*123#"));r.step(500);
    auto events=r.events.of(ModemEvent::Type::SimService);
    CHECK_EQ(events.back().id,4u);CHECK_EQ(events.back().value,1);CHECK_EQ(events.back().text,std::string("Reply 1"));
    r.resp["AT+CUSD=2"]=L("OK");CHECK(r.m->simService(SimAction::Cancel));r.step(500);
    events=r.events.of(ModemEvent::Type::SimService);CHECK_EQ(events.back().id,5u);CHECK(events.back().flag);
    int pin,puk,mode;std::string value;
    CHECK(!parseAttempts("+SPIC: 9,100,3,10",pin,puk));CHECK(!parseUssd("+CUSD: 9",mode,value));
    CHECK(!parseUssd("+CUSD: 1,broken",mode,value));
    CHECK(noForbidden(r));for(auto& c:r.uart.cmds)CHECK(c.find("IMS")==std::string::npos);
}

TEST(sim_puk_and_failure) {
    Rig r;
    r.resp["AT+CPIN?"] = L("+CPIN: SIM PUK") + L("OK");
    r.m->start();
    r.step(5000);
    CHECK(r.m->error() == ErrorReason::SimPukRequired);
    // §28.3 13 = SIM failure: retried while booting (sim_failure_boot_retries x sim_busy_retry_ms), then an error.
    Rig f;
    f.resp["AT+CPIN?"] = L("+CME ERROR: 13");
    f.m->start();
    f.step(5000);
    CHECK(f.m->state() == ModemState::Booting);
    f.step(40000);
    CHECK(f.m->error() == ErrorReason::SimFailure);
}

TEST(sim_failure_after_cold_boot_settles_to_no_sim) {  // device, 2026-12-08: 13 first, then 10
    Rig r;
    int n = 0;
    r.hook = [&](const std::string& c) -> std::optional<std::string> {
        if (c == "AT+CPIN?") return L(n++ < 3 ? "+CME ERROR: 13" : "+CME ERROR: 10");
        return std::nullopt;
    };
    r.m->start();
    r.step(10000);
    CHECK(r.m->state() == ModemState::NoSim);
    CHECK(r.m->error() == ErrorReason::None);
}

TEST(no_sim_polls_until_inserted) {
    Rig r;
    r.resp["AT+CPIN?"] = L("+CME ERROR: 10");  // §28.3 10 = SIM not inserted
    r.m->start();
    r.step(5000);
    CHECK(r.m->state() == ModemState::NoSim);
    const size_t n = std::count(r.uart.cmds.begin(), r.uart.cmds.end(), std::string("AT+CPIN?"));
    r.step(10500);
    CHECK_EQ(static_cast<size_t>(std::count(r.uart.cmds.begin(), r.uart.cmds.end(), std::string("AT+CPIN?"))), n + 1);
    r.resp["AT+CPIN?"] = L("+CPIN: READY") + L("OK");
    r.step(10500);
    CHECK(r.m->state() == ModemState::Idle);
    CHECK(r.sim->has);
}

TEST(sim_removed_urc_goes_to_no_sim) {
    Rig r;
    CHECK(r.bootToIdle());
    r.feed(L("+SIMCARD: NOT AVAILABLE"));
    CHECK(r.m->state() == ModemState::NoSim);
}

TEST(sim_busy_is_retried) {
    Rig r;
    int n = 0;
    r.hook = [&](const std::string& c) -> std::optional<std::string> {
        if (c == "AT+CPIN?" && n++ < 2) return L("+CME ERROR: 14");  // §28.3 14 = SIM busy
        return std::nullopt;
    };
    CHECK(r.bootToIdle());
    CHECK_EQ(n, 3);
}

TEST(auto_save_settings_written_only_when_different) {
    Rig r;
    r.resp["AT+CMGF?"] = L("+CMGF: 1") + L("OK");
    r.resp["AT+CNMI?"] = L("+CNMI: 0,0,0,0,0") + L("OK");
    r.resp["AT+CLIP?"] = L("+CLIP: 0,1") + L("OK");
    r.resp["AT+CTZU?"] = L("+CTZU: 1") + L("OK");
    CHECK(r.bootToIdle());
    {
        Rig done;  // a modem already configured: no NV write at all
        done.resp["AT+CNMI?"] = L("+CNMI: 2,1,2,0,0") + L("OK");
        done.resp["AT+CTZU?"] = L("+CTZU: 1") + L("OK");
        CHECK(done.bootToIdle());
        for (const std::string& c : done.uart.cmds)
            CHECK(c != "AT+CMGF=0" && c != "AT+CNMI=2,1,2,0,0" && c != "AT+CLIP=1" && c != "AT+CTZU=1");
    }
    auto has = [&](const char* c) { return std::find(r.uart.cmds.begin(), r.uart.cmds.end(), c) != r.uart.cmds.end(); };
    CHECK(has("AT+CMGF=0"));
    CHECK(has("AT+CNMI=2,1,2,0,0"));
    CHECK(has("AT+CLIP=1"));
    CHECK(!has("AT+CTZU=1"));
    // Each write directly follows its query.
    auto at = [&](const char* c) { return std::find(r.uart.cmds.begin(), r.uart.cmds.end(), c) - r.uart.cmds.begin(); };
    CHECK_EQ(at("AT+CMGF=0"), at("AT+CMGF?") + 1);
}

TEST(pdu_mode_refused_is_fatal) {
    Rig r;
    r.resp["AT+CMGF?"] = L("+CMGF: 1") + L("OK");
    r.resp["AT+CMGF=0"] = L("ERROR");
    r.m->start();
    r.step(5000);
    CHECK(r.m->state() == ModemState::Error);
    CHECK(r.m->error() == ErrorReason::InitFailed);
}

// ---- SIM change ---------------------------------------------------------------------------------------------------

TEST(sim_change_detection) {
    fake::SimDb db;
    {
        Rig r(&db);
        CHECK(r.bootToIdle());
        auto e = r.events.of(ModemEvent::Type::SimChecked);
        CHECK(e.size() == 1 && e[0].sim_first_seen && !e[0].sim_changed);
        CHECK(db.has);
    }
    {
        Rig r(&db);  // same SIM
        CHECK(r.bootToIdle());
        auto e = r.events.of(ModemEvent::Type::SimChecked);
        CHECK(e.size() == 1 && !e[0].sim_first_seen && !e[0].sim_changed);
    }
    {
        Rig r(&db);  // another SIM (IMSI differs)
        r.resp["AT+CIMI"] = L("222015555555555") + L("OK");
        CHECK(r.bootToIdle());
        auto e = r.events.of(ModemEvent::Type::SimChecked);
        CHECK(e.size() == 1 && e[0].sim_changed);
        const int saves = db.saves;
        // Not acknowledged: the next boot raises it again.
        Rig r2(&db);
        r2.resp["AT+CIMI"] = L("222015555555555") + L("OK");
        CHECK(r2.bootToIdle());
        auto e2 = r2.events.of(ModemEvent::Type::SimChecked);
        CHECK(e2.size() == 1 && e2[0].sim_changed);
        r2.m->acknowledgeSimChange();
        CHECK_EQ(db.saves, saves + 1);
        Rig r3(&db);
        r3.resp["AT+CIMI"] = L("222015555555555") + L("OK");
        CHECK(r3.bootToIdle());
        auto e3 = r3.events.of(ModemEvent::Type::SimChecked);
        CHECK(e3.size() == 1 && !e3[0].sim_changed);
    }
}

TEST(sim_identity_unavailable_warns) {
    Rig r;
    r.resp["AT+CICCID"] = L("ERROR");
    r.resp["AT+CIMI"] = L("ERROR");
    CHECK(r.bootToIdle());
    CHECK(r.events.hasWarning(Warning::SimIdentityUnavailable));
    CHECK(!r.sim->has);
}

// ---- registration and clock ---------------------------------------------------------------------------------------

TEST(registration_lost_and_regained) {
    Rig r;
    r.resp["AT+CREG?"] = L("+CREG: 0,2") + L("OK");
    r.resp["AT+CEREG?"] = L("+CEREG: 0,2") + L("OK");
    r.m->start();
    r.step(8000);
    CHECK(r.m->state() == ModemState::Registering);
    r.feed(L("+CEREG: 5"));  // URC: roaming on LTE
    CHECK(r.m->state() == ModemState::Idle);
    auto reg = r.events.of(ModemEvent::Type::Registration);
    CHECK(!reg.empty() && reg.back().registered && reg.back().roaming);
    r.feed(L("+CEREG: 2"));
    CHECK(r.m->state() == ModemState::Registering);
    CHECK(!r.m->dial("3331234567"));  // no network: ordinary calls refused by the core
    CHECK(r.m->dial("112"));          // D24: 112 still goes out (limited service)
}

TEST(clock_from_ctzv_and_implausible_cclk) {
    Rig r;
    r.resp["AT+CCLK?"] = L("+CCLK: \"14/01/01,02:14:36+08\"") + L("OK");  // §3.2.10 example: 2014 → not NITZ
    CHECK(r.bootToIdle());
    CHECK(r.events.hasWarning(Warning::ClockImplausible));
    CHECK(r.events.of(ModemEvent::Type::NetworkTime).empty());
    r.feed(L("+CTZV: +4,26/11/25,09:00:00,0"));  // §4.2.13 shape: universal time
    auto t = r.events.of(ModemEvent::Type::NetworkTime);
    CHECK_EQ(t.size(), 1u);
    if (!t.empty()) {
        CHECK_EQ(t[0].utc, static_cast<int64_t>(1795597200));
        CHECK(t[0].time_source == TimeSource::Ctzv);
        CHECK_EQ(t[0].tz_quarters, 4);
    }
    const size_t mark = r.uart.cmds.size();
    r.feed(L("+CTZV: +4"));  // zone only → read the clock again
    r.step(500);
    CHECK(r.cmdsFrom(mark) == std::vector<std::string>{"AT+CCLK?"});
}

// ---- SMS receive: store on SD, then delete from the SIM (D14) -----------------------------------------------------

TEST(sms_stored_before_it_is_deleted) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CMGR=3"] = L("+CMGR: 0,,28") + L(kHello) + L("OK");
    const size_t mark = r.uart.cmds.size();
    r.feed(L("+CMTI: \"SM\",3"));
    r.step(500);
    CHECK(r.cmdsFrom(mark) == (std::vector<std::string>{"AT+CMGR=3", "AT+CMGD=3"}));
    const long store = r.tr.find("STORE");
    const long del = r.tr.find("TX AT+CMGD=3");
    CHECK(store >= 0 && del > store);
    CHECK_EQ(r.sms.stored.size(), 1u);
    if (!r.sms.stored.empty()) {
        CHECK_EQ(r.sms.stored[0].text, std::string("hellohello"));
        CHECK_EQ(r.sms.stored[0].sender, std::string("27838890001"));
        CHECK_EQ(r.sms.stored[0].sent_utc, static_cast<int64_t>(922713419));
        CHECK(r.sms.stored[0].dedup_key != 0);
    }
    auto ev = r.events.of(ModemEvent::Type::SmsReceived);
    CHECK_EQ(ev.size(), 1u);
    if (!ev.empty()) {
        CHECK_EQ(ev[0].text, std::string("hellohello"));
        CHECK_EQ(ev[0].number, std::string("27838890001"));
    }
    CHECK(noForbidden(r));
}

TEST(sms_store_failure_keeps_it_on_the_sim_until_a_later_sweep) {
    Rig r;
    CHECK(r.bootToIdle());
    r.sms.ok = false;
    r.resp["AT+CMGR=3"] = L("+CMGR: 0,,28") + L(kHello) + L("OK");
    const size_t mark = r.uart.cmds.size();
    r.feed(L("+CMTI: \"SM\",3"));
    r.step(500);
    CHECK(r.cmdsFrom(mark) == std::vector<std::string>{"AT+CMGR=3"});  // no AT+CMGD
    CHECK_EQ(r.events.of(ModemEvent::Type::SmsStoreFailed).size(), 1u);
    auto volatile_sms = r.events.of(ModemEvent::Type::SmsReceived);
    CHECK_EQ(volatile_sms.size(), 1u);
    CHECK(!volatile_sms.empty() && !volatile_sms.front().sms_durable);
    // The SD card comes back; the periodic sweep (AT+CMGL=4) finds it still on the SIM.
    r.sms.ok = true;
    r.resp["AT+CMGL=4"] = L("+CMGL: 3,1,,28") + L(kHello) + L("OK");
    const size_t mark2 = r.uart.cmds.size();
    r.step(10 * 60 * 1000 + 1000, 100);
    const auto after = r.cmdsFrom(mark2);
    const auto cmgl = std::find(after.begin(), after.end(), "AT+CMGL=4");
    CHECK(cmgl != after.end());
    CHECK(std::find(cmgl, after.end(), "AT+CMGD=3") != after.end());
    CHECK_EQ(r.sms.stored.size(), 1u);
    auto received = r.events.of(ModemEvent::Type::SmsReceived);
    CHECK_EQ(received.size(), 2u);
    CHECK(received.size() == 2 && received.back().sms_durable && received.front().sms_dedup_key == received.back().sms_dedup_key);
}

TEST(concatenated_sms_deleted_only_when_complete) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CMGR=7"] = L("+CMGR: 0,,30") + L(kPart2) + L("OK");
    r.resp["AT+CMGR=8"] = L("+CMGR: 0,,31") + L(kPart1) + L("OK");
    const size_t mark = r.uart.cmds.size();
    r.feed(L("+CMTI: \"SM\",7"));
    r.step(500);
    CHECK(r.cmdsFrom(mark) == std::vector<std::string>{"AT+CMGR=7"});
    CHECK_EQ(r.sms.calls, 0);
    r.feed(L("+CMTI: \"SM\",8"));
    r.step(500);
    CHECK(r.cmdsFrom(mark) == (std::vector<std::string>{"AT+CMGR=7", "AT+CMGR=8", "AT+CMGD=7", "AT+CMGD=8"}));
    CHECK_EQ(r.sms.stored.size(), 1u);
    if (!r.sms.stored.empty()) {
        CHECK_EQ(r.sms.stored[0].text, std::string("Hello world"));
        CHECK_EQ(r.sms.stored[0].parts_total, 2);
        CHECK(!r.sms.stored[0].incomplete);
        CHECK_EQ(r.sms.stored[0].sender, std::string("+393331234567"));
    }
}

TEST(sweep_takes_received_messages_only) {
    Rig r;
    // Boot sweep finds a stored sent message (stat 3, SUBMIT) and an unread one (stat 0).
    r.resp["AT+CMGL=4"] = L("+CMGL: 1,3,,23") + L("0011000B916407281553F80000AA0AE8329BFD4697D9EC37") +
                          L("+CMGL: 2,0,,28") + L(kHello) + L("OK");
    CHECK(r.bootToIdle());
    r.step(500);
    auto has = [&](const char* c) { return std::find(r.uart.cmds.begin(), r.uart.cmds.end(), c) != r.uart.cmds.end(); };
    CHECK(has("AT+CMGD=2"));
    CHECK(!has("AT+CMGD=1"));
    CHECK_EQ(r.sms.stored.size(), 1u);
}

TEST(same_index_listed_twice_is_deleted_once) {
    Rig r;
    // A second AT+CMGD for an index could delete a new SMS stored there after the first delete.
    r.resp["AT+CMGL=4"] = L("+CMGL: 3,0,,28") + L(kHello) + L("+CMGL: 3,0,,28") + L(kHello) + L("OK");
    CHECK(r.bootToIdle());
    r.step(500);
    CHECK_EQ(static_cast<long>(std::count(r.uart.cmds.begin(), r.uart.cmds.end(), std::string("AT+CMGD=3"))), 1L);
}

TEST(undecodable_pdu_is_stored_raw_then_deleted) {  // D20
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CMGR=4"] = L("+CMGR: 0,,4") + L("0002AABBCC") + L("OK");  // TP-MTI 2: not a DELIVER
    r.feed(L("+CMTI: \"SM\",4"));
    r.step(500);
    const long store = r.tr.find("STORE");
    CHECK(store >= 0 && r.tr.find("TX AT+CMGD=4") > store);  // stored first, then deleted
    auto ev = r.events.of(ModemEvent::Type::SmsReceived);
    CHECK(ev.size() == 1 && ev[0].warning == Warning::SmsUndecodable && ev[0].text.empty());
    CHECK(r.events.hasWarning(Warning::SmsUndecodable));
    CHECK_EQ(r.sms.stored.size(), 1u);
    if (!r.sms.stored.empty()) {
        CHECK(r.sms.stored[0].undecodable);
        CHECK_EQ(r.sms.stored[0].raw_pdu_hex, std::string("0002AABBCC"));
    }
    CHECK(std::find(r.uart.cmds.begin(), r.uart.cmds.end(), "AT+CMGD=4") != r.uart.cmds.end());
}

TEST(undecodable_pdu_stays_on_the_sim_when_the_store_fails) {  // D20 + D14
    Rig r;
    CHECK(r.bootToIdle());
    r.sms.ok = false;
    r.resp["AT+CMGR=4"] = L("+CMGR: 0,,4") + L("0002AABBCC") + L("OK");
    r.feed(L("+CMTI: \"SM\",4"));
    r.step(500);
    CHECK_EQ(r.sms.calls, 1);
    CHECK(std::find(r.uart.cmds.begin(), r.uart.cmds.end(), "AT+CMGD=4") == r.uart.cmds.end());
    CHECK_EQ(r.events.of(ModemEvent::Type::SmsStoreFailed).size(), 1u);
}

TEST(header_without_pdu_line_stores_nothing) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CMGR=5"] = L("+CMGR: 0,,28") + L("OK");
    r.feed(L("+CMTI: \"SM\",5"));
    r.step(500);
    CHECK_EQ(r.sms.calls, 0);
    CHECK(std::find(r.uart.cmds.begin(), r.uart.cmds.end(), "AT+CMGD=5") == r.uart.cmds.end());
}

TEST(stored_outgoing_message_at_a_cmti_index_is_left_alone) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CMGR=6"] = L("+CMGR: 3,,23") + L("0011000B916407281553F80000AA0AE8329BFD4697D9EC37") + L("OK");
    r.feed(L("+CMTI: \"SM\",6"));
    r.step(500);
    CHECK_EQ(r.sms.calls, 0);
    CHECK(std::find(r.uart.cmds.begin(), r.uart.cmds.end(), "AT+CMGD=6") == r.uart.cmds.end());
}

TEST(cmti_while_booting_is_left_to_the_sweep) {
    Rig r;
    r.resp["AT+CMGL=4"] = L("+CMGL: 3,0,,28") + L(kHello) + L("OK");
    // The URC arrives in the middle of the init sequence, before AT+CMGF? has run.
    r.resp["AT+CPIN?"] = L("+CMTI: \"SM\",3") + L("+CPIN: READY") + L("OK");
    r.m->start();
    r.step(5000);
    CHECK(r.m->state() == ModemState::Idle);
    CHECK(std::find(r.uart.cmds.begin(), r.uart.cmds.end(), "AT+CMGR=3") == r.uart.cmds.end());
    CHECK_EQ(r.sms.stored.size(), 1u);  // picked up by the post-registration AT+CMGL=4
}

TEST(cmti_for_another_storage_is_reported) {
    Rig r;
    CHECK(r.bootToIdle());
    const size_t mark = r.uart.cmds.size();
    r.feed(L("+CMTI: \"ME\",2"));  // <mem1> is "SM"
    r.step(500);
    CHECK(r.events.hasWarning(Warning::SmsStorageMismatch));
    CHECK(r.cmdsFrom(mark) == std::vector<std::string>{"AT+CMGL=4"});  // swept, never AT+CMGR=2 on the wrong store
}

// ---- cell broadcast (D19) ------------------------------------------------------------------------------------------

namespace {
// [GEN] see test_cbs.cpp: one-page GSM 7-bit broadcast, id 999, serial 5235, "Prova di allerta: restare a casa.".
const char* kCbPage =
    "523503E70F1150F9DB1E0691D3A0309B5D96D3C33A90BC3CA787E5655018340ECFC3AE46A3D168341A8D46A3D168341A8D46A3D16834"
    "1A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100";
}  // namespace

TEST(cell_broadcast_reported_once_with_its_identifier) {
    Rig r;
    CHECK(r.bootToIdle());
    auto cfgev = r.events.of(ModemEvent::Type::CellBroadcastConfig);
    CHECK(cfgev.size() == 1 && cfgev[0].value == 1);
    r.feed(L("+CBM: 88") + L(kCbPage));  // §9.2.9: "+CBM: <length><CR><LF><pdu>"
    auto ev = r.events.of(ModemEvent::Type::CellBroadcast);
    CHECK_EQ(ev.size(), 1u);
    if (!ev.empty()) {
        CHECK_EQ(ev[0].cb_message_id, 999);
        CHECK_EQ(ev[0].cb_serial, 0x5235);
        CHECK_EQ(ev[0].text, std::string("Prova di allerta: restare a casa."));
        CHECK(!ev[0].cb_public_warning);  // 999 is outside the default public warning ranges (TS 23.041)
        CHECK(!ev[0].flag);
    }
    r.feed(L("+CBM: 88") + L(kCbPage));  // repeated broadcast
    CHECK_EQ(r.events.of(ModemEvent::Type::CellBroadcast).size(), 1u);
    CHECK(noForbidden(r));
}

TEST(cell_broadcast_warning_ranges_are_configuration) {
    ModemConfig cfg;
    cfg.cb_warning_ids = {{990, 1000}};  // test data only: the real ranges must come from a cited source
    Rig r(nullptr, cfg);
    CHECK(r.bootToIdle());
    r.feed(L("+CBM: 88") + L(kCbPage));
    auto ev = r.events.of(ModemEvent::Type::CellBroadcast);
    CHECK(ev.size() == 1 && ev[0].cb_public_warning);
}

TEST(cell_broadcast_default_ranges_follow_ts23041) {
    // EU-Alert level 1 (4370) is a displayed public warning; the geo-fencing trigger (4400) is not.
    Rig r;
    CHECK(r.bootToIdle());
    for (uint16_t id : {uint16_t(4370), uint16_t(4400)}) {
        std::string page = kCbPage;
        char mid[5];
        std::snprintf(mid, sizeof mid, "%04X", unsigned(id));
        page.replace(4, 4, mid);  // octets 3-4 of the page = message identifier (TS 23.041 §9.4.1.2)
        page.replace(0, 4, id == 4370 ? "6001" : "6002");  // distinct serial numbers, so no repeat suppression
        r.feed(L("+CBM: 88") + L(page));
    }
    auto ev = r.events.of(ModemEvent::Type::CellBroadcast);
    CHECK_EQ(ev.size(), 2u);
    if (ev.size() == 2) {
        CHECK(ev[0].cb_public_warning);
        CHECK_EQ(int(ev[0].cb_warning_class), int(WarningClass::Level1));
        CHECK(!ev[1].cb_public_warning);
        CHECK_EQ(int(ev[1].cb_warning_class), int(WarningClass::GeoFenceTrigger));
    }
}

TEST(cell_broadcast_inside_a_command_response) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CSQ"] = L("+CSQ: 20,99") + L("+CBM: 88") + L(kCbPage) + L("OK");
    r.step(5 * 60 * 1000 + 1000, 100);
    CHECK_EQ(r.events.of(ModemEvent::Type::CellBroadcast).size(), 1u);
    auto sig = r.events.of(ModemEvent::Type::Signal);
    CHECK(!sig.empty() && sig.back().value == 20);
}

TEST(cell_broadcast_malformed) {
    Rig r;
    CHECK(r.bootToIdle());
    r.feed(L("+CBM: 88") + L("OK"));  // header without PDU: the OK is still an (unsolicited) line
    CHECK(r.events.hasWarning(Warning::CbmUndecodable));
    r.feed(L("+CBM: 87") + L(std::string(kCbPage).substr(0, 174)));
    r.feed(L("+CBM: 300") + L("00"));
    r.feed(L("+CBM: abc"));
    CHECK(r.events.of(ModemEvent::Type::CellBroadcast).empty());
    CHECK(r.m->state() == ModemState::Idle);
}

TEST(cell_broadcast_missing_page_reported_after_timeout) {
    Rig r;
    CHECK(r.bootToIdle());
    // [GEN] page 1 of 2 (test_cbs.cpp kCb4a).
    r.feed(L("+CBM: 88") +
           L("001004570112C6B47C4E07C1C3E7320BD468341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D1"
             "68341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100"));
    CHECK(r.events.of(ModemEvent::Type::CellBroadcast).empty());
    r.step(5 * 60 * 1000 + 1000, 1000);
    auto ev = r.events.of(ModemEvent::Type::CellBroadcast);
    CHECK(ev.size() == 1 && ev[0].flag && ev[0].cb_pages_present == 1 && ev[0].cb_pages_total == 2);
}

// ---- SMS send -----------------------------------------------------------------------------------------------------

TEST(send_single_sms_pdu_mode) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CMGS=23"] = "\r\n> ";
    r.hook = [](const std::string& c) -> std::optional<std::string> {
        if (c == "0011000B916407281553F80000A70AE8329BFD4697D9EC37^Z") return L("+CMGS: 46") + L("OK");  // §9.2.13
        return std::nullopt;
    };
    const size_t mark = r.uart.cmds.size();
    CHECK(r.m->sendSms("+46708251358", "hellohello", 77));
    r.step(500);
    CHECK(r.cmdsFrom(mark) ==
          (std::vector<std::string>{"AT+CMGS=23", "0011000B916407281553F80000A70AE8329BFD4697D9EC37^Z"}));
    auto ev = r.events.of(ModemEvent::Type::SmsSent);
    CHECK_EQ(ev.size(), 1u);
    if (!ev.empty()) {
        CHECK_EQ(ev[0].id, 77u);
        CHECK_EQ(ev[0].value2, 46);
    }
}

TEST(multipart_failure_stops_the_rest) {
    Rig r;
    CHECK(r.bootToIdle());
    r.hook = [](const std::string& c) -> std::optional<std::string> {
        if (c.rfind("AT+CMGS=", 0) == 0) return std::string("\r\n> ");
        if (c.find("^Z") != std::string::npos) return L("+CMS ERROR: 331");  // §28.4 331 = no network service
        return std::nullopt;
    };
    CHECK(r.m->sendSms("3331234567", std::string(200, 'x'), 5));
    r.step(500);
    const auto n = std::count_if(r.uart.cmds.begin(), r.uart.cmds.end(),
                                 [](const std::string& c) { return c.rfind("AT+CMGS=", 0) == 0; });
    CHECK_EQ(static_cast<long>(n), 1L);
    auto ev = r.events.of(ModemEvent::Type::SmsSendFailed);
    CHECK(ev.size() == 1 && ev[0].id == 5 && ev[0].value == 331);
}

TEST(multipart_success_reports_once) {
    Rig r;
    CHECK(r.bootToIdle());
    int mr = 10;
    r.hook = [&](const std::string& c) -> std::optional<std::string> {
        if (c.rfind("AT+CMGS=", 0) == 0) return std::string("\r\n> ");
        if (c.find("^Z") != std::string::npos) return L("+CMGS: " + std::to_string(mr++)) + L("OK");
        return std::nullopt;
    };
    CHECK(r.m->sendSms("3331234567", std::string(200, 'x'), 9));
    r.step(500);
    auto ev = r.events.of(ModemEvent::Type::SmsSent);
    CHECK(ev.size() == 1 && ev[0].value == 2 && ev[0].value2 == 11);
}

TEST(missing_prompt_cancels_with_esc) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CMGS=23"] = "";
    r.resp["<ESC>"] = L("OK");  // §9.2.13: "If cancel sending: OK"
    CHECK(r.m->sendSms("+46708251358", "hellohello", 3));
    r.step(6000);
    CHECK_EQ(r.uart.cmds.back(), std::string("<ESC>"));
    auto ev = r.events.of(ModemEvent::Type::SmsSendFailed);
    CHECK(ev.size() == 1 && ev[0].id == 3);
    // The OK of the cancel did not leak into the next command.
    CHECK(r.m->state() == ModemState::Idle);
}

TEST(send_refused_for_bad_input) {
    Rig r;
    CHECK(r.bootToIdle());
    const size_t mark = r.uart.cmds.size();
    CHECK(!r.m->sendSms("123;AT+CMGD=1,4", "x", 1));
    CHECK(!r.m->sendSms("123", "", 1));
    CHECK(!r.m->sendSms("123", std::string(153 * 9, 'x'), 1));  // > 8 parts
    r.step(100);
    CHECK(r.cmdsFrom(mark).empty());
}

// ---- calls --------------------------------------------------------------------------------------------------------

TEST(reject_mmi_and_command_injection) {
    Rig r;
    CHECK(r.bootToIdle());
    const size_t mark = r.uart.cmds.size();
    for (const char* number : {"*#06#", "*21*123#", "123;ATH", "123\rAT+CFUN=0", "112\nATH"}) {
        CHECK(!r.m->dial(number));
        CHECK(!r.m->sendSms(number, "test", 42));
    }
    r.step(300);
    CHECK(r.cmdsFrom(mark).empty());
}

TEST(emergency_112_refusal_is_reported_without_redial) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["ATD112;"] = L("ERROR");
    const size_t mark = r.uart.cmds.size();
    CHECK(r.m->dial("112"));
    r.step(5000, 50);
    auto commands = r.cmdsFrom(mark);
    CHECK_EQ(std::count(commands.begin(), commands.end(), "ATD112;"), 1);
    auto events = calls(r);
    CHECK(!events.empty() && events.back().call_phase == CallPhase::Ended &&
          events.back().end_reason == CallEndReason::Failed);
}

TEST(emergency_112_dials_without_a_sim_and_returns_to_no_sim) {  // D24
    Rig r;
    r.resp["AT+CPIN?"] = L("+CME ERROR: 10");
    r.m->start();
    r.step(5000);
    CHECK(r.m->state() == ModemState::NoSim);
    CHECK(!r.m->dial("3331234567"));  // ordinary numbers need a registered modem
    const size_t mark = r.uart.cmds.size();
    CHECK(r.m->dial("112"));
    CHECK(r.m->state() == ModemState::Outgoing);
    r.step(300);
    CHECK_EQ(r.cmdsFrom(mark).front(), std::string("ATD112;"));
    CHECK(r.m->hangUp());
    r.step(300);
    CHECK(r.m->state() == ModemState::NoSim);
}

TEST(emergency_112_dials_from_a_sim_error_and_returns_to_it) {  // review 2026-12-09
    Rig r;
    r.resp["AT+CPIN?"] = L("+CPIN: SIM PIN") + L("OK");
    r.m->start();
    r.step(5000);
    CHECK(r.m->state() == ModemState::Error);
    CHECK(!r.m->dial("3331234567"));
    const size_t mark = r.uart.cmds.size();
    CHECK(r.m->dial("112"));
    CHECK(r.m->state() == ModemState::Outgoing);
    r.step(300);
    CHECK_EQ(r.cmdsFrom(mark).front(), std::string("ATD112;"));
    CHECK(r.m->hangUp());
    r.step(300);
    CHECK(r.m->state() == ModemState::Error);
    CHECK(r.m->error() == ErrorReason::SimPinRequired);
    CHECK(r.m->msUntilNextWork() == UINT32_MAX);  // a SIM error is not retried
    CHECK(noForbidden(r));                        // and still no PIN entry
}

TEST(no_112_from_an_error_without_a_modem) {
    Rig r;
    r.powered = false;
    r.m->start();
    r.step(31000, 50);
    CHECK(r.m->error() == ErrorReason::BootTimeout);
    CHECK(!r.m->dial("112"));
}

TEST(unresponsive_modem_is_power_cycled_and_comes_back) {  // review 2026-12-09
    Rig r;
    CHECK(r.bootToIdle());
    r.hook = [](const std::string&) -> std::optional<std::string> { return std::string(); };  // silent
    CHECK(r.m->setVolume(1));
    CHECK(r.m->setVolume(2));
    CHECK(r.m->setVolume(3));
    for (int i = 0; i < 600 && r.m->state() != ModemState::Error; ++i) r.step(50, 50);
    CHECK(r.m->error() == ErrorReason::Unresponsive);
    const uint32_t wait = r.m->msUntilNextWork();
    CHECK(wait > 0 && wait <= r.cfg.error_retry_ms);
    r.hook = nullptr;  // the power cycle cures it
    r.step(r.cfg.error_retry_ms + r.cfg.restart_off_ms + 200, 50);
    CHECK(r.tr.find("RAIL OFF") >= 0);
    for (int i = 0; i < 200 && r.m->state() != ModemState::Idle; ++i) r.step(100);
    CHECK(r.m->state() == ModemState::Idle);
}

TEST(boot_timeout_retries_back_off) {
    Rig r;
    r.powered = false;
    r.m->start();
    r.step(31000, 50);
    CHECK(r.m->error() == ErrorReason::BootTimeout);
    const uint32_t first = r.m->msUntilNextWork();
    CHECK(first <= r.cfg.error_retry_ms);
    // Second failure: the wait doubles.
    r.step(r.cfg.error_retry_ms + r.cfg.restart_off_ms + r.cfg.boot_timeout_ms + 2000, 50);
    CHECK(r.m->error() == ErrorReason::BootTimeout);
    const uint32_t second = r.m->msUntilNextWork();
    CHECK(second > r.cfg.error_retry_ms && second <= 2 * r.cfg.error_retry_ms);
    // powerOff() ends the retries.
    r.m->powerOff();
    CHECK(r.m->state() == ModemState::Off);
    CHECK(r.m->msUntilNextWork() == UINT32_MAX);
}

TEST(cmux_is_entered_right_after_the_base_init_when_configured) {  // D24
    ModemConfig c;
    c.cmux = true;
    Rig r(nullptr, c);
    CHECK(r.bootToIdle());
    CHECK_EQ(r.uart.mux_entered, 1);
    const auto& cmds = r.uart.cmds;
    const auto at = std::find(cmds.begin(), cmds.end(), "AT+CMUX=0");
    CHECK(at != cmds.end());
    CHECK(std::find(cmds.begin(), at, "AT+CMEE=1") != at);   // after ATE0 / AT+CMEE
    CHECK(std::find(cmds.begin(), at, "AT+CPIN?") == at);    // before everything else
}

TEST(cmux_refused_warns_and_keeps_going) {
    ModemConfig c;
    c.cmux = true;
    Rig r(nullptr, c);
    r.resp["AT+CMUX=0"] = L("ERROR");
    CHECK(r.bootToIdle());
    CHECK_EQ(r.uart.mux_entered, 0);
    bool warned = false;
    for (const auto& e : r.events.of(ModemEvent::Type::Warning)) warned |= e.warning == Warning::CmuxRefused;
    CHECK(warned);
}

TEST(cmux_without_transport_support_is_an_init_error) {
    ModemConfig c;
    c.cmux = true;
    Rig r(nullptr, c);
    r.uart.mux_ok = false;
    r.m->start();
    r.step(5000);
    CHECK(r.m->state() == ModemState::Error);
    CHECK(r.m->error() == ErrorReason::InitFailed);
}

TEST(no_cmux_by_default) {
    Rig r;
    CHECK(r.bootToIdle());
    CHECK_EQ(r.uart.mux_entered, 0);
    CHECK(std::find(r.uart.cmds.begin(), r.uart.cmds.end(), "AT+CMUX=0") == r.uart.cmds.end());
}

TEST(dial_validates_and_runs_a_call) {
    Rig r;
    CHECK(r.bootToIdle());
    const size_t mark = r.uart.cmds.size();
    CHECK(!r.m->dial("123;+CMGD=1,4"));
    CHECK(!r.m->dial("123\r"));
    CHECK(!r.m->dial("123\rAT+CPOF"));
    CHECK(!r.m->dial(""));
    r.step(100);
    CHECK(r.cmdsFrom(mark).empty());

    r.resp["AT+CLCC"] = L("+CLCC: 1,0,0,0,0,\"+393331234567\",145") + L("OK");
    CHECK(r.m->dial("+39 333 123 4567"));
    CHECK(r.m->state() == ModemState::Outgoing);
    r.step(300);
    CHECK_EQ(r.cmdsFrom(mark).front(), std::string("ATD+393331234567;"));  // §2.2.1 voice call
    CHECK(r.board.audio);
    r.feed(L("VOICE CALL: BEGIN"));  // §2.2.1
    CHECK(r.m->state() == ModemState::Active);
    CHECK(r.m->sendDtmf('5'));
    CHECK(!r.m->sendDtmf(';'));
    CHECK(r.m->setMute(true));
    CHECK(r.m->setVolume(9));
    r.step(300);
    const auto c = r.cmdsFrom(mark);
    CHECK(std::find(c.begin(), c.end(), "AT+VTS=5") != c.end());  // §7.2.14
    CHECK(std::find(c.begin(), c.end(), "AT+CMUT=1") != c.end());  // §7.2.19
    CHECK(std::find(c.begin(), c.end(), "AT+CLVL=5") != c.end());  // clamped to (0-5)
    r.step(3000);  // a few +CLCC polls during the call keep it active
    CHECK(r.m->state() == ModemState::Active);
    CHECK(r.m->hangUp());
    r.step(300);
    CHECK(r.m->state() == ModemState::Idle);
    CHECK(!r.board.audio);
    auto ev = calls(r);
    CHECK(!ev.empty() && ev.back().call_phase == CallPhase::Ended && ev.back().end_reason == CallEndReason::LocalHangup);
    CHECK(ev.back().value >= 3);
    const size_t ended = ev.size();
    r.feed(L("VOICE CALL: END: 000033"));  // §7.2.2: arrives after AT+CHUP's OK
    CHECK_EQ(calls(r).size(), ended);
    CHECK(noForbidden(r));
}

TEST(incoming_call_answered_then_remote_hangup) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CLCC"] = L("+CLCC: 1,1,4,0,0,\"+393331234567\",145") + L("OK");
    r.feed(L("RING"));
    CHECK(r.m->state() == ModemState::Incoming);
    r.feed(L("+CLIP: \"+393331234567\",145,,,,0"));
    auto ev = calls(r);
    CHECK(ev.size() == 2 && ev[1].call_phase == CallPhase::Incoming && ev[1].number == "+393331234567");
    r.feed(L("RING"));  // repeats every ~6 s (§2.2.2 note): no new event
    CHECK_EQ(calls(r).size(), 2u);
    r.resp["AT+CLCC"] = L("+CLCC: 1,1,0,0,0,\"+393331234567\",145") + L("OK");
    CHECK(r.m->answer());
    r.step(300);
    CHECK(r.tr.find("AUDIO ON") >= 0 && r.tr.find("AUDIO ON") < r.tr.find("TX ATA"));  // route before ATA
    CHECK(r.m->state() == ModemState::Active);
    r.feed(L("NO CARRIER"));
    CHECK(r.m->state() == ModemState::Idle);
    CHECK(!r.board.audio);
    CHECK(calls(r).back().end_reason == CallEndReason::Remote);
}

TEST(missed_call_detected_by_clcc) {
    Rig r;
    CHECK(r.bootToIdle());
    r.feed(L("RING"));
    r.feed(L("+CLIP: \"3331234567\",129,,,,0"));
    r.step(5000);  // caller gave up; +CLCC lists nothing (§7.2.6) → over after the grace period
    CHECK(r.m->state() == ModemState::Idle);
    auto ev = calls(r);
    CHECK(!ev.empty() && ev.back().end_reason == CallEndReason::Missed && ev.back().number == "3331234567");
}

TEST(rejecting_a_ringing_call) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CLCC"] = L("+CLCC: 1,1,4,0,0,\"3331234567\",129") + L("OK");
    r.feed(L("RING"));
    CHECK(r.m->hangUp());
    r.step(300);
    CHECK(calls(r).back().end_reason == CallEndReason::Rejected);
    CHECK(std::find(r.uart.cmds.begin(), r.uart.cmds.end(), "AT+CHUP") != r.uart.cmds.end());
}

TEST(hostile_caller_id_is_not_callable) {
    Rig r;
    CHECK(r.bootToIdle());
    r.feed(L("RING"));
    r.feed(L("+CLIP: \"123;AT+CMGD=1,4\",129,,,,0"));
    auto ev = calls(r);
    CHECK(!ev.empty() && ev.back().number.empty());
}

TEST(outgoing_busy_and_refused) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CLCC"] = L("+CLCC: 1,0,3,0,0,\"3331234567\",129") + L("OK");
    CHECK(r.m->dial("3331234567"));
    r.step(300);
    r.feed(L("BUSY"));
    CHECK(r.m->state() == ModemState::Idle);
    CHECK(calls(r).back().end_reason == CallEndReason::Busy);
    CHECK(!r.board.audio);
    r.resp["ATD3331234567;"] = L("+CME ERROR: 30");  // §28.3 30 = no network service
    CHECK(r.m->dial("3331234567"));
    r.step(300);
    CHECK(calls(r).back().end_reason == CallEndReason::Failed);
    CHECK(r.m->state() == ModemState::Idle);
}

TEST(clcc_drives_alerting_and_active) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CLCC"] = L("+CLCC: 1,0,3,0,0,\"3331234567\",129") + L("OK");  // alerting
    CHECK(r.m->dial("3331234567"));
    r.step(2500);
    CHECK(calls(r).back().call_phase == CallPhase::Alerting);
    r.resp["AT+CLCC"] = L("+CLCC: 1,0,0,0,0,\"3331234567\",129") + L("OK");  // answered, BEGIN URC lost
    r.step(2500);
    CHECK(r.m->state() == ModemState::Active);
    CHECK(calls(r).back().call_phase == CallPhase::Active);
}

TEST(hang_up_before_atd_is_sent) {
    Rig r;
    CHECK(r.bootToIdle());
    r.step(3000);  // asleep: DTR HIGH
    CHECK(r.uart.dtr);
    const size_t mark = r.uart.cmds.size();
    CHECK(r.m->dial("3331234567"));  // DTR goes LOW, ATD waits for the wake delay
    CHECK(r.m->hangUp());
    r.step(500);
    for (const std::string& c : r.cmdsFrom(mark)) CHECK(c.rfind("ATD", 0) != 0);
    CHECK(calls(r).back().end_reason == CallEndReason::LocalHangup);
    CHECK(r.m->state() == ModemState::Idle);
}

// ---- sleep / DTR --------------------------------------------------------------------------------------------------

TEST(dtr_high_when_idle_and_low_before_talking) {
    Rig r;
    CHECK(r.bootToIdle());
    r.step(2500);
    CHECK(r.uart.dtr);  // idle 2 s after the last activity
    const size_t mark = r.uart.cmds.size();
    const size_t tr_mark = r.tr.ev.size();
    r.resp["AT+CMGS=23"] = "\r\n> ";
    CHECK(r.m->sendSms("+46708251358", "hellohello", 1));
    CHECK(!r.uart.dtr);
    CHECK(r.cmdsFrom(mark).empty());  // not before the wake delay
    r.step(50);
    CHECK(r.cmdsFrom(mark).empty());
    r.step(100);
    CHECK(!r.cmdsFrom(mark).empty());
    CHECK_EQ(r.tr.find("DTR LOW", tr_mark) + 1, r.tr.find("TX AT+CMGS=23", tr_mark));
}

TEST(dtr_stays_low_during_a_call) {
    Rig r;
    CHECK(r.bootToIdle());
    r.resp["AT+CLCC"] = L("+CLCC: 1,0,0,0,0,\"3331234567\",129") + L("OK");
    CHECK(r.m->dial("3331234567"));
    r.step(100);
    r.feed(L("VOICE CALL: BEGIN"));
    const size_t tr_mark = r.tr.ev.size();
    r.step(20000, 50);
    CHECK_EQ(r.tr.find("DTR HIGH", tr_mark), -1L);
}

TEST(hold_awake_wakes_and_keeps_dtr_low_for_the_data_dlci) {
    Rig r;
    CHECK(r.bootToIdle());
    r.step(2500);
    CHECK(r.uart.dtr);                // asleep
    CHECK(!r.m->holdAwake(true));     // DTR LOW now, not usable before the wake delay
    CHECK(!r.uart.dtr);
    r.step(150);
    CHECK(r.m->holdAwake(true));      // awake
    const size_t tr_mark = r.tr.ev.size();
    r.step(20000, 50);
    CHECK_EQ(r.tr.find("DTR HIGH", tr_mark), -1L);  // held: no sleep while PPP / data DLCI commands run
    CHECK(!r.m->holdAwake(false));
    r.step(2500);
    CHECK(r.uart.dtr);                // released: sleeps again after the idle time
}

TEST(no_dtr_sleep_without_csclk) {
    Rig r;
    r.resp["AT+CSCLK=1"] = L("ERROR");
    CHECK(r.bootToIdle());
    r.step(5000);
    CHECK(!r.uart.dtr);
}

TEST(ri_storm_warning) {
    Rig r;
    CHECK(r.bootToIdle());
    for (int i = 0; i < 40; ++i) r.m->onRingIndicator();
    int n = 0;
    for (const ModemEvent& e : r.events.ev)
        if (e.type == ModemEvent::Type::Warning && e.warning == Warning::RiStorm) ++n;
    CHECK_EQ(n, 1);
}

// ---- robustness ---------------------------------------------------------------------------------------------------

TEST(urc_inside_a_response_and_unsolicited_ok) {
    Rig r;
    CHECK(r.bootToIdle());
    r.feed(L("OK"));  // unsolicited OK: ignored
    r.feed(L("ERROR"));
    CHECK(r.m->state() == ModemState::Idle);
    r.resp["AT+CMGR=5"] = L("+CMGR: 0,,28") + L(kHello) + L("OK");
    r.resp["AT+CSQ"] = L("+CSQ: 20,99") + L("+CMTI: \"SM\",5") + L("OK");
    r.step(5 * 60 * 1000 + 1000, 100);  // next CSQ poll
    CHECK_EQ(r.sms.stored.size(), 1u);
    auto sig = r.events.of(ModemEvent::Type::Signal);
    CHECK(!sig.empty() && sig.back().value == 20);
}

TEST(overlong_line_does_not_break_the_stream) {
    Rig r;
    CHECK(r.bootToIdle());
    r.feed("\r\n" + std::string(2000, 'A') + "OK\r\n");
    CHECK(r.m->droppedLines() >= 1);
    r.resp["AT+CMGR=3"] = L("+CMGR: 0,,28") + L(kHello) + L("OK");
    r.feed(L("+CMTI: \"SM\",3"));
    r.step(500);
    CHECK_EQ(r.sms.stored.size(), 1u);
}

TEST(three_timeouts_make_the_modem_unresponsive) {
    Rig r;
    CHECK(r.bootToIdle());
    r.hook = [](const std::string&) -> std::optional<std::string> { return std::string(); };  // silent
    CHECK(r.m->setVolume(1));
    CHECK(r.m->setVolume(2));
    CHECK(r.m->setVolume(3));
    r.step(30000, 50);
    CHECK(r.m->state() == ModemState::Error);
    CHECK(r.m->error() == ErrorReason::Unresponsive);
}

TEST(power_off_uses_cpof_then_cuts_the_rail) {
    Rig r;
    CHECK(r.bootToIdle());
    r.m->powerOff();
    r.step(300);
    CHECK_EQ(r.uart.cmds.back(), std::string("AT+CPOF"));  // §3.2.5
    CHECK(r.m->state() == ModemState::Off);
    CHECK(!r.board.rail);
    CHECK(r.tr.find("TX AT+CPOF") < r.tr.find("RAIL OFF"));
    r.feed(L("RING"));  // noise with the rail off
    CHECK(r.m->state() == ModemState::Off);
}

TEST(volume_unsupported_without_range) {
    Rig r;
    r.resp["AT+CLVL=?"] = L("ERROR");
    CHECK(r.bootToIdle());
    CHECK(!r.m->setVolume(3));
    CHECK(r.events.hasWarning(Warning::VolumeUnsupported));
}

TEST(next_work_estimate) {
    Rig r;
    CHECK(r.m->msUntilNextWork() == UINT32_MAX);  // off
    CHECK(r.bootToIdle());
    r.step(3000);
    const uint32_t w = r.m->msUntilNextWork();
    CHECK(w > 1000 && w <= r.cfg.csq_poll_ms);  // asleep: next is a poll
}

int main() { return bothy_test::runAll(); }
