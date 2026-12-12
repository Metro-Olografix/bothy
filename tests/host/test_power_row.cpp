// Power log rows on the SD card (D38, src/power/PowerRow.h).
#include <string>

#include "check.h"
#include "power/PowerRow.h"

using namespace bothy::power;

namespace {
size_t columns(const char* s) {
    size_t n = 1;
    for (; *s; ++s) n += *s == ',';
    return n;
}
}  // namespace

TEST(row_has_the_header_columns) {
    PowerSample b;
    b.mv = 3987;
    b.ma_mean = -23;
    b.ma_min = -110;
    b.ma_max = -9;
    b.readings = 6;
    b.avg_ma = -21;
    b.rem_mah = 1234;
    b.soc = 88;
    b.temp_dc = 251;
    b.epd = 3;
    b.awake = 0x14;
    b.sleep_pct = 97;
    PowerState s;
    s.lora = true;
    s.modem = 3;
    s.gnss = true;
    s.cpu_mhz = 240;
    s.modem_sleep = true;
    s.sd = true;
    s.rails = 0x0817;
    char row[200];
    const size_t n = formatPowerRow(row, sizeof row, 3600, 1765400000, 't', b, s);
    CHECK(n > 0);
    CHECK_EQ(std::string(row),
             std::string("3600,1765400000,t,3987,-23,-110,-9,6,-21,1234,88,251,3,0,1,3,0,0,0,1,0,0,0,240,1,1,0,0817,14,97"));
    CHECK_EQ(columns(row), columns(kPowerHeader));
}

TEST(too_small_buffer) {
    char row[10];
    CHECK_EQ(formatPowerRow(row, sizeof row, 1, 0, 'b', PowerSample{}, PowerState{}), size_t(0));
}

TEST(current_stats_round_to_nearest) {
    CurrentStats c;
    PowerSample s;
    c.fill(s);
    CHECK_EQ(s.readings, 0);
    CHECK_EQ(s.ma_mean, 0);
    c.add(-10);
    c.add(-11);
    c.fill(s);
    CHECK_EQ(s.ma_mean, -11);  // -10.5 rounds away from zero
    CHECK_EQ(s.ma_min, -11);
    CHECK_EQ(s.ma_max, -10);
    c.add(400);  // USB plugged in mid-period: the max shows it
    c.fill(s);
    CHECK_EQ(s.readings, 3);
    CHECK_EQ(s.ma_max, 400);
    c.reset();
    c.fill(s);
    CHECK_EQ(s.readings, 0);
}

TEST(state_compare) {
    PowerState a, b;
    CHECK(a == b);
    b.front = 2;
    CHECK(a != b);
    b = a;
    b.rails = 0x0004;  // only the GNSS rail moved
    CHECK(a != b);
}

int main() { return bothy_test::runAll(); }
