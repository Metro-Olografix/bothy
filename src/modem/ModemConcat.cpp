#include "ModemConcat.h"

#include <algorithm>

namespace bothy::modem {

namespace {

bool expired(uint32_t now, uint32_t since, uint32_t timeout) { return static_cast<uint32_t>(now - since) >= timeout; }

uint64_t mix(uint64_t h, uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<uint8_t>(v >> (8 * i));
    return fnv1a64(b, sizeof b, h);
}

}  // namespace

AssembledSms ConcatAssembler::single(const SmsPdu& pdu, uint16_t sim_index, uint64_t pdu_hash) {
    AssembledSms m;
    m.sender = pdu.address;
    m.sender_alnum = pdu.address_alnum;
    m.binary = pdu.alphabet == SmsAlphabet::Data8 || pdu.compressed;
    m.flash = pdu.msg_class == 0;
    m.text = m.binary ? std::string() : pdu.text;
    m.data = pdu.data;
    m.scts = pdu.scts;
    if (pdu.concat.present) {
        // A part delivered on its own (message longer than max_parts): say which one it is.
        m.parts_total = pdu.concat.total;
        m.parts_present = 1;
        m.incomplete = pdu.concat.total > 1;
    }
    m.sim_indices.push_back(sim_index);
    m.dedup_key = pdu_hash;
    return m;
}

void ConcatAssembler::add(const SmsPdu& pdu, uint16_t sim_index, uint64_t pdu_hash, uint32_t now,
                          std::vector<AssembledSms>& ready) {
    if (!pdu.concat.present || pdu.concat.total <= 1 || pdu.concat.total > cfg_.max_parts || cfg_.slots == 0) {
        ready.push_back(single(pdu, sim_index, pdu_hash));
        return;
    }
    const SmsConcat& c = pdu.concat;
    auto it = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& s) {
        return s.ref == c.ref && s.ref16 == c.ref16 && s.total == c.total && s.sender == pdu.address &&
               s.sender_alnum == pdu.address_alnum;
    });
    if (it == slots_.end()) {
        if (slots_.size() >= cfg_.slots) {
            // Full: deliver the slot that was touched least recently, incomplete, to make room.
            auto oldest = std::min_element(slots_.begin(), slots_.end(), [&](const Slot& a, const Slot& b) {
                return static_cast<uint32_t>(now - a.last_ms) > static_cast<uint32_t>(now - b.last_ms);
            });
            ready.push_back(finish(*oldest));
            slots_.erase(oldest);
        }
        Slot s;
        s.sender = pdu.address;
        s.sender_alnum = pdu.address_alnum;
        s.ref16 = c.ref16;
        s.ref = c.ref;
        s.total = c.total;
        s.parts.resize(c.total);
        s.created_ms = now;
        slots_.push_back(std::move(s));
        it = slots_.end() - 1;
    }
    Slot& s = *it;
    s.last_ms = now;
    if (std::find(s.sim_indices.begin(), s.sim_indices.end(), sim_index) == s.sim_indices.end())
        s.sim_indices.push_back(sim_index);
    Part& p = s.parts[c.seq - 1];  // 1 <= seq <= total, checked by the decoder
    if (p.have) return;            // duplicate part (same or another SIM index): keep the first copy
    p.have = true;
    p.text = pdu.text;
    p.data = pdu.data;
    p.scts = pdu.scts;
    p.hash = pdu_hash;
    if (pdu.alphabet == SmsAlphabet::Data8 || pdu.compressed) s.binary = true;
    if (pdu.msg_class == 0) s.flash = true;
    if (std::all_of(s.parts.begin(), s.parts.end(), [](const Part& q) { return q.have; })) {
        ready.push_back(finish(s));
        slots_.erase(it);
    }
}

AssembledSms ConcatAssembler::finish(Slot& s) const {
    AssembledSms m;
    m.sender = s.sender;
    m.sender_alnum = s.sender_alnum;
    m.binary = s.binary;
    m.flash = s.flash;
    m.parts_total = s.total;
    m.parts_present = 0;
    uint64_t key = 0xcbf29ce484222325ULL;
    for (const Part& p : s.parts) {
        if (p.have) {
            if (m.parts_present == 0) m.scts = p.scts;
            ++m.parts_present;
            if (!m.binary) m.text += p.text;
            m.data += p.data;
            key = mix(key, p.hash);
        } else {
            if (!m.binary) m.text += "[...]";
            key = mix(key, 0);
        }
    }
    m.incomplete = m.parts_present < m.parts_total;
    m.sim_indices = s.sim_indices;
    m.dedup_key = key;
    return m;
}

void ConcatAssembler::expire(uint32_t now, std::vector<AssembledSms>& ready) {
    for (auto it = slots_.begin(); it != slots_.end();) {
        if (expired(now, it->last_ms, cfg_.timeout_ms)) {
            ready.push_back(finish(*it));
            it = slots_.erase(it);
        } else {
            ++it;
        }
    }
}

void ConcatAssembler::flush(std::vector<AssembledSms>& ready) {
    for (Slot& s : slots_) ready.push_back(finish(s));
    slots_.clear();
}

bool ConcatAssembler::holdsIndex(uint16_t sim_index) const {
    for (const Slot& s : slots_)
        if (std::find(s.sim_indices.begin(), s.sim_indices.end(), sim_index) != s.sim_indices.end()) return true;
    return false;
}

bool ConcatAssembler::nextDeadline(uint32_t& at) const {
    if (slots_.empty()) return false;
    bool first = true;
    for (const Slot& s : slots_) {
        const uint32_t d = s.last_ms + cfg_.timeout_ms;
        if (first || static_cast<int32_t>(d - at) < 0) at = d;
        first = false;
    }
    return true;
}

}  // namespace bothy::modem
