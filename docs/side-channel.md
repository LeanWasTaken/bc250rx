# Side channel protocol v1

A management channel available with or without a controller. Its commands reboot the
receiver into the USB bootloader for flashing and set the idle shutoff
minutes. It carries no input, no
rumble and no secrets: pairing keys never leave the receiver.

## Transport

- The vendor interface (class/subclass/protocol `ff/00/00`) is interface 0
  while idle (development VID/PID `cafe:bc25`). It is interface 1 alongside
  Xbox Series GIP (`045e:0b12`) or DualSense HID (`054c:0ce6`).
- Bulk OUT endpoint `0x05` (host to receiver), bulk IN endpoint `0x85`
  (receiver to host), 64-byte packets.
- One frame is exactly one bulk packet. Frames are never split or combined.
- Request/response: the host sends one request and reads one reply. The
  receiver never sends unsolicited frames. Replies are retried by the
  receiver if the IN endpoint is busy. Replies arrive in request order. A reply
  still waiting in the receiver (IN endpoint busy) is replaced by the reply to
  a newer request, but one already accepted into the endpoint FIFO is still
  delivered, so a host may receive replies to superseded requests. Hosts must
  match replies by type and should keep one request in flight.

Match both the VID/PID and the vendor interface. Claim only that interface
so the gamepad driver keeps its own. The receiver briefly disconnects from
USB when the gamepad appears, disappears or changes identity. Reopen the
device using the same board serial number and check the new interface number.
The status tool retries discovery for up to two seconds on disconnect. It
does not replay a settings change or bootloader request after a lost reply.

## Frame

All multi-byte fields are little-endian.

    offset  size  field
    0       1     magic = 0xBC
    1       1     version = 0x01
    2       1     type
    3       1     length of payload in bytes (0..60)
    4       n     payload

A valid frame is exactly `4 + length` bytes and at most 64 bytes. A packet
with a wrong magic, a version other than 1, or a length that does not match
the packet is ignored: the receiver sends no reply.

## Types

| Type | Name | Direction | Payload |
| --- | --- | --- | --- |
| `0x01` | HELLO request | host to receiver | empty |
| `0x81` | HELLO reply | receiver to host | see below |
| `0x02` | STATUS request | host to receiver | empty |
| `0x82` | STATUS reply | receiver to host | see below |
| `0x03` | BOOTSEL request | host to receiver | ASCII `BOOT` (4 bytes) |
| `0x83` | BOOTSEL reply | receiver to host | empty |
| `0x04` | SET_IDLE request | host to receiver | ASCII `ID`, `u16` Xbox minutes, `u16` DualSense minutes, little-endian (capability bit 4) |
| `0x84` | SET_IDLE reply | receiver to host | idle settings, 6 bytes (below) |
| `0xFF` | ERROR | receiver to host | `u8` offending request type |

Any other request type is answered with ERROR carrying that type.

### HELLO reply (`0x81`)

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 1 | `proto`, currently 1 |
| 1 | 4 | capabilities, `u32`; bit 0 = STATUS supported, bit 1 = STATUS carries battery detail, bit 2 = STATUS carries device-info reader counters, bit 3 = BOOTSEL supported, bit 4 = idle shutoff settings in STATUS and SET_IDLE supported |
| 5 | 0..32 | firmware version, ASCII, not terminated (the rest of the payload) |

The firmware version is `git describe --tags --always` plus `-dirty` when
tracked files differ from HEAD, evaluated on every build (`unknown` outside a
git checkout). It is cut to 32 bytes by shortening the describe part, so the
`-dirty` suffix is never lost.

### STATUS reply (`0x82`)

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 1 | active family: `0` none, `1` Xbox Series, `2` DualSense |
| 1 | 1 | connected: `1` when a controller session is ready, else `0` |
| 2 | 1 | battery: 0..100 percent, or `0xFF` when unknown |
| 3 | 1 | power status (below) |
| 4 | 6 | local Bluetooth address, most significant byte first (zeros before BTstack is up) |
| 10 | 1 | slot count `n` (0..4) |
| 11 | 7*n | per slot: 6-byte address (most significant byte first), family `u8` |
| 11+7*n | 1 | power source: `0` unknown, `1` battery, `2` USB/charging (capability bit 1) |
| 12+7*n | 2 | battery age in seconds, `u16` little-endian (capability bit 1) |
| 14+7*n | 2 | device-info reader resets, `u16` little-endian (capability bit 2) |
| 16+7*n | 2 | device-info queries refused, `u16` little-endian (capability bit 2) |
| 18+7*n | 6 | idle settings (capability bit 4), see below |

Power status values: `0` disabled (built without `BC250_POWER_CONTROL`),
`1` unknown, `2` off, `3` on, `4` pulsing, `5` confirming, `6` fault.

Battery is the level of the ready session's controller, 0..100. It is
`0xFF` when no controller is ready or no level has been read.

Bytes 0 to 10+7*n are identical to the first release (M1); the last three
fields are appended and present when HELLO capability bit 1 is set. The age
is whole seconds since the battery level last arrived, saturating at
`0xFFFE`; `0xFFFF` means no reading has arrived. It makes a stale level
visible: a controller that stops reporting keeps its last value with a
growing age, while a disconnect, or three consecutive failed reads, resets to
`0xFF` / `0xFFFF`; the next successful read restores it.
For Xbox Series the level comes from the BLE Battery Service (BAS) and may
be coarse, and the power source is always `0` (unknown) because BAS carries
none. The source field exists for controllers that report it.

The two counters (capability bit 2) count since boot and saturate at
`0xFFFF`. BTstack has a single Device Information Service reader that a
connection lost mid-query can leave held, after which every new connection
stalls before HID setup until Bluepad32's 20 s timeout disconnects it.
Resets counts the times the receiver freed such a reader before a query, so
a non-zero value means that failure was about to happen and was avoided.
Refused counts the queries BTstack still declined. A non-zero value with a
controller that will not connect points to a cause other than the one
handled.

The slot list is the remembered controllers in storage order. Only the
address and family are reported; link keys and other bond data are never
included.

The largest STATUS frame is 50 bytes without the idle settings and 56 with
them (a 52-byte payload).

### Idle settings (6 bytes)

Found at offset `18+7*n` of STATUS and as the whole payload of a SET_IDLE
reply.

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 2 | Xbox idle minutes, `u16` little-endian; `0` = off |
| 2 | 2 | DualSense idle minutes, `u16` little-endian; `0` = off |
| 4 | 1 | flags: bit 0 Xbox can be shut off, bit 1 DualSense can be shut off, bit 2 a change is waiting to be saved to flash, bit 3 the session is a returned pad that has not been touched yet |
| 5 | 1 | idle drops since boot, saturating at 255 (expiries, not confirmed power-offs) |

### SET_IDLE request (`0x04`)

Payload (6 bytes): the ASCII tag `ID`, then `u16` Xbox minutes and `u16`
DualSense minutes, little-endian. A wrong tag or length is answered with ERROR,
so a stray packet cannot change the settings. Each
is `0` (off) or `2..720`, or `0xFFFF` to leave that family unchanged, so a
request of all `0xFFFF` only reads the settings. Both fields are checked
before either is applied; a request with a bad value, a non-zero value for a
family that cannot be shut off, or any other payload length is answered with
ERROR and changes nothing. Firmware without capability bit 4 answers ERROR.
The reply is the resulting idle settings. The settings are saved to flash
10 to 70 seconds later, once the pad has been quiet for about 10 s. The packet
itself is not authenticated, like the rest of this channel. A reply that cannot be sent at
once can be replaced by a newer one, so a host that gets no reply should read
STATUS instead of assuming the change failed.

### BOOTSEL request (`0x03`)

Reboots the receiver into the RP2040/RP2350 USB bootloader (BOOTSEL mass
storage), so new firmware can be copied without pressing the button. The
payload must be exactly the four ASCII bytes `BOOT`; any other payload is
answered with ERROR and nothing happens. The receiver sends the empty
BOOTSEL reply, then reboots about 50 ms after it has left (at most 500 ms
after the request if the host never reads it). The controller session and
both USB interfaces disappear, and the device comes back as `2e8a:0003`.
Pairing slots are kept.

## Versioning

- A host must ignore capability bits and trailing payload bytes it does not
  know. Receivers may add capability bits and append fields to a reply within
  protocol 1 only if older hosts that ignore them keep working.
- A change that breaks this layout bumps the frame `version` byte and the
  HELLO `proto`. A version-2 frame is not accepted by a v1 receiver (no
  reply), so a host should send HELLO first and check `proto`.

The M1 `tools/side_status.py` predated the trailing-bytes rule: it required
exactly `11 + 7*n` payload bytes and rejects the extended STATUS. Replace any
copy with the current tool, which accepts `>= 11 + 7*n` bytes.

## Permissions

Opening the device needs access to `/dev/bus/usb/BBB/DDD`: run as root or add
a udev rule, for example

    SUBSYSTEM=="usb", ATTR{idVendor}=="045e", ATTR{idProduct}=="0b12", MODE="0660", GROUP="plugdev"

## Example

`tools/side_status.py` implements the host side with usbfs and the standard
library only:

    sudo python3 -I tools/side_status.py
