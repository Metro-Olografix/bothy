// test_epd (docs/09 bring-up step 5): GDEQ031T10 e-paper full and partial refresh times, and the front light (GPIO41).
// Driver construction and init() arguments mirror LilyGO (docs/04; examples/keypad/keypad.ino display.init).
#include <Arduino.h>
#include <GxEPD2_BW.h>
#include <Fonts/FreeMonoBold9pt7b.h>
#include <SPI.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

namespace {
GxEPD2_BW<GxEPD2_310_GDEQ031T10, GxEPD2_310_GDEQ031T10::HEIGHT> display(
    GxEPD2_310_GDEQ031T10(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

uint32_t timedFull(const char* text) {
    const uint32_t t0 = millis();
    display.setFullWindow();
    display.firstPage();
    do {
        display.fillScreen(GxEPD_WHITE);
        display.setCursor(10, 40);
        display.print(text);
        display.drawRect(5, 5, display.width() - 10, display.height() - 10, GxEPD_BLACK);
    } while (display.nextPage());
    return millis() - t0;
}

uint32_t timedPartial(int n) {
    const int16_t x = 10, y = 80, w = 160, h = 30;
    const uint32_t t0 = millis();
    display.setPartialWindow(x, y, w, h);
    display.firstPage();
    do {
        display.fillScreen(GxEPD_WHITE);
        display.setCursor(x, y + 22);
        display.printf("partial %d", n);
    } while (display.nextPage());
    return millis() - t0;
}
}  // namespace

void setup() {
    banner("test_epd");
    prepareSharedSpiBus();  // LoRa and SD deselected: the bus is shared
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);
    // GxEPD2 1.5.5 init() writes DC and RST before pinMode(); Arduino 3.3 logs "IO n is not set as GPIO" (seen on the
    // device 2026-12-08). Configure them first.
    pinMode(EPD_DC, OUTPUT);
    digitalWrite(EPD_DC, HIGH);
    pinMode(EPD_RST, OUTPUT);
    digitalWrite(EPD_RST, HIGH);
    display.init(115200, true, 2, false);
    display.setRotation(0);
    display.setFont(&FreeMonoBold9pt7b);
    display.setTextColor(GxEPD_BLACK);
    Serial.printf("[epd] panel %dx%d\n", display.width(), display.height());

    // GxEPD2 budgets for this panel: full 1100 ms, partial 700 ms (docs/04). Actual times are measured here.
    Serial.printf("[epd] full refresh %lu ms (budget 1100)\n", (unsigned long)timedFull("Bothy test_epd"));
    for (int i = 1; i <= 5; ++i) Serial.printf("[epd] partial refresh %d: %lu ms (budget 700)\n", i,
                                               (unsigned long)timedPartial(i));
    Serial.printf("[epd] full refresh (ghosting cleanup) %lu ms\n", (unsigned long)timedFull("ghosting check"));
    display.hibernate();
    Serial.println("[epd] hibernated: the image must stay on screen with the panel off");

    pwmBegin(EPD_FRONTLIGHT_PWM);
    Serial.println("[epd] front light ramp 0 -> 255 -> 0 (watch for flicker or a minimum visible level)");
    for (int d = 0; d <= 255; d += 5) { pwmSet(EPD_FRONTLIGHT_PWM, uint8_t(d)); delay(20); }
    for (int d = 255; d >= 0; d -= 5) { pwmSet(EPD_FRONTLIGHT_PWM, uint8_t(d)); delay(20); }
    Serial.println("[test] test_epd: done");
}

void loop() { delay(1000); }
