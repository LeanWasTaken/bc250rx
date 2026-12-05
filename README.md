# bc250-controller

Firmware for a Raspberry Pi Pico W that receives an Xbox Series X|S controller
over Bluetooth LE and presents it to a Linux host (the BC250) as a wired Xbox
Series controller over USB. It is input-forwarding plus rumble; the host sees
a normal `xpad` device.

## Supported in M1

- Xbox Series X|S controller over BLE (`045e:0b13`), presented to the host as
  the wired Series identity `045e:0b12` (class `ff/47/d0`, bound by `xpad`).
- Rumble: main (felt) and trigger (impulse) motors are forwarded when the host
  sends them. Stock Linux `xpad` and SDL-evdev never send trigger magnitudes,
  so trigger rumble needs a host that does (the bc250d takeover mode, M3).
- Power-on pulse and sense for the BC250 (off by default, see below).
- Status side channel (see below).
- DualSense (`054c:0ce6`) over classic Bluetooth, presented as a wired USB
  DualSense (`054c:0ce6`, bound by `hid-playstation`): input, touchpad and
  motion are passed through, and the host's output (rumble, lightbar, player
  LEDs, adaptive triggers) goes back to the controller. Not yet tested on
  hardware.

The receiver presents the USB identity of the active controller. When a
controller of another family (or a different DualSense) becomes active, it
leaves the bus and re-enumerates as that controller, after sending the old
identity neutral input. The identity is kept in flash, so after a power cycle
it comes back as the last active controller; for a DualSense this includes the
calibration and firmware reports `hid-playstation` reads at probe time.

Not yet supported or untested:

- DualSense Edge, DualShock 4/3 and other Xbox models (M2/M3).
- DualSense feature reports other than `0x05`, `0x09` and `0x20` (for example
  the factory-info commands `0x80`/`0x81` some testers use) are not forwarded.
- Replacing the least recently used slot when a fifth controller pairs is
  host-tested only; it has not been exercised on hardware.
- Controllers that use resolvable private addresses: a bonded reconnect is
  keyed on the advertiser address, so such a controller can only reconnect
  while the pairing window is open. This is an M1 limitation.
- Browser Gamepad-API testers do not show Share; that is a browser
  limitation, not the receiver (Linux sees it as `KEY_RECORD`).

## What was tested, and how

| Level | Covered |
|---|---|
| Host-tested (deterministic, fake time) | report translation, pairing slots and LRU eviction, pairing window, supervisor session fencing and neutral-on-disconnect, GIP keepalive/sequence, power policy, side-channel framing |
| Emulation-tested (BC250 harness) | descriptor and `xpad` binding, rumble round trip through SDL, side-channel query |
| Hardware-tested (real controller on the BC250) | all controls, Share = `KEY_RECORD`, Guide = `BTN_MODE`, main rumble by feel, host sees neutral within about 9 ms of the disconnect being detected, 13 consecutive controller power cycles reconnecting with the window closed, pairing slots persisting across a Pico reboot, one pulse issued after a real OS shutdown (pulse counter); power-on not confirmed, sense was unwired (status=fault) |

Powering the controller off is detected only when the BLE supervision timeout
expires (the controller sends no terminate), so neutral reaches the host about
5 s after power-off. Not measured: the electrical level on GP16, and the real
BC250 power-header wiring.

## Pairing and LED

Hold BOOTSEL for 3 s on the running board to open a 30 s pairing window. A
supported controller that pairs in the window is bonded; bonded controllers
reconnect with the window closed. Four slots are kept; when full, the least
recently used one is replaced. Unsupported devices are never bonded.

A bonded controller that has lost its keys may be re-paired without opening
the window if it presents the same address (Bluepad32 behaviour); this
requires knowing the bonded address.

One controller drives input at a time. When another bonded controller
connects, it takes over: the previous one is told to stop its motors and is
disconnected, and its reconnect attempts are refused for 60 seconds so it
cannot take control straight back. After that it may reconnect and take over
again.

| LED | Meaning |
|---|---|
| solid | controller connected |
| 1 Hz blink | idle, no controller |
| 5 Hz blink | pairing window open |

## Power-on wiring (optional)

`BC250_POWER_CONTROL` defaults to OFF: the pulse pin is held low and never driven high. ON
needs both of these wired and verified:

| Signal | Pico W pin | Use |
|---|---|---|
| GP16 | 21 | pulse, active high into an optocoupler LED (series resistor) whose output closes the BC250 power-button header |
| GP17 | 22 | sense, active high = BC250 running (for example 3V3(OUT), pin 36, switched by a rail that is only up while the BC250 runs); pulled down internally |
| GND | 23 | common ground with the sense source |

Use an optocoupler so the Pico is isolated from the BC250 header; never wire
GP16 directly to the button line.

> **Warning: do not enable `BC250_POWER_CONTROL=ON` without verified sense
> wiring.**
>
> - An unwired or broken sense wire reads "off" (internal pull-down).
> - A suspended USB bus does not block a pulse (after an OS shutdown the port
>   stays powered and the bus reads suspended).
> - So a miswired ON build could press the power button of a running BC250
>   if Linux autosuspends the device.
> - The firmware does NOT yet verify the sense wiring. A guard that requires
>   sense to have been seen "on" while the bus was active is planned, not
>   implemented.
> - Checking that GP17 really goes high while the BC250 runs is the only
>   mitigation today.

Pulse width, sense debounce and the power-on confirm timeout are CMake cache
variables.

## Dev and release builds

- Release (`BC250_DEV_LOG=OFF`): no CDC interface, logs to UART0 (GP0,
  115200), and the device descriptor is exactly that of the real controller.
- Dev (`BC250_DEV_LOG=ON`): adds a CDC log port and a 1200-baud-touch reboot
  into BOOTSEL; the device class is `ef/02/01` so `cdc_acm` binds; if USB fails
  to start it reboots into BOOTSEL. A release image cannot be re-flashed by
  1200-baud touch: use the side-channel BOOTSEL request below, or the button.

## Build

Requires CMake, Ninja and the project-local Arm GNU Toolchain 14.2.Rel1 in
`.toolchain/arm-gnu-14.2/` (see `THIRD_PARTY.md`). Clone with submodules:

    git submodule update --init third_party/pico-sdk third_party/bluepad32
    git -C third_party/pico-sdk submodule update --init lib/tinyusb lib/btstack lib/cyw43-driver lib/lwip

    cmake -S . -B build-pico -G Ninja -DPICO_BOARD=pico_w -DBC250_DEV_LOG=ON \
        -DPICO_TOOLCHAIN_PATH=$PWD/.toolchain/arm-gnu-14.2
    ninja -C build-pico

`-DPICO_BOARD=pico2_w` selects the Pico 2 W (it configures and builds; only the
Pico W has been run). Use `-DBC250_DEV_LOG=OFF` for a release image. The
toolchain download link is in `THIRD_PARTY.md`.

Flash by holding BOOTSEL while plugging in the Pico and copying
`build-pico/bc250_receiver.uf2` to the `RPI-RP2` drive (or
`picotool load -x build-pico/bc250_receiver.uf2`). Firmware that advertises
side-channel capability bit 3 can be sent to BOOTSEL without the button:
`sudo python3 -I tools/side_status.py --bootsel` on the host it is plugged
into.

## Host tests

    cmake -S tests -B build-host && cmake --build build-host
    ctest --test-dir build-host --output-on-failure

## Side channel

A vendor USB interface reports status (firmware version, battery, power
state, remembered controllers) without affecting input. See
`docs/side-channel.md`; `sudo python3 -I tools/side_status.py` queries it.

## Battery

The Xbox controller's battery comes from its Bluetooth Battery Service
(0x180F) as a percentage, read once after connecting and then every 60 s. It
is reported in the side-channel STATUS (byte 2, plus the appended power source
and reading age, see `docs/side-channel.md`). Xbox reports no power source over
BAS, so it is always "unknown". In one observed connect, the first read was 50 %, followed by
100 % within seconds.

Reading the service works, but it is not shown to track charge. In about
66 minutes of play, a controller on firmware 5.15.3168 reported a constant
100 %. The only other value seen was 50 % as the first read after a connect, so
the controller may expose only coarse levels. Treat the value as a rough
indicator, and use the age field to judge staleness.

The host does not get a `power_supply` device for the Xbox controller in
standalone mode: xpad and SDL's GIP path do not read battery from wired pads,
and the receiver presents itself as one. Sony controllers, once supported, will
get native battery through the kernel's hid-playstation driver.

## Licence

The project's own code is MIT, see `LICENSE`. Built firmware also carries
third-party terms (BTstack and cyw43-driver, plus Bluepad32 under Apache-2.0)
that limit it to the Raspberry Pi boards they name: Pico W/WH, Pico 2 W/WH and
RM2 for BTstack, Raspberry Pi silicon for cyw43-driver. Do not use or
redistribute the firmware on other hardware. Details are in `THIRD_PARTY.md`.
