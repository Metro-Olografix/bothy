// Features — compile-time switches for scope the owner deferred (docs/16-decision-log.md, D1).
//
// LTE data (docs/14) and the messenger gateway (docs/15) are deferred: their UI is compiled but hidden while the flag
// is 0. Build with -DBOTHY_FEATURE_LTE_DATA=1 / -DBOTHY_FEATURE_GATEWAY=1 to look at the old proposals again.
#pragma once

#ifndef BOTHY_FEATURE_LTE_DATA
#define BOTHY_FEATURE_LTE_DATA 0  // mobile data, APN, Wi-Fi, Reticulum over LTE/TCP
#endif

#ifndef BOTHY_FEATURE_GATEWAY
#define BOTHY_FEATURE_GATEWAY 0  // Signal/Telegram/WhatsApp through an owner-run gateway
#endif
