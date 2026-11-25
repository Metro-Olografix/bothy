// libFuzzer target: cell broadcast pages (3GPP TS 23.041 §9.4.1.2) and their reassembly / duplicate suppression.
// First byte: 0 → the rest is the hex line after "+CBM: 88"; otherwise the rest is a stream of
// [time step byte][88 page octets] records fed to one CbAssembler (small slots/table so eviction is reached).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "ModemCbs.h"
#include "ModemGsm7.h"

using namespace bothy::modem;

namespace {

void checkText(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        int32_t cp;
        if (!utf8::next(s, i, cp) || cp == 0) __builtin_trap();
    }
}

void checkPage(const CbPage& p) {
    checkText(p.text);
    if (p.page < 1 || p.page > p.pages || p.pages > 15) __builtin_trap();
    if (p.text.size() > 93 * 3) __builtin_trap();
    if (!p.language.empty() && p.language.size() != 2) __builtin_trap();
}

void checkMessage(const CbMessage& m) {
    checkText(m.text);
    if (m.pages_present > m.pages_total || m.pages_total > 15 || m.pages_present == 0) __builtin_trap();
    if (m.incomplete != (m.pages_present < m.pages_total)) __builtin_trap();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) return 0;
    CbPage page;
    if (data[0] % 2 == 0) {
        const std::string_view hex(reinterpret_cast<const char*>(data + 1), size - 1);
        if (decodeCbPage(hex, -1, page) == CbError::None) checkPage(page);
        return 0;
    }
    CbConfig cfg;
    cfg.slots = 2;
    cfg.dedup_entries = 3;
    cfg.timeout_ms = 1000;
    cfg.dedup_ms = 5000;
    CbAssembler a(cfg);
    std::vector<CbMessage> ready;
    uint32_t now = 0xFFFFF000u;  // crosses the 32-bit wrap
    for (size_t i = 1; i + 1 + kCbPageOctets <= size; i += 1 + kCbPageOctets) {
        now += data[i] * 37u;
        if (decodeCbPageBytes(data + i + 1, kCbPageOctets, page) == CbError::None) {
            checkPage(page);
            a.add(page, now, ready);
        }
        a.expire(now, ready);
        if (a.pending() > cfg.slots) __builtin_trap();
    }
    for (const CbMessage& m : ready) checkMessage(m);
    return 0;
}
