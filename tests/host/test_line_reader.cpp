// ModemLineReader: framing, bounds, resync, SMS prompt.
#include <string>
#include <vector>

#include "ModemLineReader.h"
#include "check.h"

using bothy::modem::ModemLineReader;

namespace {

struct Collect : ModemLineReader::Sink {
    std::vector<std::string> lines;
    int prompts = 0;
    void onLine(std::string_view l) override { lines.emplace_back(l); }
    void onPrompt() override { ++prompts; lines.emplace_back("<PROMPT>"); }
};

void feed(ModemLineReader& r, Collect& c, const std::string& s) {
    r.push(reinterpret_cast<const uint8_t*>(s.data()), s.size(), c);
}

}  // namespace

TEST(splits_crlf_and_skips_empty_lines) {
    ModemLineReader r;
    Collect c;
    // Manual V1.09 §3.2.2 example response to AT+CSQ, framed <CR><LF>...<CR><LF>.
    feed(r, c, "\r\n+CSQ: 31,99\r\n\r\nOK\r\n");
    CHECK_EQ(c.lines.size(), 2u);
    CHECK_EQ(c.lines[0], std::string("+CSQ: 31,99"));
    CHECK_EQ(c.lines[1], std::string("OK"));
}

TEST(lines_split_across_pushes) {
    ModemLineReader r;
    Collect c;
    feed(r, c, "\r\n+CMTI: \"S");
    CHECK(c.lines.empty());
    feed(r, c, "M\",3\r");
    feed(r, c, "\n");
    CHECK_EQ(c.lines.size(), 1u);
    CHECK_EQ(c.lines[0], std::string("+CMTI: \"SM\",3"));
}

TEST(lone_cr_or_lf_terminate) {
    ModemLineReader r;
    Collect c;
    feed(r, c, "RING\rOK\nBUSY\r\r\n");
    CHECK_EQ(c.lines.size(), 3u);
    CHECK_EQ(c.lines[2], std::string("BUSY"));
}

TEST(overlong_line_dropped_whole_and_resyncs) {
    ModemLineReader r;
    Collect c;
    std::string big(ModemLineReader::kMaxLine + 100, 'A');
    big += "OK";  // the tail of an overlong line must never surface as "OK"
    feed(r, c, "\r\n" + big + "\r\nRING\r\n");
    CHECK_EQ(c.lines.size(), 1u);
    CHECK_EQ(c.lines[0], std::string("RING"));
    CHECK_EQ(r.droppedLines(), 1u);
}

TEST(line_of_exactly_max_is_kept) {
    ModemLineReader r;
    Collect c;
    const std::string exact(ModemLineReader::kMaxLine, 'B');
    feed(r, c, exact + "\r\n");
    CHECK_EQ(c.lines.size(), 1u);
    CHECK_EQ(c.lines[0].size(), ModemLineReader::kMaxLine);
    feed(r, c, exact + "C\r\n");  // one more byte: dropped
    CHECK_EQ(c.lines.size(), 1u);
}

TEST(prompt_only_when_armed) {
    ModemLineReader r;
    Collect c;
    feed(r, c, "\r\n> ");
    CHECK_EQ(c.prompts, 0);  // not armed: just text waiting for a terminator
    feed(r, c, "\r\n");
    CHECK_EQ(c.lines.size(), 1u);
    CHECK_EQ(c.lines[0], std::string("> "));

    r.expectPrompt(true);
    feed(r, c, "\r\n>");
    CHECK_EQ(c.prompts, 0);
    feed(r, c, " ");
    CHECK_EQ(c.prompts, 1);
    CHECK(!r.expectingPrompt());  // one-shot
    // After the prompt the PDU result follows normally.
    feed(r, c, "\r\n+CMGS: 46\r\n\r\nOK\r\n");
    CHECK_EQ(c.lines.back(), std::string("OK"));
}

TEST(nul_and_binary_bytes_stay_inside_the_line) {
    ModemLineReader r;
    Collect c;
    const uint8_t raw[] = {'+', 'C', 'L', 'I', 'P', ':', 0x00, 0xFF, 0x1A, '\r', '\n'};
    r.push(raw, sizeof raw, c);
    CHECK_EQ(c.lines.size(), 1u);
    CHECK_EQ(c.lines[0].size(), 9u);
}

int main() { return bothy_test::runAll(); }
