#!/usr/bin/env python3
"""Query the receiver's side channel (docs/side-channel.md) over usbfs.

Run as root: sudo python3 -I tools/side_status.py
With --bootsel it instead reboots the receiver into the USB bootloader.
With --idle-xbox MIN and/or --idle-ds MIN it sets the idle shutoff minutes
(0 = off, else 2..720) and prints the result; the settings are saved to flash
about 10 seconds after the pad has gone quiet (longer if it keeps streaming output).
Standard library only. Claims only the vendor interface, numbered 0
while idle and 1 beside a gamepad.
"""
import argparse
import ctypes
import errno
import fcntl
import os
import struct
import sys
import time

# Side-channel interface number by USB identity.
IDENTITIES = {("cafe", "bc25"): 0, ("045e", "0b12"): 1, ("054c", "0ce6"): 1}
EP_OUT, EP_IN = 0x05, 0x85
TIMEOUT_MS = 1000

USBDEVFS_CLAIMINTERFACE = 0x8004550F
USBDEVFS_RELEASEINTERFACE = 0x80045510
USBDEVFS_BULK = 0xC0185502

FAMILY = {0: "none", 1: "xbox_series", 2: "dualsense"}
SOURCE = {0: "unknown", 1: "battery", 2: "usb"}
POWER = ["disabled", "unknown", "off", "on", "pulsing", "confirming", "fault"]


class BulkTransfer(ctypes.Structure):
    _fields_ = [
        ("ep", ctypes.c_uint32),
        ("len", ctypes.c_uint32),
        ("timeout", ctypes.c_uint32),
        ("_pad", ctypes.c_uint32),
        ("data", ctypes.c_uint64),
    ]


def read_attr(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return None


def find_device(serial=None, base="/sys/bus/usb/devices"):
    """Match the vendor interface and, on reconnect, the same Pico."""
    for name in sorted(os.listdir(base)):
        dev = os.path.join(base, name)
        iface = IDENTITIES.get((read_attr(dev + "/idVendor"), read_attr(dev + "/idProduct")))
        if iface is None:
            continue
        board = read_attr(dev + "/serial")
        if not board or (serial is not None and board != serial):
            continue
        ifdir = os.path.join(dev, "%s:1.%d" % (name, iface))
        if (read_attr(ifdir + "/bInterfaceClass"), read_attr(ifdir + "/bInterfaceSubClass"),
                read_attr(ifdir + "/bInterfaceProtocol")) != ("ff", "00", "00"):
            continue
        bus, num = read_attr(dev + "/busnum"), read_attr(dev + "/devnum")
        if bus and num:  # sysfs entries disappear during re-enumeration
            return "/dev/bus/usb/%03d/%03d" % (int(bus), int(num)), name, iface, board
    return None


def bulk(fd, ep, data=None, length=0):
    if data is not None:
        buf = ctypes.create_string_buffer(bytes(data), len(data))
        length = len(data)
    else:
        buf = ctypes.create_string_buffer(length)
    xfer = BulkTransfer(ep, length, TIMEOUT_MS, 0, ctypes.addressof(buf))
    n = fcntl.ioctl(fd, USBDEVFS_BULK, xfer)
    return buf.raw[:n]


def request(fd, ftype, payload=b""):
    bulk(fd, EP_OUT, bytes([0xBC, 0x01, ftype, len(payload)]) + payload)
    reply = bulk(fd, EP_IN, length=64)
    if len(reply) < 4 or reply[0] != 0xBC or reply[1] != 0x01 or len(reply) != 4 + reply[3]:
        raise ValueError("malformed reply: %s" % reply.hex())
    return reply[2], reply[4:]


def addr_str(b):
    return ":".join("%02x" % x for x in b)


IDLE_UNCHANGED = 0xFFFF


def idle_minutes(text):
    """argparse type: 0 (off) or 2..720 minutes."""
    value = int(text)
    if value != 0 and not 2 <= value <= 720:
        raise argparse.ArgumentTypeError("must be 0 (off) or 2..720 minutes")
    return value


def parse_args(argv):
    parser = argparse.ArgumentParser(prog="side_status.py", description="Query or configure the receiver.",
                                     allow_abbrev=False)
    parser.add_argument("--bootsel", action="store_true", help="reboot the receiver into the USB bootloader")
    parser.add_argument("--idle-xbox", type=idle_minutes, metavar="MIN", help="Xbox idle shutoff minutes (0 = off)")
    parser.add_argument("--idle-ds", type=idle_minutes, metavar="MIN", help="DualSense idle shutoff minutes (0 = off)")
    args = parser.parse_args(argv)
    if args.bootsel and (args.idle_xbox is not None or args.idle_ds is not None):
        parser.error("--bootsel cannot be combined with --idle-*")
    return args


def set_idle_payload(xbox, ds):
    """SET_IDLE request payload: tag "ID" then minutes; None leaves a family unchanged (0xFFFF)."""
    return b"ID" + struct.pack("<HH", IDLE_UNCHANGED if xbox is None else xbox, IDLE_UNCHANGED if ds is None else ds)


def parse_idle(data):
    """Idle settings from a STATUS tail or a SET_IDLE reply (6 bytes), else None."""
    if len(data) < 6:
        return None
    xbox, ds, flags, drops = struct.unpack_from("<HHBB", data, 0)
    return {"xbox_min": xbox, "ds_min": ds, "xbox_supported": bool(flags & 1), "ds_supported": bool(flags & 2),
            "persist_pending": bool(flags & 4), "ineffective": bool(flags & 8), "idle_drops": drops}


def parse_status(p, caps):
    """Idle settings carried by a STATUS payload, or None. They follow the slot list,
    the battery detail (3 bytes) and the info-reader counters (4 bytes)."""
    if not caps & (1 << 4) or len(p) < 11:
        return None
    tail = 11 + 7 * p[10]
    return parse_idle(p[tail + 7:])


def idle_text(idle):
    def minutes(value, supported):
        return ("off" if value == 0 else "%d min" % value) + ("" if supported else " (unsupported)")
    text = "idle shutoff: xbox %s  dualsense %s  drops %d" % (
        minutes(idle["xbox_min"], idle["xbox_supported"]), minutes(idle["ds_min"], idle["ds_supported"]),
        idle["idle_drops"])
    if idle["persist_pending"]:
        text += "  (saving to flash)"
    if idle["ineffective"]:
        text += "  (returned pad, not yet touched)"
    return text


def wait_for_bootloader(timeout_s=5.0):
    """Wait for the RP2040/RP2350 USB bootloader (2e8a:0003 or 2e8a:000f)."""
    base = "/sys/bus/usb/devices"
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        for name in os.listdir(base):
            if read_attr(os.path.join(base, name, "idVendor")) == "2e8a" and \
                    read_attr(os.path.join(base, name, "idProduct")) in ("0003", "000f"):
                print("receiver is in BOOTSEL (%s)" % name)
                return 0
        time.sleep(0.1)
    print("no bootloader appeared within %.0f s" % timeout_s, file=sys.stderr)
    return 1


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    serial = None
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        device = find_device(serial)
        if device:
            path, name, iface, serial = device
            try:
                return query(args, path, name, iface)
            except OSError as exc:
                if exc.errno not in (errno.ENOENT, errno.ENODEV, errno.ESHUTDOWN):
                    raise
                # A lost reply does not tell us whether the receiver applied a command.
                if args.bootsel or args.idle_xbox is not None or args.idle_ds is not None:
                    print("receiver disconnected; check its state before retrying", file=sys.stderr)
                    return 1
        time.sleep(0.1)
    print("no receiver found with a management interface", file=sys.stderr)
    return 1


def query(args, path, name, iface):
    print("device %s (%s)" % (name, path))
    fd = os.open(path, os.O_RDWR)
    try:
        fcntl.ioctl(fd, USBDEVFS_CLAIMINTERFACE, struct.pack("I", iface))
        try:
            t, p = request(fd, 0x01)
            if t != 0x81 or len(p) < 5:
                raise ValueError("unexpected HELLO reply type 0x%02x" % t)
            caps = struct.unpack_from("<I", p, 1)[0]
            print("proto %d  capabilities 0x%08x  firmware %s" % (p[0], caps, p[5:].decode("ascii", "replace")))
            if args.bootsel:
                if not caps & (1 << 3):
                    print("this firmware has no BOOTSEL request; press BOOTSEL while plugging in", file=sys.stderr)
                    return 1
                try:
                    t, _ = request(fd, 0x03, b"BOOT")
                    if t != 0x83:
                        raise ValueError("unexpected BOOTSEL reply type 0x%02x" % t)
                except OSError:
                    pass  # the device may drop before the ack is read
                return wait_for_bootloader()

            if args.idle_xbox is not None or args.idle_ds is not None:
                if not caps & (1 << 4):
                    print("this firmware has no idle shutoff", file=sys.stderr)
                    return 1
                t, p = request(fd, 0x04, set_idle_payload(args.idle_xbox, args.idle_ds))
                if t == 0xFF:
                    print("the receiver refused those settings", file=sys.stderr)
                    return 1
                idle = parse_idle(p) if t == 0x84 else None
                if idle is None:
                    raise ValueError("unexpected SET_IDLE reply type 0x%02x" % t)
                print(idle_text(idle))
                return 0

            t, p = request(fd, 0x02)
            if t != 0x82 or len(p) < 11 or len(p) < 11 + 7 * p[10]:
                raise ValueError("unexpected STATUS reply type 0x%02x" % t)
            battery = "unknown" if p[2] == 0xFF else "%d%%" % p[2]
            power = POWER[p[3]] if p[3] < len(POWER) else "?(%d)" % p[3]
            print("family %s  connected %s  battery %s  power %s" % (FAMILY.get(p[0], p[0]), bool(p[1]), battery, power))
            print("local address %s" % addr_str(p[4:10]))
            for i in range(p[10]):
                s = p[11 + 7 * i:18 + 7 * i]
                print("slot %d: %s  family %s" % (i, addr_str(s[:6]), FAMILY.get(s[6], s[6])))
            # power_source u8 + battery_age_s u16 LE follow the slots when the
            # receiver sets capability bit 1; an M1 receiver ends after them.
            tail = 11 + 7 * p[10]
            if len(p) >= tail + 3:
                src = SOURCE.get(p[tail], "?(%d)" % p[tail])
                age = struct.unpack_from("<H", p, tail + 1)[0]
                age_s = "never" if age == 0xFFFF else ("%d s" % age if age < 0xFFFE else ">= %d s" % age)
                print("battery source %s  age %s" % (src, age_s))
            # Device-info reader counters follow when capability bit 2 is set.
            if len(p) >= tail + 7:
                resets, refused = struct.unpack_from("<HH", p, tail + 3)
                print("device-info reader resets %d  refused %d" % (resets, refused))
            # Idle settings follow when capability bit 4 is set.
            idle = parse_status(p, caps)
            if idle is not None:
                print(idle_text(idle))
        finally:
            try:
                fcntl.ioctl(fd, USBDEVFS_RELEASEINTERFACE, struct.pack("I", iface))
            except OSError:
                pass  # already gone after --bootsel
    finally:
        os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
