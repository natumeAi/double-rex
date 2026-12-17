import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from sample_steamflight import snapshot


def seal(data):
    return data + struct.pack("<I", zlib.crc32(data))


class SampleTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.status = self.root / "steam-status.txt"
        self.inbox = self.root / "remote.state"
        self.frame("disabled", 0)

    def frame(self, name, state):
        self.status.write_text(f"Status={name}\nYourSteamId64=11111111111111111\n"
                               "PeerSteamId64=22222222222222222\nPacketsSent=10\n"
                               "PacketsReceived=9\nLastSteamSendResult=1\n", encoding="ascii")
        data = bytearray(280)
        struct.pack_into("<8sIIIIQQQI", data, 0, b"AC8FLY1", 2, 284, 2288340,
                         state == 8, 987654321, 77, 1200, 3)
        data[116:144] = b"/Game/Maps/Ingame/Mission024"
        self.inbox.write_bytes(seal(struct.pack("<QIQII", 1234, state, 42, 1, 0) + seal(data)))

    def test_member_in_menu_is_distinct_from_flying(self):
        result = snapshot(self.root)
        self.assertEqual((result["role"], result["peer_present"], result["status"]), ("host", True, "disabled"))
        self.assertNotIn("peer_sequence", result)
        self.assertNotRegex(json.dumps(result), "11111111111111111|22222222222222222|987654321")

    def test_only_matching_projection_is_reported(self):
        self.frame("connected", 8)
        for seq in (42, 41):
            points = struct.pack("<QQIiiii", seq, 987654321, 3, 200, 100, 55, 66) + b"\xff" * 120
            (self.root / "markers.state").write_bytes(seal(points))
            result = snapshot(self.root)
            self.assertEqual(result["arrival_age_ms"], 34)
            self.assertEqual(result.get("peer_projected"), True if seq == 42 else None)
            self.assertEqual(result.get("ai_projected"), 1 if seq == 42 else None)

    def test_v3_does_not_leak_callsign(self):
        self.frame("connected", 8)
        old = self.inbox.read_bytes()
        packet = bytearray(old[28:-8] + b"BlueFox".ljust(16,b"\0"))
        struct.pack_into("<II",packet,8,3,300)
        self.inbox.write_bytes(seal(old[:28]+seal(packet)))
        result = snapshot(self.root)
        self.assertEqual(result["status"],"connected")
        self.assertNotIn("BlueFox",json.dumps(result))

    def test_reject_partial_corrupt_and_stale_files(self):
        original = self.inbox.read_bytes()
        for bad in (original[:-1], seal(original[:50] + bytes([original[50] ^ 1]) + original[51:-4])):
            self.inbox.write_bytes(bad)
            with self.assertRaises(ValueError):
                snapshot(self.root)
        self.inbox.write_bytes(original)
        os.utime(self.status, (100000, 100000))
        with self.assertRaises(ValueError):
            snapshot(self.root)
