// ModemLineReader — bounded AT line reader (docs/13 §9 "AT parser hardening").
//
// Every byte from the modem is attacker-controlled (SMS sender, CLIP number, ...). The reader:
//  - splits on CR and/or LF (V.25ter: responses are framed <CR><LF>...<CR><LF>, manual V1.09 §1.4/§1.5) and drops
//    empty lines;
//  - keeps at most kMaxLine bytes per line; a longer line is dropped whole, and reading resynchronises at the next
//    CR/LF (the tail of an overlong line is never delivered as a line of its own);
//  - reports the SMS input prompt "> " (AT+CMGS in PDU mode, manual §9.2.13), which the modem sends without a
//    line terminator, but only while armed with expectPrompt(true) — otherwise "> " is ordinary text.
// It holds no pointers into caller memory; lines are handed out as string_views valid only during the callback.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bothy::modem {

class ModemLineReader {
public:
    static constexpr size_t kMaxLine = 512;

    class Sink {
    public:
        virtual ~Sink() = default;
        virtual void onLine(std::string_view line) = 0;
        virtual void onPrompt() = 0;
    };

    void push(const uint8_t* data, size_t len, Sink& sink);
    void expectPrompt(bool on) { expect_prompt_ = on; }
    bool expectingPrompt() const { return expect_prompt_; }
    void reset();

    uint32_t droppedLines() const { return dropped_; }

private:
    char buf_[kMaxLine];
    size_t len_ = 0;
    bool overflow_ = false;
    bool expect_prompt_ = false;
    uint32_t dropped_ = 0;
};

}  // namespace bothy::modem
