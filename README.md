# Aquarium HQ

A betta tank monitor that runs entirely on one ESP32-S3 touchscreen, the Guition
JC3248W535. It shows how the tank is doing, logs water tests, water changes and feedings,
keeps the history on the device, and serves a page to phones on the same Wi-Fi.
There is no cloud service, account or app to install.

| Home | Fish buddy | Trends | Log |
|---|---|---|---|
| ![Home screen: temperature, pH, ammonia, nitrite and nitrate](firmware/simulator/goldens/home_ok.png) | ![Fish buddy screen: a happy betta](firmware/simulator/goldens/buddy_ok.png) | ![Trends screen: 90 days of temperature](firmware/simulator/goldens/trends_temp_90d.png) | ![Log screen](firmware/simulator/goldens/log_ok.png) |

(Simulator screenshots with sample data.)

## Features
- **Tank status at a glance:** temperature, pH, ammonia, nitrite and nitrate, each marked OK,
  warning or alert.
- **Logging on the screen or a phone:** water tests, water changes, feeding, medication,
  filter maintenance and tank cleaning. Mistakes can be undone.
- **Trends:** charts over 7, 30 or 90 days.
- **Fish buddy:** a betta whose face shows how the tank is doing, for kids.
- **Kid mode:** the screen shows only the fish until a grown-up enters a PIN.
- **Temperature probe (optional):** a waterproof DS18B20, logged automatically. Pick its pin on
  the phone page.
- **Your data stays yours:** stored on the board or a microSD card, with CSV export and import.
- **Works without Wi-Fi:** Wi-Fi adds the clock, the phone page and updates without a cable.

## What you need
- A Guition JC3248W535 board (ESP32-S3, 16 MB flash, 8 MB PSRAM, 320x480 touchscreen)
- A USB-C cable that carries data, to install the firmware
- Optional: a microSD card; a DS18B20 probe with a 4.7k resistor

## Getting started
**[Install it from your browser](https://stevo2882.github.io/BettaVerse/)**: plug the board
into a computer, open that page in Chrome or Edge, and click **Install**. There is nothing to
download or build.

Then join the `AquariumHQ` hotspot from a phone (the screen shows its password), choose your
Wi-Fi and timezone, and open `http://aquarium.local`. Under **Names and temperature probe**,
name your tank and fish and, if you have a probe, pick the pin it's wired to.

**Updating:** download the `.bin` file from the
[latest release](https://github.com/stevo2882/BettaVerse/releases/latest) and pick it under
**Firmware update** on the phone page. Your readings and settings stay. Coming from your own
build with names or a probe pin in `config.h`? Press **Save** under **Names and temperature
probe** once first, so they're kept on the board.

### Build it yourself
Only needed to change the code, or settings the phone page doesn't have (such as the setup
hotspot's password or the `aquarium.local` name): those are in `config.h`. On macOS, with
[Homebrew](https://brew.sh):
```
brew install arduino-cli node
git clone https://github.com/stevo2882/BettaVerse.git
cd BettaVerse
cp firmware/aquarium_hq_screen/config.example.h firmware/aquarium_hq_screen/config.h
firmware/tools/flash.sh --erase aquarium_hq_screen
```
Edit `config.h` before the last step. The first run downloads the toolchain (about 5 GB).
`--erase` wipes the board, so use it only for the first install; leave it out later to keep
your readings.

[firmware/BRINGUP.md](firmware/BRINGUP.md) walks through a new board step by step, and
[firmware/README.md](firmware/README.md) covers the Arduino IDE and settings.

**No board yet?** The [simulator](firmware/simulator/README.md) runs the same screens, storage
and phone page on your computer.

## Security
Aquarium HQ is for a home network: it uses plain HTTP, so never expose it to the internet.
An optional device password stops others on the Wi-Fi from changing data; anyone on it can
still view the readings. The setup hotspot's default password is public: change `AP_PASS` in
`config.h` and build it yourself if that matters to you.

## Repository
| Path | What |
|---|---|
| `firmware/` | The firmware (C++, Arduino, LVGL 9), simulator, tests and tools |
| [`docs/architecture.md`](docs/architecture.md) | How it works, the data format and the thresholds |
| [`docs/api.md`](docs/api.md) | The JSON API the phone page uses |
| [`CLAUDE.md`](CLAUDE.md) | Development guide: commands, tests and project rules |

The thresholds are general guidance for bettas, not veterinary advice.

## License
[MIT](LICENSE). The libraries it builds with have their own licenses.
