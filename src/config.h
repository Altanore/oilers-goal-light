#pragma once
// ---------------------------------------------------------------------------
//  Oilers goal light - hardware and project settings
// ---------------------------------------------------------------------------
#ifndef FW_VERSION
#define FW_VERSION "0.0.0"           // set from the VERSION file at build time
#endif

// Where the lamp looks for updates (the repo must be PUBLIC for this to work)
#define GITHUB_REPO "Altanore/oilers-goal-light"

// Pins
#define PIN_STRIP 4                  // WS2812B data, through a 330 ohm resistor
#define PIN_RELAY 5                  // relay S (high = lamp on)
#define PIN_BTN_FX 6                 // LED effects button, to GND
#define PIN_BTN_LAMP 7               // lamp button, to GND
#define PIN_RGB 48                   // status LED on the ESP32 board
#ifndef PIN_TXLED
#define PIN_TXLED 43                 // small TX LED on the board (lights when LOW), backup for the RGB
#endif

#define LED_COUNT 20
#define MAX_MILLIAMPS 900            // the strip is dimmed automatically to stay under this

#define TEAM "EDM"
#define NHL_API "https://api-web.nhle.com/v1"
#define SETUP_AP "Oilers-Lamp-Setup"
#define HOSTNAME "oilers-lamp"       // http://oilers-lamp.local
#define DEFAULT_TZ "<ABT>6"          // Alberta: UTC-6 all year since 2026
#define DEFAULT_TZ_NAME "America/Edmonton"
