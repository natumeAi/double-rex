import importlib.util
from pathlib import Path
import struct
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("inspect_build", ROOT / "tools/inspect_build.py")
inspector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inspector)


def fixture():
    data = bytearray(0x600)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HHI", data, 0x84, 0x8664, 1, 123)
    struct.pack_into("<H", data, 0x94, 0xF0)
    struct.pack_into("<H", data, 0x98, 0x20B)
    struct.pack_into("<Q", data, 0x98 + 24, 0x140000000)
    struct.pack_into("<II", data, 0x98 + 56, 0x2000, 0x200)
    struct.pack_into("<I", data, 0x98 + 108, 16)
    # Nonstandard section name deliberately tests this game's renamed sections.
    struct.pack_into("<8sIIII", data, 0x188, b".impdata", 0x600, 0x1000, 0x400, 0x200)
    struct.pack_into("<I", data, 0x188 + 36, 0x40000040)
    value = b"LiveNetworkCoopGameMode\0"
    data[0x200:0x200 + len(value)] = value
    return data


class PETests(unittest.TestCase):
    def test_export_names_and_bridge_requirements(self):
        data = fixture()
        struct.pack_into("<II", data, 0x98 + 112, 0x1100, 40)
        struct.pack_into("<III", data, 0x300 + 24, 1, 0x1150, 0x1160)
        struct.pack_into("<I", data, 0x360, 0x1000)
        self.assertEqual(inspector.PE(data).exports(), {"LiveNetworkCoopGameMode"})
        required = inspector.required_exports()
        self.assertIn("SteamAPI_ISteamMatchmaking_CreateLobby", required)
        self.assertIn("SteamAPI_SteamUser_v021", required)
        self.assertNotIn("SteamAPI_ISteam", required)

    def test_data_section_and_rva(self):
        pe = inspector.PE(fixture())
        self.assertEqual(pe.offset(0x1000), 0x200)
        self.assertEqual(pe.candidates()[1][0]["name"], "LiveNetworkCoopGameMode")
        self.assertEqual(pe.imports(), [])

    def test_unbacked_virtual_data_rejected(self):
        pe = inspector.PE(fixture())
        with self.assertRaises(ValueError):
            pe.offset(0x1400)

    def test_truncated_file_rejected(self):
        with self.assertRaises(ValueError):
            inspector.PE(fixture()[:0x300])

    def test_bad_directory_count_rejected(self):
        data = fixture()
        struct.pack_into("<I", data, 0x98 + 108, 0xFFFFFFFF)
        with self.assertRaises(ValueError):
            inspector.PE(data)


if __name__ == "__main__":
    unittest.main()
