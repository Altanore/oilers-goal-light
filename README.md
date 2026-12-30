# Oilers goal light

A hockey-puck lamp base that flashes red when the Edmonton Oilers score. It runs on an ESP32-S3 and
gets scores from the NHL's public website. This is a fan project, not connected to the NHL or the Oilers.

## Setting it up

1. Plug the lamp in. The ring shows two slow blue dots.
2. On your phone, join the Wi-Fi network **Oilers-Lamp-Setup** and stay on it even if it says "no internet". If the setup page doesn't open by itself, turn off mobile data and open `http://192.168.4.1`.
3. Pick your home Wi-Fi (2.4 GHz) and type its password.
4. The page shows the lamp's address, like `http://192.168.1.50`. Put your phone back on your own Wi-Fi, open that
   address, and use your browser's "Add to Home screen". Easier names may work too, depending on your phone and router:
   `http://oilers-lamp.lan`, `http://oilers-lamp.local` or `http://oilers-lamp.home`.

If the address ever stops working, your router gave the lamp a new one. Look for `oilers-lamp` in the router's device
list, or open `http://oilers-lamp.local` on a computer. Reserving the address in the router prevents this.

Watching on an internet stream? Set **Stream delay** on the page so goals don't show before you see them.

## More than one lamp

Give each lamp a name, during setup or later on its page. "Basement" becomes `http://oilers-basement.lan` (or `.local`, `.home`).
Lamps on the same Wi-Fi find each other, list each other on their pages, and share scores so they light up together. Each
keeps its own settings, stream delay and skipped games.

Set them up one at a time. If a second lamp is waiting for setup nearby, it uses a longer Wi-Fi name such as
`Oilers-Lamp-Setup-4F2A`.

## Buttons

| Light button | |
|---|---|
| 1 press | Next mode: colour, animated, warm white, off. Stops a goal or win show. |
| 2 presses | Next colour or animation |
| 3 presses | Demo goal |
| Hold 2 seconds, let go when the ring lights up | Goal effects on or off |
| Hold 10 seconds, until the ring fills with white | Forget the Wi-Fi and set up again. Let go early to cancel. |

The other button switches the lamp on and off.

## Small light by the USB ports

| Light | Meaning |
|---|---|
| Green blink every 5 seconds | All good |
| Slow orange | Following a live game |
| Slow blue | Waiting for Wi-Fi setup |
| Fast purple | Updating, don't unplug |
| White | Starting up |
| 1 red blink | No Wi-Fi |
| 2 red blinks | Wi-Fi works, but no internet |
| 3 red blinks | NHL scores aren't answering |
| 4 red blinks | The NHL changed its data, so the lamp needs an update |
| 5 red blinks | Clock not set |
| 6 red blinks | An update failed, still running the old version |

If the RGB LED never lights, the board's **RGB** solder jumper is open. Bridge it with solder. The small TX LED
blinks the same error counts either way.

## Wiring

| ESP32-S3 pin | Goes to |
|---|---|
| 5Vin, GND | LM2596 output, set to 5.0 V first |
| GPIO4 | 330 Ω resistor, then LED strip DIN |
| GPIO5 | Relay S, with 10 kΩ from S to GND |
| GPIO6 | Light button, other leg to GND |
| GPIO7 | Lamp button, other leg to GND |

The strip and relay get 5 V straight from the LM2596. All grounds connect together.

## Installing the first time

Download `first-install.bin` from Releases and write it to address `0x0`. This also erases saved settings.

* **In Chrome or Edge:** open <https://espressif.github.io/esptool-js/>, connect, set the flash address to `0x0`, choose the file and press Program.
* **On Linux:** `pip install esptool`, then `esptool --chip esp32s3 write-flash 0x0 first-install.bin`

If the board isn't found, hold BOOT, tap RST, and let go of BOOT. Press RST when it finishes.

## Publishing an update

Change the code, raise the number in `VERSION` (for example `1.0.1`), and push to `main`. GitHub tests, builds and
publishes it. Lamps check twice a day and install between 3 and 6 in the morning, never near a game. If a new version
doesn't start properly, the lamp goes back to the old one by itself. The repo has to be public for lamps to see updates.

## Code

| File | What it does |
|---|---|
| `src/game_tracker.h` | Decides what counts as a goal, win or shootout |
| `src/nhl_parse.h` | Reads the NHL's data |
| `src/peers.h` | Lamp names and messages between lamps |
| `src/effects.h` | All LED animations |
| `src/schedule.h`, `src/button.h`, `src/ring.h` | Timers, button presses, what the ring shows |
| `src/net.cpp` | Wi-Fi, score checks, updates |
| `src/leds.cpp`, `src/web.cpp`, `src/main.cpp` | LED output, web server, everything else |
| `web/index.html` | The settings page. Try it with `python3 test/mock.py` |
| `test/test.cpp` | Tests that run on a computer |
