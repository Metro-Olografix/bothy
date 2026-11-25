// libFuzzer target: AT line reader + every response/URC grammar.
// The input is pushed through ModemLineReader in chunks (chunk sizes from the input itself, prompt mode toggled),
// and every resulting line goes through every parser.
#include <cstdint>
#include <string>
#include <string_view>

#include "ModemAtParse.h"
#include "ModemLineReader.h"
#include "ModemText.h"

using namespace bothy::modem;

namespace {

struct AllParsers : ModemLineReader::Sink {
    void onLine(std::string_view l) override {
        if (l.empty() || l.size() > ModemLineReader::kMaxLine) __builtin_trap();
        int32_t code, a, b;
        at::classifyFinal(l, true, code);
        at::Clip clip;
        if (at::parseClip(l, clip) && std::char_traits<char>::length(clip.number) >= sizeof clip.number) __builtin_trap();
        at::Clcc clcc;
        at::parseClcc(l, clcc);
        at::Cmti cmti;
        at::parseCmti(l, cmti);
        at::SmsHeader h;
        at::parseCmgrHeader(l, h);
        at::parseCmglHeader(l, h);
        at::parseCmgs(l, a);
        at::Reg r;
        at::parseCreg(l, r);
        at::parseCereg(l, r);
        at::PinState ps;
        at::parseCpin(l, ps);
        at::parseCsq(l, a, b);
        at::Cops cops;
        at::parseCops(l, cops);
        char buf[24];
        at::parseIccid(l, buf, sizeof buf);
        at::parseImsi(l, buf, 16);
        at::DateTime dt;
        at::parseCclk(l, dt);
        at::Ctzv z;
        at::parseCtzv(l, z);
        at::parseVoiceCall(l, a);
        at::parseSingleInt(l, "+CMGF:", a);
        int32_t v[5];
        at::parseCnmi(l, v);
        at::Cpms cpms;
        at::parseCpms(l, cpms);
        at::parseRange(l, "+CLVL:", a, b);
        at::parseCbmHeader(l, a);
        at::Cscb cscb;
        at::parseCscb(l, cscb);
        at::isBareInfo(l);
        at::isHexString(l);
        // Anything that passes number validation must be safe on an ATD line.
        std::string n;
        if (validateDialNumber(l, n)) {
            for (char c : n)
                if (!((c >= '0' && c <= '9') || c == '+' || c == '*' || c == '#')) __builtin_trap();
            if (n.size() > kMaxDialLength) __builtin_trap();
        }
        const std::string s = sanitizeForDisplay(l, 256);
        for (unsigned char c : s)
            if ((c < 0x20 && c != '\n') || c == 0x7F) __builtin_trap();
    }
    void onPrompt() override {}
};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    ModemLineReader reader;
    AllParsers sink;
    size_t i = 0;
    while (i < size) {
        const uint8_t ctl = data[i++];
        reader.expectPrompt((ctl & 0x80) != 0);
        size_t chunk = (ctl & 0x7F) + 1;
        if (chunk > size - i) chunk = size - i;
        reader.push(data + i, chunk, sink);
        i += chunk;
    }
    return 0;
}
