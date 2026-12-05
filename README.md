# bc250rx

> A Raspberry Pi Pico W that turns a wireless Xbox or PlayStation controller
> into a wired one.

bc250rx is firmware for the Raspberry Pi Pico W. It connects to your
controller over Bluetooth and plugs into your computer as the real wired
controller, so Linux binds its own drivers (`xpad` for Xbox, `hid-playstation`
for DualSense) and every game sees a native pad. No host-side software, no
Bluetooth stack on the host, no pairing dialogs.

It was built for an AMD BC-250 used as a living-room gaming PC, and can also
press that machine's power button from the controller.

Coming soon: bc250d, the companion daemon for the BC-250 (GPU governor and
GDDR6 tuning, monitoring, a Decky plugin), will add Xbox trigger rumble and
native battery through a takeover mode, remapping, deadzones and profiles,
status and battery in the UI, firmware updates, pairing, forgetting
controllers and power-on settings. The receiver works fully without it.

## Features

- **Native wired identity.** The host sees an Xbox Series controller or a
  DualSense on USB, with the vendor and product IDs of the real thing.
- **Full DualSense passthrough.** Buttons, sticks, touchpad, motion sensors and
  battery level in; rumble, adaptive triggers, lightbar, player LEDs and the
  mic LED out.
- **Xbox rumble.** Main and trigger motors are forwarded when the host sends
  them.
- **One-button pairing.** Hold BOOTSEL to pair; up to four controllers are
  remembered and reconnect on their own.
- **Hand-off between controllers.** Turn on another paired controller and it
  takes over, switching the USB identity if needed, and the previous controller
  is switched off.
- **No stuck inputs.** When a controller disconnects, the host is first told
  that everything is released, so no button or stick stays held.
- **Power on from the couch (optional build feature).** Turning on a
  controller, or pressing Guide or PS, starts a BC-250 that is switched off.

## Supported controllers

| Controller | Bluetooth | Appears on USB as | Linux driver |
|---|---|---|---|
| Xbox Wireless Controller (Series X\|S, model 1914) | LE (`045e:0b13`) | Xbox Series X\|S wired (`045e:0b12`) | `xpad` |
| DualSense (PS5) | Classic (`054c:0ce6`) | DualSense wired (`054c:0ce6`) | `hid-playstation` |

The DualSense's speaker, headset jack, microphone and HD haptics are not
carried over Bluetooth by this firmware. Its classic rumble works. Stock `xpad`
never sends Xbox trigger-motor values, so trigger rumble needs a host program
that does, such as the upcoming bc250d.

## What you need

- A Raspberry Pi Pico W (or Pico WH).
- A micro-USB data cable to the host.
- A supported controller.
- Optional, for power control: an optocoupler and a few wires to the BC-250's
  power-button header (see [Power button control](#power-button-control)).

## Getting started

1. **Build the firmware** as described in [Building from source](#building-from-source).
2. **Flash it.** Hold BOOTSEL while plugging the Pico in, then copy
   `bc250_receiver.uf2` to the USB drive that appears (`RPI-RP2` on a Pico W).
3. **Pair a controller.** Hold BOOTSEL on the running Pico for 3 seconds; the
   LED blinks fast for 30 seconds. Within that time, put the controller in
   pairing mode:
   - Xbox: hold the pair button on top until the Xbox button flashes quickly.
   - DualSense: hold Create and PS until the light bar flashes.
4. **Play.** Once paired, the LED goes solid and the controller shows up on the
   host as a wired pad. From now on, just turn the controller on.

## Using the receiver

### Pairing

Holding BOOTSEL for 3 seconds opens a 30-second pairing window. Only
controllers that pair inside the window are remembered, so a stranger's
controller cannot connect at any other time. Four controllers are kept; pairing
a fifth replaces the one used least recently.

### Switching controllers

One controller drives the host at a time. Turning on another paired controller
hands control to it, and the previous one is stopped, disconnected and switches
itself off. When the new controller is of the other kind (Xbox and DualSense),
the receiver briefly unplugs from USB and comes back as that controller, so a
running game sees the pad reconnect. A controller that was handed off this way
cannot reconnect for 60 seconds, so it cannot grab control straight back.

The receiver remembers which controller it presented last and comes back as
that controller after a power cycle.

### Status light

| LED | Meaning |
|---|---|
| Solid | Controller connected |
| Slow blink (1 Hz) | Waiting for a controller |
| Fast blink (5 Hz) | Pairing window open |

## Power button control

The receiver can press the BC-250's power button when a controller connects,
or when you press Guide (Xbox) or PS (DualSense), while the machine is off.
It presses only when a sense line has read "off" steadily and the host is not
using the USB connection. This feature is off unless the firmware is built
with `-DBC250_POWER_CONTROL=ON`.

| Signal | Pico W pin | Connect to |
|---|---|---|
| GP16 (pulse) | 21 | Optocoupler LED, through a series resistor. The optocoupler output closes the power-button header. |
| GP17 (sense) | 22 | A 3.3 V signal that is high only while the BC-250 is running. Pulled down internally. |
| GND | 23 | Common ground with the sense signal. |

The pins, pulse length and timings are build options (`BC250_POWER_PULSE_PIN`,
`BC250_POWER_SENSE_PIN`, `BC250_POWER_PULSE_MS`, `BC250_SENSE_DEBOUNCE_MS`,
`BC250_POWER_ON_CONFIRM_MS`); the table shows the defaults.

> [!WARNING]
> Only enable power control once you have checked that GP17 reads high while
> the BC-250 runs. A missing or broken sense wire reads as "off", and the
> firmware cannot detect that yet, so it could press the button of a running
> machine. Always isolate the header with an optocoupler; never wire GP16 to it
> directly.

## Status and battery

A separate USB interface reports the firmware version, the remembered
controllers, the active controller's battery and the power state, without
touching input. Query it from the host with:

```sh
sudo python3 -I tools/side_status.py
```

The protocol is described in [docs/side-channel.md](docs/side-channel.md).

A DualSense reports its battery to Linux natively through `hid-playstation`.
An Xbox controller's level is read over Bluetooth and is available through the
side channel only, because Linux does not read battery from wired Xbox pads.

## Building from source

Requirements:

- CMake 3.21 or newer and Ninja.
- [Arm GNU Toolchain 14.2.Rel1](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads)
  (`arm-none-eabi`) for your platform, unpacked to `.toolchain/arm-gnu-14.2/`.
- Python 3 and `git`.

Fetch the pinned dependencies:

```sh
git submodule update --init third_party/pico-sdk third_party/bluepad32
git -C third_party/pico-sdk submodule update --init lib/tinyusb lib/btstack lib/cyw43-driver lib/lwip
```

Build:

```sh
cmake -S . -B build -G Ninja -DPICO_TOOLCHAIN_PATH=$PWD/.toolchain/arm-gnu-14.2
ninja -C build
```

The firmware is `build/bc250_receiver.uf2`. Configuring also applies the
project's fixes in [patches/](patches) to the pinned BTstack, so `git status`
shows `third_party/pico-sdk` as modified; that is expected.

### Build options

| Option | Default | Effect |
|---|---|---|
| `BC250_POWER_CONTROL` | `OFF` | Drive the power-button pulse (see [Power button control](#power-button-control)). |
| `BC250_DEV_LOG` | `OFF` | Developer build: adds a USB serial log port and reboots into BOOTSEL on a 1200-baud connection. |
| `BC250_PAIR_HOLD_MS` | `3000` | How long to hold BOOTSEL to start pairing. |
| `BC250_PAIR_WINDOW_MS` | `30000` | How long the pairing window stays open. |
| `PICO_BOARD` | `pico_w` | `pico2_w` builds for the Pico 2 W (not yet tested on hardware). |

Release builds log to UART0 (GP0, 115200 baud) and use the real controller's
USB IDs.

### Updating the firmware

Copy a new `.uf2` in BOOTSEL mode as above, or switch the running receiver to
BOOTSEL from the host without touching the button:

```sh
sudo python3 -I tools/side_status.py --bootsel
```

### Tests

The core logic (report translation, pairing, controller hand-off, USB identity
switching) has host-side tests:

```sh
cmake -S tests -B build-host && cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

## Known limitations

- Only the controllers in the table are supported. DualSense Edge, DualShock 4
  and other Xbox models are not.
- Turning an Xbox controller off is noticed when its Bluetooth link times out,
  so the host sees it go neutral about 5 seconds later.
- A controller that changes its Bluetooth address (a resolvable private
  address) can only reconnect while the pairing window is open.
- The firmware forwards the DualSense feature reports Linux needs (`0x05`,
  `0x09`, `0x20`); tools that read others, such as factory info, get no reply.
- Browser gamepad testers do not show the Xbox Share button. Linux reports it
  as `KEY_RECORD`.

## Contributing

Bug reports, hardware test results and pull requests are welcome; see
[CONTRIBUTING.md](CONTRIBUTING.md). Please report security problems privately,
as described in [SECURITY.md](SECURITY.md).

## Acknowledgements

- [Bluepad32](https://github.com/ricardoquesada/bluepad32) for controller
  support on the Pico W.
- [BTstack](https://github.com/bluekitchen/btstack) by BlueKitchen,
  [TinyUSB](https://github.com/hathach/tinyusb) and the
  [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk).
- [DS5Dongle](https://github.com/awalol/DS5Dongle) for the DualSense USB report
  descriptor.

## Licence

The project's own code is released under the [MIT License](LICENSE).

The built firmware also contains BTstack and cyw43-driver, which have their own
terms. BTstack's own licence is non-commercial, and Raspberry Pi's licence
extends it to products built on the Pico W/WH, Pico 2 W/WH and RM2;
cyw43-driver may only be used with Raspberry Pi silicon. In practice, use the
firmware on those boards only.
[THIRD_PARTY.md](THIRD_PARTY.md) lists every dependency and its terms.
