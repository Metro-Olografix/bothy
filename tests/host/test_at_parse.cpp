// AT response / URC grammars. Positive cases are the examples of the A76XX AT Command Manual V1.09 (section in each
// test) and lines that Meck (ModemManager.cpp) and LilyGO (factory.ino) handle on this board; negative cases are
// malformed or hostile lines.
#include <cstring>
#include <string>

#include "ModemAtParse.h"
#include "check.h"

using namespace bothy::modem::at;

TEST(final_codes) {
    int32_t code;
    CHECK(classifyFinal("OK", false, code) == Final::Ok);
    CHECK(classifyFinal("ERROR", false, code) == Final::Error);
    CHECK(classifyFinal("+CME ERROR: 10", false, code) == Final::CmeError);
    CHECK_EQ(code, 10);
    CHECK(classifyFinal("+CMS ERROR: 304", false, code) == Final::CmsError);  // §28.4 example
    CHECK_EQ(code, 304);
    CHECK(classifyFinal("+CME ERROR: SIM failure", false, code) == Final::CmeError);  // §28.3 verbose example
    CHECK_EQ(code, -1);
    CHECK(classifyFinal("NO CARRIER", false, code) == Final::None);  // URC unless ATD/ATA is pending
    CHECK(classifyFinal("NO CARRIER", true, code) == Final::NoCarrier);
    CHECK(classifyFinal("BUSY", true, code) == Final::Busy);
    CHECK(classifyFinal("OKAY", false, code) == Final::None);
    CHECK(classifyFinal(" OK", false, code) == Final::None);
}

TEST(clip) {
    Clip c;
    CHECK(parseClip("+CLIP: \"+61412345678\",145,,,,0", c));  // Meck's comment
    CHECK_EQ(std::string(c.number), std::string("+61412345678"));
    CHECK_EQ(c.type, 145);
    CHECK_EQ(c.validity, 0);
    CHECK(parseClip("+CLIP: \"\",128,,,,1", c));  // withheld
    CHECK_EQ(std::string(c.number), std::string(""));
    CHECK_EQ(c.validity, 1);
    CHECK(parseClip("+CLIP: \"3331234567\",129", c));
    CHECK_EQ(c.validity, -1);
    // Hostile / malformed
    CHECK(!parseClip("+CLIP: \"123", c));                                   // unterminated quote
    CHECK(!parseClip("+CLIP: \"123\"x,129", c));                             // junk after quote
    CHECK(!parseClip("+CLIP: \"123456789012345678901234567890123\",129", c));  // 33 chars > cap
    CHECK(!parseClip("+CLIP: 123,129", c));                                  // number must be quoted
    CHECK(!parseClip("+CLIP: \"1\",999", c));                                // type out of range
}

TEST(clcc) {
    Clcc c;
    // §7.2.6 examples (note the spaces) and LilyGO's format.
    CHECK(parseClcc("+CLCC: 1, 0, 0, 0, 0, \"13883113271\", 129, \"\",,0", c));
    CHECK_EQ(c.id, 1);
    CHECK_EQ(c.stat, 0);
    CHECK_EQ(std::string(c.number), std::string("13883113271"));
    CHECK_EQ(c.type, 129);
    CHECK(parseClcc("+CLCC: 1, 0, 0, 0, 0, \"13883113271\", 129, \"\"", c));
    CHECK(parseClcc("+CLCC: 2,1,4,0,0,\"+393331234567\",145", c));
    CHECK_EQ(c.dir, 1);
    CHECK_EQ(c.stat, 4);
    CHECK(parseClcc("+CLCC: 1,0,2,0,0", c));
    CHECK(!parseClcc("+CLCC: 1,0,7,0,0", c));  // stat 7 undefined
    CHECK(!parseClcc("+CLCC: 1,0", c));
    CHECK(!parseClcc("+CLCC: a,0,0,0,0", c));
    CHECK(!parseClcc("+CLCC: 1,0,0,0,0,13883113271,129", c));  // unquoted number
}

TEST(cmti_cmgr_cmgl_cmgs) {
    Cmti m;
    CHECK(parseCmti("+CMTI: \"SM\",3", m));  // §9.2.9 <mem3>,<index>
    CHECK_EQ(std::string(m.mem), std::string("SM"));
    CHECK_EQ(m.index, 3);
    CHECK(!parseCmti("+CMTI: \"SMXX\",3", m));  // storage name too long
    CHECK(!parseCmti("+CMTI: \"SM\",-1", m));
    CHECK(!parseCmti("+CMTI: \"SM\",3,4", m));

    SmsHeader h;
    CHECK(parseCmgrHeader("+CMGR: 0,,23", h));  // §9.2.12 PDU form: <stat>,[<alpha>],<length>
    CHECK_EQ(h.stat, 0);
    CHECK_EQ(h.length, 23);
    CHECK(parseCmgrHeader("+CMGR: 1,\"Mum\",40", h));
    CHECK(!parseCmgrHeader("+CMGR: \"REC UNREAD\",\"+10011\",,\"14/01/01,02:14:36+08\"", h));  // text mode: refused
    CHECK(!parseCmgrHeader("+CMGR: 0,,0", h));
    CHECK(!parseCmgrHeader("+CMGR: 0,,256", h));
    CHECK(parseCmglHeader("+CMGL: 4,1,,25", h));  // §9.2.11 PDU form
    CHECK_EQ(h.index, 4);
    CHECK_EQ(h.stat, 1);
    CHECK(!parseCmglHeader("+CMGL: 1,\"STO UNSENT\",\"+10011\",,,145,4", h));  // §9.2.11 text-mode example

    int32_t mr;
    CHECK(parseCmgs("+CMGS: 46", mr));  // §9.2.13 example
    CHECK_EQ(mr, 46);
    CHECK(!parseCmgs("+CMGS: 256", mr));
}

TEST(registration) {
    Reg r;
    CHECK(parseCreg("+CREG: 0,1", r));  // §4.2.1 read example
    CHECK_EQ(r.stat, 1);
    CHECK(parseCreg("+CREG: 5", r));  // URC, n=1
    CHECK_EQ(r.stat, 5);
    CHECK(parseCreg("+CREG: 1,\"00C3\",\"1A2B\"", r));  // URC, n=2: <stat>,<lac>,<ci>
    CHECK_EQ(r.stat, 1);
    CHECK(parseCreg("+CREG: 2,1,\"00C3\",\"1A2B\"", r));  // read, n=2
    CHECK_EQ(r.stat, 1);
    CHECK(parseCereg("+CEREG: 0,1", r));  // §5.2.2
    CHECK(parseCereg("+CEREG: 1,\"00C3\",\"0012ABCD\",7", r));
    CHECK_EQ(r.stat, 1);
    CHECK(!parseCreg("+CREG: 12", r));
    CHECK(!parseCreg("+CREG: 3,1", r));  // read form with n=3 does not exist
    CHECK(!parseCreg("+CREG:", r));
}

TEST(cpin_csq_cops_iccid_imsi) {
    PinState p;
    CHECK(parseCpin("+CPIN: READY", p) && p == PinState::Ready);  // §6.2.2 example
    CHECK(parseCpin("+CPIN: SIM PIN", p) && p == PinState::SimPin);
    CHECK(parseCpin("+CPIN: SIM PUK", p) && p == PinState::SimPuk);
    CHECK(parseCpin("+CPIN: SOMETHING", p) && p == PinState::Other);
    CHECK(!parseCpin("+CPIN:", p));

    int32_t rssi, ber;
    CHECK(parseCsq("+CSQ: 31,99", rssi, ber));  // §3.2.2 example
    CHECK_EQ(rssi, 31);
    CHECK(parseCsq("+CSQ: 99,99", rssi, ber));
    CHECK(!parseCsq("+CSQ: 32,99", rssi, ber));
    CHECK(!parseCsq("+CSQ: 31", rssi, ber));

    Cops o;
    CHECK(parseCops("+COPS: 0,2,\"46001\",7", o));  // §4.2.2 example
    CHECK_EQ(std::string(o.oper), std::string("46001"));
    CHECK_EQ(o.act, 7);
    CHECK(parseCops("+COPS: 0", o));
    CHECK(!parseCops("+COPS: 0,0,\"An operator name that is far too long to fit\",7", o));

    char buf[24];
    CHECK(parseIccid("+ICCID: 89860318760238610932", buf, sizeof buf));  // §6.2.1 example
    CHECK_EQ(std::string(buf), std::string("89860318760238610932"));
    CHECK(!parseIccid("+ICCID: 8986;AT+CMGD", buf, sizeof buf));
    CHECK(!parseIccid("+CICCID: 89860318760238610932", buf, sizeof buf));
    char imsi[16];
    CHECK(parseImsi("460010222028133", imsi, sizeof imsi));  // §6.2.5 example
    CHECK(!parseImsi("4600102220281339", imsi, sizeof imsi));
    CHECK(!parseImsi("RING", imsi, sizeof imsi));
}

TEST(clock_lines) {
    DateTime d;
    CHECK(parseCclk("+CCLK: \"14/01/01,02:14:36+08\"", d));  // §3.2.10 example
    CHECK_EQ(d.yy, 14);
    CHECK_EQ(d.hh, 2);
    CHECK_EQ(d.tz_quarters, 8);
    CHECK(parseCclk("+CCLK: \"26/11/25,10:00:00-04\"", d));
    CHECK_EQ(d.tz_quarters, -4);
    CHECK(!parseCclk("+CCLK: \"26/13/25,10:00:00+04\"", d));
    CHECK(!parseCclk("+CCLK: \"26/11/25,10:00:00+97\"", d));
    CHECK(!parseCclk("+CCLK: 26/11/25,10:00:00+04", d));

    Ctzv z;
    CHECK(parseCtzv("+CTZV: +32", z));  // §4.2.13 examples
    CHECK_EQ(z.tz_quarters, 32);
    CHECK(!z.has_time);
    CHECK(parseCtzv("+CTZV: +32,1", z));
    CHECK_EQ(z.dst, 1);
    CHECK(parseCtzv("+CTZV: +32,08/12/09,17:00:00", z));
    CHECK(z.has_time);
    CHECK_EQ(z.utc.day, 9);
    CHECK_EQ(z.utc.hh, 17);
    CHECK(parseCtzv("+CTZV: +32,08/12/09,17:00:00,1", z));
    CHECK_EQ(z.dst, 1);
    CHECK(!parseCtzv("+CTZV: +32,08/12/09,17:00:00,1,9", z));
    CHECK(!parseCtzv("+CTZV: +200", z));
}

TEST(voice_call_urcs) {
    int32_t s;
    CHECK(parseVoiceCall("VOICE CALL: BEGIN", s) == VoiceCall::Begin);  // §2.2.1
    CHECK(parseVoiceCall("VOICE CALL: END: 000017", s) == VoiceCall::End);  // §2.2.3
    CHECK_EQ(s, 17);
    CHECK(parseVoiceCall("VOICE CALL: END: 010203", s) == VoiceCall::End);
    CHECK_EQ(s, 3723);
    CHECK(parseVoiceCall("VOICE CALL END: 000033", s) == VoiceCall::End);  // §7.2.2 note spelling
    CHECK_EQ(s, 33);
    CHECK(parseVoiceCall("VOICE CALL: END: 0:12", s) == VoiceCall::End);  // Meck's comment
    CHECK_EQ(s, 12);
    CHECK(parseVoiceCall("VOICE CALL: END", s) == VoiceCall::End);
    CHECK_EQ(s, -1);
    CHECK(parseVoiceCall("VOICE CALL: END: 99x", s) == VoiceCall::End);
    CHECK_EQ(s, -1);
    CHECK(parseVoiceCall("VOICE CALLING", s) == VoiceCall::None);
}

TEST(read_forms) {
    int32_t v = -1;
    CHECK(parseSingleInt("+CMGF: 0", "+CMGF:", v) && v == 0);  // §9.2.3 example
    CHECK(parseSingleInt("+CTZU: 0", "+CTZU:", v) && v == 0);  // §4.2.12 example
    CHECK(parseSingleInt("+CLIP: 1,1", "+CLIP:", v) && v == 1);  // §7.2.10 example
    int32_t c[5];
    CHECK(parseCnmi("+CNMI: 2,1,0,0,0", c));  // §9.2.9 example
    CHECK(c[0] == 2 && c[1] == 1 && c[4] == 0);
    CHECK(!parseCnmi("+CNMI: 2,1,0,0", c));
    Cpms m;
    CHECK(parseCpms("+CPMS: \"ME\", 0, 180,\"ME\", 0, 180,\"ME\", 0, 180", m));  // §9.2.2 example
    CHECK_EQ(std::string(m.mem1), std::string("ME"));
    CHECK_EQ(m.total1, 180);
    int32_t lo, hi;
    CHECK(parseRange("+CLVL: (0-5)", "+CLVL:", lo, hi) && lo == 0 && hi == 5);
    CHECK(!parseRange("+CLVL: (5-0)", "+CLVL:", lo, hi));
    CHECK(!parseRange("+CLVL: 3", "+CLVL:", lo, hi));
}

TEST(cell_broadcast_lines) {
    int32_t len;
    CHECK(parseCbmHeader("+CBM: 88", len) && len == 88);  // §9.2.9 PDU form "+CBM: <length>"
    CHECK(!parseCbmHeader("+CBM: 0", len));
    CHECK(!parseCbmHeader("+CBM: 256", len));
    CHECK(!parseCbmHeader("+CBM: 1,2,3,4,5", len));  // text-mode form is refused
    Cscb c;
    CHECK(parseCscb("+CSCB: 1,\"\",\"\"", c));  // §9.2.5 example
    CHECK_EQ(c.mode, 1);
    CHECK_EQ(std::string(c.mids), std::string(""));
    CHECK(parseCscb("+CSCB: 0,\"15-17,50,86\",\"\"", c));  // the shape of the §9.2.5 write example
    CHECK_EQ(std::string(c.mids), std::string("15-17,50,86"));
    CHECK(!parseCscb("+CSCB: 2,\"\",\"\"", c));
    CHECK(!parseCscb("+CSCB: 0,15,\"\"", c));
}

TEST(tokenizer_limits) {
    Field f[kMaxFields];
    size_t n;
    std::string many = "1";
    for (int i = 0; i < 20; ++i) many += ",1";
    CHECK(!splitFields(many, f, n));  // more than kMaxFields
    CHECK(splitFields("1,,\"a,b\",", f, n));
    CHECK_EQ(n, 4u);
    CHECK_EQ(std::string(f[2].text), std::string("a,b"));
    CHECK(f[3].empty());
    CHECK(!splitFields("1,a\"b", f, n));
    int32_t v;
    CHECK(!parseInt("1234567890", v));  // > 9 digits
    CHECK(!parseInt("+", v));
    CHECK(parseInt("-96", v) && v == -96);
}

int main() { return bothy_test::runAll(); }
