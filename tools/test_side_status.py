"""Host tests for side_status.py (no USB needed).

Run: python3 -I tools/test_side_status.py
"""
import errno
import importlib.util
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location("side_status", os.path.join(HERE, "side_status.py"))
side_status = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(side_status)


class Discovery(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)

    def receiver(self, vid, pid, iface, serial="board"):
        dev = self.base / "1-2"
        vendor = dev / ("1-2:1.%d" % iface)
        vendor.mkdir(parents=True)
        for key, value in {"idVendor": vid, "idProduct": pid, "busnum": "1", "devnum": "7", "serial": serial}.items():
            (dev / key).write_text(value)
        for key, value in {"bInterfaceClass": "ff", "bInterfaceSubClass": "00", "bInterfaceProtocol": "00"}.items():
            (vendor / key).write_text(value)
        return vendor

    def test_idle_uses_interface_zero_and_filters_by_serial(self):
        self.receiver("cafe", "bc25", 0)
        self.assertEqual(side_status.find_device("board", self.base), ("/dev/bus/usb/001/007", "1-2", 0, "board"))
        self.assertIsNone(side_status.find_device("other", self.base))

    def test_gamepads_require_the_vendor_interface_at_one(self):
        self.receiver("045e", "0b12", 0)
        self.assertIsNone(side_status.find_device(None, self.base))
        vendor = self.receiver("054c", "0ce6", 1)
        self.assertEqual(side_status.find_device(None, self.base)[2], 1)
        (vendor / "bInterfaceClass").write_text("03")
        self.assertIsNone(side_status.find_device(None, self.base))

    def test_status_follows_the_board_across_a_detach(self):
        devices = [("old", "1-2", 0, "board"), None, ("new", "1-2", 1, "board")]
        with mock.patch.object(side_status, "find_device", side_effect=devices) as find, \
                mock.patch.object(side_status, "query", side_effect=[OSError(errno.ENODEV, "gone"), 0]) as query, \
                mock.patch.object(side_status.time, "sleep"):
            self.assertEqual(side_status.main([]), 0)
        self.assertEqual(find.call_args_list, [mock.call(None), mock.call("board"), mock.call("board")])
        self.assertEqual(query.call_args.args[1:], ("new", "1-2", 1))

    def test_disconnect_does_not_repeat_a_settings_change(self):
        with mock.patch.object(side_status, "find_device", return_value=("path", "1-2", 0, "board")), \
                mock.patch.object(side_status, "query", side_effect=OSError(errno.ENODEV, "gone")) as query:
            self.assertEqual(side_status.main(["--idle-xbox", "5"]), 1)
        query.assert_called_once()


class IdleArgs(unittest.TestCase):
    def test_no_arguments_is_a_plain_status_query(self):
        args = side_status.parse_args([])
        self.assertFalse(args.bootsel)
        self.assertIsNone(args.idle_xbox)
        self.assertIsNone(args.idle_ds)

    def test_valid_minutes(self):
        args = side_status.parse_args(["--idle-xbox", "0", "--idle-ds", "720"])
        self.assertEqual((args.idle_xbox, args.idle_ds), (0, 720))
        self.assertEqual(side_status.parse_args(["--idle-ds", "2"]).idle_ds, 2)

    def test_out_of_range_minutes_are_rejected(self):
        for bad in ("1", "721", "-3", "abc", "15.5"):
            with self.assertRaises(SystemExit):
                side_status.parse_args(["--idle-ds", bad])

    def test_option_abbreviations_are_rejected(self):
        # A truncated --bootsel must not reboot the receiver.
        for bad in (["--boot"], ["--idle-d", "5"], ["--idle-x", "5"]):
            with self.assertRaises(SystemExit):
                side_status.parse_args(bad)

    def test_bootsel_alone_is_still_accepted_and_not_combined_with_idle(self):
        self.assertTrue(side_status.parse_args(["--bootsel"]).bootsel)
        with self.assertRaises(SystemExit):
            side_status.parse_args(["--bootsel", "--idle-ds", "15"])


class IdlePayload(unittest.TestCase):
    def test_set_idle_payload_encodes_little_endian_and_unchanged(self):
        self.assertEqual(side_status.set_idle_payload(5, 20), b"ID" + struct.pack("<HH", 5, 20))
        self.assertEqual(side_status.set_idle_payload(None, 20), b"ID" + bytes([0xFF, 0xFF, 20, 0]))
        self.assertEqual(side_status.set_idle_payload(0, None), b"ID" + bytes([0, 0, 0xFF, 0xFF]))
        self.assertEqual(side_status.set_idle_payload(None, None), b"ID" + bytes([0xFF] * 4))


class StatusParse(unittest.TestCase):
    @staticmethod
    def status(slots, with_idle=True):
        # 11 + 7n header and slots, then battery detail (3), info counters (4), idle (6).
        p = bytearray([1, 1, 80, 3]) + bytes(6) + bytes([slots]) + bytes(7 * slots)
        p += bytes([2, 10, 0]) + bytes([0, 0, 1, 0])
        if with_idle:
            p += bytes([0, 0, 15, 0, 0x03, 9])
        return bytes(p)

    def test_idle_is_read_after_the_slots_and_the_older_fields(self):
        for n in (0, 2, 4):
            idle = side_status.parse_status(self.status(n), 0x1F)
            self.assertEqual((idle["xbox_min"], idle["ds_min"], idle["idle_drops"]), (0, 15, 9))

    def test_no_capability_or_no_idle_bytes_is_none(self):
        self.assertIsNone(side_status.parse_status(self.status(4), 0x0F))
        self.assertIsNone(side_status.parse_status(self.status(4, with_idle=False), 0x1F))


class IdleParse(unittest.TestCase):
    def test_parse_idle_reads_settings_and_flags(self):
        idle = side_status.parse_idle(bytes([0, 0, 15, 0, 0x03, 7]))
        self.assertEqual(idle["xbox_min"], 0)
        self.assertEqual(idle["ds_min"], 15)
        self.assertTrue(idle["xbox_supported"] and idle["ds_supported"])
        self.assertFalse(idle["persist_pending"] or idle["ineffective"])
        self.assertEqual(idle["idle_drops"], 7)

    def test_flag_bits(self):
        idle = side_status.parse_idle(bytes([5, 0, 15, 0, 0x0C, 0]))
        self.assertFalse(idle["xbox_supported"] or idle["ds_supported"])
        self.assertTrue(idle["persist_pending"] and idle["ineffective"])

    def test_short_data_is_none(self):
        self.assertIsNone(side_status.parse_idle(b""))
        self.assertIsNone(side_status.parse_idle(bytes(5)))

    def test_text_mentions_off_minutes_and_pending(self):
        text = side_status.idle_text(side_status.parse_idle(bytes([0, 0, 15, 0, 0x07, 3])))
        self.assertIn("xbox off", text)
        self.assertIn("dualsense 15 min", text)
        self.assertIn("drops 3", text)
        self.assertIn("saving to flash", text)


if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1])
