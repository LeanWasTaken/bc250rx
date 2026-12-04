#!/usr/bin/env python3
"""Query the receiver's side channel (docs/side-channel.md) over usbfs.

Run as root: sudo python3 -I tools/side_status.py
Standard library only. Claims vendor interface 1 and leaves the GIP
interface 0 (and xpad) alone.
"""
import ctypes
import fcntl
import os
import struct
import sys

VID, PID = 0x045E, 0x0B12
IFACE = 1
EP_OUT, EP_IN = 0x05, 0x85
TIMEOUT_MS = 1000

USBDEVFS_CLAIMINTERFACE = 0x8004550F
USBDEVFS_RELEASEINTERFACE = 0x80045510
USBDEVFS_BULK = 0xC0185502

FAMILY = {0: "none", 1: "xbox_series"}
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


def find_device():
    """Return /dev/bus/usb path of the receiver: 045e:0b12 with an ff/00/00 interface."""
    base = "/sys/bus/usb/devices"
    for name in sorted(os.listdir(base)):
        dev = os.path.join(base, name)
        if read_attr(dev + "/idVendor") != "%04x" % VID or read_attr(dev + "/idProduct") != "%04x" % PID:
            continue
        for entry in os.listdir(dev):
            if not entry.startswith(name + ":"):
                continue
            ifdir = os.path.join(dev, entry)
            if (read_attr(ifdir + "/bInterfaceClass"), read_attr(ifdir + "/bInterfaceSubClass"),
                    read_attr(ifdir + "/bInterfaceProtocol")) == ("ff", "00", "00"):
                bus, num = int(read_attr(dev + "/busnum")), int(read_attr(dev + "/devnum"))
                return "/dev/bus/usb/%03d/%03d" % (bus, num), name
    return None, None


def bulk(fd, ep, data=None, length=0):
    if data is not None:
        buf = ctypes.create_string_buffer(bytes(data), len(data))
        length = len(data)
    else:
        buf = ctypes.create_string_buffer(length)
    xfer = BulkTransfer(ep, length, TIMEOUT_MS, 0, ctypes.addressof(buf))
    n = fcntl.ioctl(fd, USBDEVFS_BULK, xfer)
    return buf.raw[:n]


def request(fd, ftype):
    bulk(fd, EP_OUT, bytes([0xBC, 0x01, ftype, 0]))
    reply = bulk(fd, EP_IN, length=64)
    if len(reply) < 4 or reply[0] != 0xBC or reply[1] != 0x01 or len(reply) != 4 + reply[3]:
        raise ValueError("malformed reply: %s" % reply.hex())
    return reply[2], reply[4:]


def addr_str(b):
    return ":".join("%02x" % x for x in b)


def main():
    path, name = find_device()
    if path is None:
        print("no receiver found (045e:0b12 with an ff/00/00 interface)", file=sys.stderr)
        return 1
    print("device %s (%s)" % (name, path))
    fd = os.open(path, os.O_RDWR)
    try:
        fcntl.ioctl(fd, USBDEVFS_CLAIMINTERFACE, struct.pack("I", IFACE))
        try:
            t, p = request(fd, 0x01)
            if t != 0x81 or len(p) < 5:
                raise ValueError("unexpected HELLO reply type 0x%02x" % t)
            caps = struct.unpack_from("<I", p, 1)[0]
            print("proto %d  capabilities 0x%08x  firmware %s" % (p[0], caps, p[5:].decode("ascii", "replace")))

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
        finally:
            fcntl.ioctl(fd, USBDEVFS_RELEASEINTERFACE, struct.pack("I", IFACE))
    finally:
        os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
