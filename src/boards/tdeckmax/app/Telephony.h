// Telephony — the modem task on the T-Deck Max (roadmap M3, AGENTS.md "telephony module").
//
// One FreeRTOS task owns UART1 (Serial1, GPIO10/11), RI (GPIO7) and DTR (GPIO8) and drives the portable core
// bothy::modem::Modem (src/modem, A6). The UI talks to it only through the calls below (from the UI task): requests
// go into a queue the task drains, events come back through drain(). Nothing here logs numbers or SMS text.
//
// Board glue (docs/01, docs/02): modem rail XL9555 P00, PWRKEY P10, call audio P12 + P06. SMS are stored on the SD
// card under SD_PATH_SMS before the core deletes them from the SIM (D14); without a card they stay on the SIM.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ModemEvents.h"

namespace bothy::hal {
class Xl9555;
}

namespace bothy::fw::phone {

// Start the modem task and power the modem up (D13: the phone starts at boot, unless the owner switched the modem
// off in Settings: NVS bothy_ui "modem"). `io` must have its safe defaults
// applied; from now on only the modem task drives P00/P10/P12/P06.
bool begin(hal::Xl9555& io);
bool running();
bool off();  // the modem is powered down (rail off): after setPower(false) the AT+CPOF went through
bool modemMaySleep();  // DTR is HIGH: with AT+CSCLK=1 the modem sleeps when idle (power log, D38). Any task.

// The ES8311 speaker path (voice notes) asks for the amplifier, XL9555 P06. Ignored while a cellular call owns it;
// the call hands it back when it ends. Any task.
void speaker(hal::Xl9555& io, bool on);

// UI task: events produced since the last call (copied out of the task's queue).
void drain(std::vector<modem::ModemEvent>& out);

// UI task: requests. They return false only if the queue is full or the task is not running; the core may still
// refuse them later (bad state), which shows up as events.
bool dial(const std::string& number);
bool answer();
bool hangUp();
bool dtmf(char digit);
bool setMute(bool mute);
bool setVolume(uint8_t level);
bool sendSms(const std::string& number, const std::string& text, uint32_t client_id);
bool setPower(bool on);  // kill switch (docs/13 §9): AT+CPOF + rail off / power up again

// D24 LTE data link, on demand (docs/14 §5): ATD*99# on the CMUX data DLCI, then PPP into lwIP (app/DataLink).
// Needs a registered modem. The link state is datalink::state().
bool dataUp();
bool dataDown();      // also cancels a dial in progress
bool askResolver();   // D43: datalink::askResolver() in the modem task
bool dataDialing();   // DNS query or ATD*99# in progress and not cancelled: datalink::state() is still Down. Any task.
// AT+CGDCONT on the data DLCI: set context 1's APN (NV write, owner-approved), or read all contexts when empty.
bool pdp(const std::string& apn);

}  // namespace bothy::fw::phone
